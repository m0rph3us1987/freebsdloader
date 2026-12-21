/*
 * fbsd_orbis.c - the interface with the kernel of the console
 *
 * Everything that needs the Orbis kernel lives here: the symbols of the
 * kernel, its memory, the system call that carries the FreeBSD kernel
 * image, the hook of the shutdown of the console and the sequence of the
 * boot.
 *
 * The FreeBSD specific logic lives in fbsd_boot.c, which does not know
 * anything about Orbis.
 *
 * Copyright (C) 2024 fbsdloader authors
 *
 * This code is licensed to you under the 2-clause BSD license. See the
 * LICENSE file for more information.
 */

#include <ps4_fw1200.h>
#include <fbsdloader.h>

#include "fbsd_types.h"
#include "fbsd_string.h"
#include "fbsd_log.h"
#include "fbsd_uart.h"
#include "fbsd_x86.h"
#include "fbsd_acpi.h"
#include "fbsd_boot.h"
#include "fbsd_orbis.h"

/* the end of the range of the low memory that the diagnostics scan */
#define FBSD_MAP_END 0x1000000ULL

/* the hook of the shutdown of the console */
int fbsd_hook_icc_query_nowait(uint8_t *icc_msg);

/* the protection of the pages */
#define FBSD_PROT_READ       0x01
#define FBSD_PROT_EXECUTE    0x04

/* the flags of the allocator of the kernel */
#define M_WAITOK           0x0002
#define M_ZERO             0x0100

/*
 * The base of the kernel map: a kernel address is the base plus the
 * physical address (sys/amd64/include/vmparam.h).
 */
#define FBSD_KERNBASE      0xffffffff80000000ULL

/*
 * The entry of a system call of the kernel of the console.  The
 * implementation is at +0x08 and an entry is 0x30 bytes long (the comment
 * of the table of the symbols of the SDK says the same).
 */
struct fbsd_sysent {
	int sy_narg;
	void *sy_call;
	uint16_t sy_auevent;
	void *sy_systrace_args_func;
	int sy_entry;
	int sy_return;
	int sy_flags;
	int sy_thrcnt;
};

/*
 * The symbols of the kernel of the console.
 *
 * They are in the BSS of the module: the image is copied into the memory of
 * the kernel and the loader applies no relocation, so the image must not
 * hold an address (the audit of the modules of the SDK checks it).
 */
static struct {
	/* the allocator of the kernel */
	vm_offset_t (*kmem_alloc_contig)(vm_map_t, vm_size_t, int,
					  vm_paddr_t, vm_paddr_t,
					  unsigned long, unsigned long,
					  vm_memattr_t);
	void (*kmem_free)(vm_map_t, vm_offset_t, vm_size_t);
	/* the pmap of the kernel */
	vm_paddr_t (*pmap_extract)(pmap_t, vm_offset_t);
	int (*pmap_protect)(pmap_t, uint64_t, uint64_t, uint8_t);
	vm_map_t *kernel_map;
	pmap_t kernel_pmap_store;
	/* the shutdown of the console */
	void *icc_query_nowait;
	/* the CPUs */
	void (*smp_rendezvous)(void (*)(void *), void (*)(void *),
			       void (*)(void *), void *);
	void *smp_no_rendevous_barrier;
	/* the hardware */
	void (*wlanbt)(unsigned int);
	/* the scheduler */
	void (*sched_pin)(void);
	void (*sched_unpin)(void);
	/* the system calls */
	struct fbsd_sysent *sysent;
	int (*copyin)(const void *uaddr, void *kaddr, size_t len);
} fbsd_kern;

/* the base of the direct map of the kernel */
uint64_t fbsd_dmap_base;

/* the image of the FreeBSD kernel, environment, and page tables, in the kernel */
static void *fbsd_image;
static uint64_t fbsd_image_size;
static void *fbsd_env_text;
static uint64_t fbsd_env_text_size;
static void *fbsd_pt_mem;

/* the number of the CPUs that are stopped */
static volatile int fbsd_halted_cpus;

/* the metadata and the environment block are built in the BSS of the module */
static uint8_t fbsd_meta_buf[1024];
static char fbsd_env_buf[4096];
static char fbsd_eap_hdd_key_hex[65];
static int fbsd_eap_hdd_key_valid;
static int fbsd_vram_gb;

/*
 * The change of the CR3 and the entry into the FreeBSD kernel.
 *
 * The transition is copied into a dead stub of the text of the kernel of
 * the console (the only memory that is executable and that the loader can
 * map at the same address before and after the change of the CR3), and the
 * entry into the kernel runs in the identity map of the loader.
 */
#define FBSD_HIDDEN __attribute__((visibility("hidden")))

extern uint8_t fbsd_transition[] FBSD_HIDDEN;
extern uint8_t fbsd_transition_end[] FBSD_HIDDEN;
extern uint8_t fbsd_enter_kernel[] FBSD_HIDDEN;
extern uint8_t fbsd_enter_kernel_end[] FBSD_HIDDEN;

/*
 * The arguments of the entry into the FreeBSD kernel (embedded in
 * fbsd_enter_kernel .. fbsd_enter_kernel_end and written into the copied
 * thunk on the scratch page).
 */
extern uint64_t fbsd_enter_entry FBSD_HIDDEN;
extern uint64_t fbsd_enter_gdt FBSD_HIDDEN;
extern uint64_t fbsd_enter_stack FBSD_HIDDEN;
extern uint64_t fbsd_enter_modulep FBSD_HIDDEN;
extern uint64_t fbsd_enter_kernend FBSD_HIDDEN;

typedef void (*fbsd_transition_t)(uint64_t cr3, uint64_t target);

struct fbsd_desc_ptr {
	uint16_t limit;
	uint64_t address;
} __attribute__((packed));

struct fbsd_desc_struct {
	uint16_t limit0;
	uint16_t base0;
	uint16_t base1: 8, type: 4, s: 1, dpl: 2, p: 1;
	uint16_t limit: 4, avl: 1, l: 1, d: 1, g: 1, base2: 8;
} __attribute__((packed));

/*
 * The layout of the page with the GDT and the thunk.
 *
 * The page is made executable (and read only) by the loader: the kernel
 * of the console refuses a page that is writable and executable at the same
 * time (the check of pmap_protect, "and eax, 6; cmp eax, 6"), so the
 * stack of the jump is on another page.
 */
#define FBSD_SCRATCH_GDT         0x000
#define FBSD_SCRATCH_GDTDESC     0x040
#define FBSD_SCRATCH_CODE        0x100

/* the offset of the stack of the jump inside its own page */
#define FBSD_STACK_OFFSET        0x200

void *fbsd_phys_ptr(uint64_t pa)
{
	return (void *)(fbsd_dmap_base + pa);
}

uint64_t fbsd_phys_addr(void *p)
{
	return (uint64_t)(uintptr_t)p - fbsd_dmap_base;
}

/*
 * kvaddr() - the address of a slot of the page tables, see
 * sys/amd64/include/pmap.h.
 */
static uint64_t kvaddr(uint64_t l4, uint64_t l3)
{
	return (~0ULL << 47) | (l4 << 39) | (l3 << 30);
}

int fbsd_orbis_init(void)
{
	uint64_t base = ps4_kernel_base();
	uint32_t dmpml4i;
	uint32_t dmpdpi;

	/*
	 * The direct map of the kernel comes first: the two globals that
	 * hold its indices (DMPML4I and DMPDPI) are read out of the kernel.
	 * The output of the loader goes through the direct map, so it has to
	 * be known before anything is printed.
	 */
	dmpml4i = *(uint32_t *)(base + sym_dmpml4i);
	dmpdpi = *(uint32_t *)(base + sym_dmpdpi);
	fbsd_dmap_base = kvaddr(dmpml4i, dmpdpi);

	fbsd_kern.kmem_alloc_contig = kdlsym(sym_kmem_alloc_contig);
	fbsd_kern.kmem_free = kdlsym(sym_kmem_free);
	fbsd_kern.pmap_extract = kdlsym(sym_pmap_extract);
	fbsd_kern.pmap_protect = kdlsym(sym_pmap_protect);
	fbsd_kern.kernel_map = (vm_map_t *)kdlsym(sym_kernel_map);
	/*
	 * The pmap of the kernel is a structure, not a pointer to a
	 * structure: the symbol is the address of the "struct pmap" of the
	 * kernel (the same as the kernel_pmap of FreeBSD, see
	 * sys/amd64/include/pmap.h:237).
	 */
	fbsd_kern.kernel_pmap_store = (pmap_t)kdlsym(sym_kernel_pmap_store);
	fbsd_kern.icc_query_nowait = kdlsym(sym_icc_query_nowait);
	fbsd_kern.smp_rendezvous = kdlsym(sym_smp_rendezvous);
	fbsd_kern.smp_no_rendevous_barrier = kdlsym(sym_smp_no_rendevous_barrier);
	fbsd_kern.wlanbt = kdlsym(sym_wlanbt);
	fbsd_kern.sched_pin = kdlsym(sym_sched_pin);
	fbsd_kern.sched_unpin = kdlsym(sym_sched_unpin);
	fbsd_kern.sysent = (struct fbsd_sysent *)kdlsym(sym_sysent);
	fbsd_kern.copyin = kdlsym(sym_copyin);

	if (!fbsd_kern.kmem_alloc_contig || !fbsd_kern.pmap_extract ||
	    !fbsd_kern.kernel_map || !fbsd_kern.kernel_pmap_store ||
	    !fbsd_kern.icc_query_nowait || !fbsd_kern.smp_rendezvous ||
	    !fbsd_kern.sched_pin || !fbsd_kern.sched_unpin ||
	    !fbsd_kern.sysent || !fbsd_kern.copyin) {
		fbsd_log("[fbsd] the symbols of the kernel are not all there\n");
		return -1;
	}

	{
		const uint8_t *raw = (const uint8_t *)(base + sym_eap_hdd_key);
		static const char hex[] = "0123456789abcdef";
		int nonzero = 0;

		for (int i = 0; i < 32; i++) {
			uint8_t b = (i < 16) ? raw[0xF - i] : raw[0x2F - i];
			if (b != 0)
				nonzero = 1;
			fbsd_eap_hdd_key_hex[i * 2] = hex[(b >> 4) & 0xF];
			fbsd_eap_hdd_key_hex[i * 2 + 1] = hex[b & 0xF];
		}
		fbsd_eap_hdd_key_hex[64] = '\0';
		fbsd_eap_hdd_key_valid = nonzero;
		if (nonzero)
			fbsd_log("[fbsd] recovered eap_hdd_key\n");
	}

	return 0;
}

static void *fbsd_alloc_range(uint64_t size, uint64_t low, uint64_t high,
			      uint64_t align)
{
	vm_offset_t ret;

	while (!(ret = fbsd_kern.kmem_alloc_contig(*fbsd_kern.kernel_map,
						   size,
						   M_ZERO | M_WAITOK,
						   (vm_paddr_t)low,
						   (vm_paddr_t)high,
						   (vm_paddr_t)align, 0,
						   VM_MEMATTR_DEFAULT)))
		;

	return (void *)ret;
}

void *fbsd_alloc_low(uint64_t size, uint64_t low)
{
	return fbsd_alloc_range(size, low, ~(uint64_t)0, 1);
}

/*
 * fbsd_kern_pa() - the physical address of an address of the kernel map.
 *
 * The addresses of the kernel map are the base of the kernel plus the
 * physical address (sys/amd64/include/vmparam.h), but the address of the
 * physical page is asked to the pmap of the kernel: it is the same thing
 * and it does not depend on the layout of the map.
 */
static uint64_t fbsd_kern_pa(uint64_t kaddr)
{
	return fbsd_kern.pmap_extract(fbsd_kern.kernel_pmap_store,
				      (vm_offset_t)kaddr);
}

/*
 * fbsd_window_maps() - does the window of the kernel map a physical
 * address?
 *
 * The pmap of the kernel is asked: it walks the page tables of the kernel
 * and it gives the physical address of a kernel address (0 when the
 * address is not mapped).
 */
int fbsd_window_maps(uint64_t base, uint64_t pa)
{
	return fbsd_kern.pmap_extract(fbsd_kern.kernel_pmap_store,
				      (vm_offset_t)(base + pa)) == pa;
}

/*
 * fbsd_pick_window() - the window of the kernel that maps the low memory
 * of the console.
 *
 * The FreeBSD kernel image is written at the physical address 0x1000
 * (kernphys, see sys/conf/ldscript.amd64:9) and the low memory of the
 * console is not mapped in every window of the kernel: the Orbis kernel
 * maps it in part only.
 *
 * The candidates are, in that order:
 *
 *   - the identity map of the kernel (the virtual address is the physical
 *     address: the kernel maps it at the slot 0 of its PML4, see
 *     sys/amd64/vm/pmap.c),
 *   - the direct map of the kernel (the window that the loader uses to
 *     reach the devices),
 *   - the kernel map (the base of the kernel plus the physical address).
 *
 * It returns 0 when the window is found and -1 when none of them maps the
 * memory.
 */
int fbsd_pick_window(uint64_t *window, uint64_t image_paddr,
		     uint64_t scratch_paddr)
{
	if (fbsd_window_maps(0, image_paddr) &&
	    fbsd_window_maps(0, scratch_paddr)) {
		*window = 0;
		return 0;
	}

	if (fbsd_window_maps(fbsd_dmap_base, image_paddr) &&
	    fbsd_window_maps(fbsd_dmap_base, scratch_paddr)) {
		*window = fbsd_dmap_base;
		return 0;
	}

	if (fbsd_window_maps(FBSD_KERNBASE, image_paddr) &&
	    fbsd_window_maps(FBSD_KERNBASE, scratch_paddr)) {
		*window = FBSD_KERNBASE;
		return 0;
	}

	return -1;
}

/*
 * fbsd_log_map() - what a window of the kernel maps in the low memory of
 * the console (a diagnostic).
 */
void fbsd_log_map(uint64_t base, const char *name)
{
	uint64_t pa;
	uint64_t start = 0;
	int in = 0;

	fbsd_log("[fbsd] the map of the %s (0x%llx):", name,
		 (unsigned long long)base);

	for (pa = 0; pa <= FBSD_MAP_END; pa += FBSD_PAGE_SIZE) {
		int mapped = pa < FBSD_MAP_END ?
			fbsd_window_maps(base, pa) : 0;

		if (mapped && !in) {
			start = pa;
			in = 1;
		}
		if (!mapped && in) {
			fbsd_log(" 0x%llx-0x%llx", (unsigned long long)start,
				 (unsigned long long)pa);
			in = 0;
		}
	}

	fbsd_log("\n");
}

/*
 * fbsd_log_windows() - what the windows of the kernel map.
 *
 * It is a diagnostic: it says which window of the kernel maps the low
 * memory of the console (where the FreeBSD kernel image goes).
 */
void fbsd_log_windows(void)
{
	fbsd_log("[fbsd] the direct map (0x%llx) maps the low memory: %s, "
		 "the kernel map (0x%llx) maps it: %s\n",
		 (unsigned long long)fbsd_dmap_base,
		 fbsd_window_maps(fbsd_dmap_base, FBSD_KERNPHYS) ?
		 "yes" : "no",
		 (unsigned long long)FBSD_KERNBASE,
		 fbsd_window_maps(FBSD_KERNBASE, FBSD_KERNPHYS) ?
		 "yes" : "no");
}

void fbsd_free_low(void *addr, uint64_t size)
{
	if (!addr)
		return;

	fbsd_kern.kmem_free(*fbsd_kern.kernel_map, (vm_offset_t)addr, size);
}

/*
 * fbsd_syscall_install() - replace the implementation of a system call of
 * the kernel of the console.
 */
void fbsd_syscall_install(int num, void *call, int narg)
{
	struct fbsd_sysent *sy = &fbsd_kern.sysent[num];
	uint64_t wp;

	fbsd_kern.sched_pin();

	wp = write_protect_disable();

	sy->sy_narg = narg;
	sy->sy_call = call;
	sy->sy_thrcnt = 1;

	write_protect_restore(wp);

	fbsd_kern.sched_unpin();
}

/*
 * fbsd_hook_install() - replace the entry of a function of the kernel with
 * a jump to a function of the module.
 *
 * The jump is 32 bits long when the distance allows it and 14 bytes long
 * otherwise (an indirect jump through the address that follows it).
 */
int fbsd_hook_install(void *target, void *hook)
{
	uint64_t t = (uint64_t)(uintptr_t)target;
	uint64_t h = (uint64_t)(uintptr_t)hook;
	int64_t displacement;
	uint64_t wp;

	if (!hook || !target)
		return 0;

	displacement = (int64_t)(t - (h + 5));

	fbsd_kern.sched_pin();

	wp = write_protect_disable();

	if (displacement < -0x80000000LL || displacement > 0x7fffffffLL) {
		/* an indirect jump: ff 25 00 00 00 00 <the address> */
		uint8_t jmp[14];

		jmp[0] = 0xff;
		jmp[1] = 0x25;
		jmp[2] = 0x00;
		jmp[3] = 0x00;
		jmp[4] = 0x00;
		jmp[5] = 0x00;
		*(uint64_t *)(jmp + 6) = h;
		fbsd_memcpy(target, jmp, sizeof(jmp));
	} else {
		/* a relative jump: e9 <the displacement> */
		uint8_t jmp[5];

		jmp[0] = 0xe9;
		*(int32_t *)(jmp + 1) = (int32_t)displacement;
		fbsd_memcpy(target, jmp, sizeof(jmp));
	}

	wbinvd();

	write_protect_restore(wp);

	fbsd_kern.sched_unpin();

	return 1;
}

/*
 * fbsd_sys_kexec() - the system call that carries the FreeBSD kernel
 * image from the userland to the kernel.
 */
int fbsd_sys_kexec(void *td, struct fbsd_loader_args *uap)
{
	int err = 0;
	int (*copyin)(const void *uaddr, void *kaddr, size_t len) =
		td ? fbsd_kern.copyin : NULL;

	fbsd_step(FBSD_STEP_HANDOVER, "the kernel image is handed over "
		 "(%llu bytes, the environment is %llu bytes)",
		 (unsigned long long)uap->image_size,
		 (unsigned long long)uap->env_size);

	if (!uap->image || !uap->image_size) {
		fbsd_step(FBSD_STEP_HANDOVER, "there is no kernel image");
		err = EINVAL;
		goto cleanup;
	}

	/*
	 * The image is copied into the memory of the kernel so that the
	 * buffer of the userland can be released before the console shuts
	 * down.  It is allocated above the FreeBSD kernel image: the image
	 * is written over the low memory and the buffer is still in use
	 * when it happens.
	 */
	fbsd_step(FBSD_STEP_COPY, "the kernel image is copied into the "
		 "kernel memory");

	fbsd_image = fbsd_alloc_low(uap->image_size, FBSD_IMAGE_LIMIT);
	if (!fbsd_image) {
		fbsd_step(FBSD_STEP_COPY, "the kernel memory is exhausted");
		err = ENOMEM;
		goto cleanup;
	}
	fbsd_image_size = uap->image_size;

	if (copyin) {
		err = copyin(uap->image, fbsd_image, uap->image_size);
	} else {
		fbsd_memcpy(fbsd_image, uap->image, uap->image_size);
	}
	if (err) {
		fbsd_step(FBSD_STEP_COPY, "the kernel image could not be read "
			 "from the user space");
		goto cleanup;
	}

	/* the optional environment text */
	if (uap->env && uap->env_size) {
		fbsd_env_text = fbsd_alloc_low(uap->env_size, FBSD_IMAGE_LIMIT);
		if (!fbsd_env_text) {
			fbsd_step(FBSD_STEP_ENV, "the kernel memory is "
				 "exhausted");
			err = ENOMEM;
			goto cleanup;
		}
		fbsd_env_text_size = uap->env_size;
		fbsd_step(FBSD_STEP_ENV, "the environment is copied into the "
			 "kernel memory");
		if (copyin) {
			err = copyin(uap->env, fbsd_env_text, uap->env_size);
		} else {
			fbsd_memcpy(fbsd_env_text, uap->env, uap->env_size);
		}
		if (err) {
			fbsd_step(FBSD_STEP_ENV, "the environment could not be "
				 "read from the user space");
			goto cleanup;
		}
	}

	/*
	 * Pre-allocate the FreeBSD bootstrap page tables (< 2 GiB so
	 * amd64_loadaddr() can walk %cr3 via the 4 GiB identity map) while
	 * Orbis is still running normally, avoiding any kernel heap
	 * allocations after APs are halted and interrupts are disabled.
	 */
	fbsd_pt_mem = fbsd_alloc_range(FBSD_PT_PAGES * FBSD_PAGE_SIZE,
				       FBSD_IMAGE_LIMIT,
				       FBSD_PT_HIGH_LIMIT, FBSD_PAGE_SIZE);
	if (!fbsd_pt_mem) {
		fbsd_step(FBSD_STEP_COPY, "the page tables could not be "
			 "allocated");
		err = ENOMEM;
		goto cleanup;
	}

	/*
	 * The hook of the final shutdown function of the console: this is
	 * where the boot happens.
	 */
	if (!fbsd_hook_install(fbsd_kern.icc_query_nowait,
			       (void *)fbsd_hook_icc_query_nowait)) {
		fbsd_step(FBSD_STEP_HOOK, "the hook of the shutdown could not "
			 "be installed");
		err = EINVAL;
		goto cleanup;
	}

	fbsd_step(FBSD_STEP_ARMED, "the boot is armed: shut the console down");

	return 0;

cleanup:
	fbsd_free_low(fbsd_pt_mem, FBSD_PT_PAGES * FBSD_PAGE_SIZE);
	fbsd_free_low(fbsd_env_text, fbsd_env_text_size);
	fbsd_free_low(fbsd_image, fbsd_image_size);
	fbsd_pt_mem = NULL;
	fbsd_env_text = NULL;
	fbsd_env_text_size = 0;
	fbsd_image = NULL;
	fbsd_image_size = 0;
	return err;
}

/*
 * find_char() - the first occurrence of a character in a buffer.
 */
static const char *find_char(const char *s, uint64_t len, char c)
{
	uint64_t i;

	for (i = 0; i < len; i++)
		if (s[i] == c)
			return s + i;

	return NULL;
}

/*
 * format_hex_u64() - format a 64-bit integer as "0x<hex>" without libc.
 */
static void format_hex_u64(uint64_t val, char *out)
{
	static const char hex[] = "0123456789abcdef";
	char tmp[16];
	int n = 0;
	int i;

	out[0] = '0';
	out[1] = 'x';
	if (val == 0) {
		out[2] = '0';
		out[3] = '\0';
		return;
	}
	while (val != 0) {
		tmp[n++] = hex[val & 0xf];
		val >>= 4;
	}
	for (i = 0; i < n; i++)
		out[2 + i] = tmp[n - 1 - i];
	out[2 + n] = '\0';
}

/*
 * build_env() - turn the environment text into the environment block of the
 * kernel.  The format is NUL separated "name=value" strings terminated by
 * one extra NUL (sys/kern/kern_environment.c:572).
 */
static void build_env(struct fbsd_buf *b)
{
	const char *p = (const char *)fbsd_env_text;
	uint64_t left = fbsd_env_text_size;
	char vram_base_str[20];
	char vram_size_str[20];
	char vram_gb_str[2];
	int vgb = fbsd_vram_gb;

	if (vgb < FBSD_MIN_VRAM_GB || vgb > FBSD_MAX_VRAM_GB)
		vgb = FBSD_DEFAULT_VRAM_GB;

	/* the entries of the userland come first, so that they win over the
	 * defaults (the kernel uses the first match it finds) */
	while (p && left > 0) {
		const char *nl = find_char(p, left, '\n');
		uint64_t linelen = nl ? (uint64_t)(nl - p) : left;
		uint64_t consumed = nl ? linelen + 1 : left;
		uint64_t start = 0;

		/* trim trailing and leading whitespace */
		while (linelen > 0 && (p[linelen - 1] == '\r' ||
				       p[linelen - 1] == ' ' ||
				       p[linelen - 1] == '\t'))
			linelen--;
		while (start < linelen && (p[start] == ' ' ||
					   p[start] == '\t'))
			start++;

		/* only non-comment "name=value" entries are useful */
		if (linelen > start && p[start] != '#' &&
		    find_char(p + start, linelen - start, '=')) {
			fbsd_buf_put(b, p + start, linelen - start);
			fbsd_buf_put(b, "\0", 1);
		}

		p += consumed;
		left -= consumed;
	}

	/* loader-computed hardware parameters and defaults */
	if (fbsd_eap_hdd_key_valid)
		fbsd_env_add(b, "ps4.eap_hdd_key", fbsd_eap_hdd_key_hex);
	format_hex_u64(FBSD_VRAM_BASE, vram_base_str);
	format_hex_u64(fbsd_vram_size_bytes(vgb), vram_size_str);
	vram_gb_str[0] = (char)('0' + vgb);
	vram_gb_str[1] = '\0';
	fbsd_env_add(b, "ps4.vram_base", vram_base_str);
	fbsd_env_add(b, "ps4.vram_size", vram_size_str);
	fbsd_env_add(b, "ps4.vram_gb", vram_gb_str);
	fbsd_env_add(b, "vfs.root.mountfrom", "ext2fs:/dev/md0");
	fbsd_env_add(b, "kern.timecounter.smp_tsc", "1");
	fbsd_env_finish(b);
}

/*
 * setup_gdt() - build the GDT of the loader.  The layout is the one the
 * Linux payload uses: a code segment of base 0 at the selector 0x10 and a
 * data segment of base 0 at the selector 0x18.  The FreeBSD kernel loads
 * its own GDT (and reloads CS and SS) in hammer_time(),
 * sys/amd64/amd64/machdep.c:1728.
 */
static void setup_gdt(uint8_t *gdt_area, uint64_t *gdt_desc_addr)
{
	struct fbsd_desc_ptr gdt_ptr;
	struct fbsd_desc_struct *desc = (struct fbsd_desc_struct *)gdt_area;

	gdt_ptr.limit = sizeof(struct fbsd_desc_struct) * 0x100 - 1;
	gdt_ptr.address = fbsd_phys_addr(gdt_area);

	fbsd_memset(desc, 0, gdt_ptr.limit + 1);

	/* 0x10: code, base 0, 64 bit */
	desc[2].limit0 = 0xffff;
	desc[2].base0 = 0x0000;
	desc[2].base1 = 0x0000;
	desc[2].type = SEG_TYPE_CODE | SEG_TYPE_EXEC_READ;
	desc[2].s = 1;
	desc[2].dpl = 0;
	desc[2].p = 1;
	desc[2].limit = 0xf;
	desc[2].avl = 0;
	desc[2].l = 1;
	desc[2].d = 0;
	desc[2].g = 0;
	desc[2].base2 = 0x00;

	/* 0x18: data, base 0 */
	desc[3].limit0 = 0xffff;
	desc[3].base0 = 0x0000;
	desc[3].base1 = 0x0000;
	desc[3].type = SEG_TYPE_DATA | SEG_TYPE_READ_WRITE;
	desc[3].s = 1;
	desc[3].dpl = 0;
	desc[3].p = 1;
	desc[3].limit = 0xf;
	desc[3].avl = 0;
	desc[3].l = 0;
	desc[3].d = 0;
	desc[3].g = 0;
	desc[3].base2 = 0x00;

	/* 0x20: task segment (unused) */
	desc[4].limit0 = 0x0000;
	desc[4].base0 = 0x0000;
	desc[4].base1 = 0x0000;
	desc[4].type = SEG_TYPE_TSS;
	desc[4].s = 1;
	desc[4].dpl = 0;
	desc[4].p = 1;
	desc[4].limit = 0x0;
	desc[4].avl = 0;
	desc[4].l = 0;
	desc[4].d = 0;
	desc[4].g = 0;
	desc[4].base2 = 0x00;

	fbsd_memcpy(gdt_desc_addr, &gdt_ptr, sizeof(gdt_ptr));
}

/*
 * fbsd_boot() - place the kernel, build the boot state and jump.
 *
 * The order matters: everything that lives in the kernel of the console has
 * to be used before the FreeBSD kernel image is written over the low
 * memory (the kernel of the console may have data there), and the image has
 * to be in place before the jump.
 */
static void fbsd_boot(void)
{
	struct fbsd_elf_info elf;
	struct fbsd_bios_smap smap[FBSD_SMAP_MAX];
	struct fbsd_pagetables pt;
	struct fbsd_layout layout;
	struct fbsd_buf mb, eb;
	uint64_t smap_count;
	uint64_t tables_phys;
	uint64_t window;
	uint64_t stub_phys;
	void *stub;
	void *tables;
	uint8_t *scratch;
	uint8_t *stack;

	if (!fbsd_image) {
		fbsd_step(FBSD_STEP_PARSE, "there is no kernel image");
		return;
	}

	/* 1. The kernel image is parsed. */
	fbsd_step(FBSD_STEP_PARSE, "the kernel image is parsed");

	if (fbsd_parse_elf(fbsd_image, fbsd_image_size, &elf) < 0) {
		fbsd_step(FBSD_STEP_PARSE, "the kernel image is not a valid "
			 "ELF64 image");
		return;
	}
	fbsd_step(FBSD_STEP_PARSE, "the entry is 0x%llx, there are %d segments "
		 "and the image loads at 0x%llx%s",
		 (unsigned long long)elf.entry, elf.nseg,
		 (unsigned long long)elf.load_paddr,
		 elf.relocated ? " (relocated from 0x200000)" : "");

	if (elf.load_paddr != FBSD_KERNPHYS &&
	    !(elf.relocated && elf.load_paddr == FBSD_KERNPHYS_RELOC)) {
		fbsd_step(FBSD_STEP_PARSE, "unsupported kernel load address 0x%llx "
			  "(expected 0x%llx or 0x%llx)",
			  (unsigned long long)elf.load_paddr,
			  (unsigned long long)FBSD_KERNPHYS,
			  (unsigned long long)FBSD_KERNLOAD_RELOC);
		return;
	}

	/*
	 * The kernel image is written over the low memory, so the module
	 * must not be there: it is the code that writes the image.
	 *
	 * The module moves itself above the image when it starts (it does
	 * not know the size of the image then), so this is the last check.
	 */
	{
		uint64_t self_pa = fbsd_kern_pa(ps4_image_base());

		if (self_pa >= elf.load_paddr && self_pa < elf.image_end) {
			fbsd_step(FBSD_STEP_PARSE, "the module is at the "
				 "physical address 0x%llx, which is where the "
				 "kernel image goes",
				 (unsigned long long)self_pa);
			return;
		}
	}

	/* 2. The memory map and the environment block. */
	{
		uint64_t vram_bytes = fbsd_vram_size_bytes(fbsd_vram_gb);
		uint64_t high_ram = FBSD_HIGH_RAM_TOTAL - vram_bytes;

		fbsd_step(FBSD_STEP_STATE, "memory split: ps4.vram_gb=%d "
			 "(VRAM 0x%llx bytes @ 0x%llx, high CPU RAM 0x%llx bytes)",
			 fbsd_vram_gb,
			 (unsigned long long)vram_bytes,
			 (unsigned long long)FBSD_VRAM_BASE,
			 (unsigned long long)high_ram);
	}

	smap_count = fbsd_build_smap_vram(smap, FBSD_SMAP_MAX, fbsd_vram_gb);

	fbsd_buf_init(&eb, fbsd_env_buf, sizeof(fbsd_env_buf));
	build_env(&eb);
	if (eb.error) {
		fbsd_step(FBSD_STEP_STATE, "the environment does not fit");
		return;
	}

	/* 3. Where everything goes. */
	if (fbsd_plan_layout(&elf, smap_count, eb.used, &layout) < 0) {
		fbsd_step(FBSD_STEP_LAYOUT, "the boot state does not fit");
		return;
	}

	{
		uint64_t self_pa = fbsd_kern_pa(ps4_image_base());

		if (self_pa >= layout.image_paddr && self_pa < layout.first) {
			fbsd_step(FBSD_STEP_LAYOUT, "the module at 0x%llx "
				 "overlaps the boot layout [0x%llx, 0x%llx)",
				 (unsigned long long)self_pa,
				 (unsigned long long)layout.image_paddr,
				 (unsigned long long)layout.first);
			return;
		}
	}

	fbsd_step(FBSD_STEP_LAYOUT, "the image is 0x%llx-0x%llx, the scratch "
		 "page is at 0x%llx, the environment at 0x%llx, the metadata at "
		 "0x%llx, the kernel may allocate at 0x%llx and the first is "
		 "0x%llx",
		 (unsigned long long)layout.image_paddr,
		 (unsigned long long)layout.image_end,
		 (unsigned long long)layout.scratch_paddr,
		 (unsigned long long)layout.env_paddr,
		 (unsigned long long)layout.meta_paddr,
		 (unsigned long long)layout.kernend,
		 (unsigned long long)layout.first);

	fbsd_buf_init(&mb, fbsd_meta_buf, sizeof(fbsd_meta_buf));
	fbsd_build_metadata(&mb, layout.modinfo_addr, layout.modinfo_size,
			    layout.envp_arg, FBSD_RB_VERBOSE, smap, smap_count);
	if (mb.error) {
		fbsd_step(FBSD_STEP_STATE, "the metadata does not fit");
		return;
	}
	if (mb.used != fbsd_metadata_size(smap_count)) {
		fbsd_step(FBSD_STEP_STATE, "the size of the metadata is wrong");
		return;
	}

	fbsd_step(FBSD_STEP_STATE, "the metadata is %llu bytes and the "
		 "environment is %llu bytes",
		 (unsigned long long)mb.used, (unsigned long long)eb.used);

	/*
	 * 4. The page tables.  They come from the memory of the kernel above
	 * the FreeBSD kernel image: the low memory belongs to the FreeBSD
	 * kernel.
	 *
	 * The stub of the text of the kernel of the console that changes the
	 * CR3 is mapped at the same address as well: the instruction that
	 * follows the change has to be fetched.
	 */
	stub = kdlsym(sym_trap_trampoline_0);
	if (!stub) {
		fbsd_step(FBSD_STEP_PAGES, "the kernel has no dead stub for the "
			 "change of the page tables");
		return;
	}
	stub_phys = fbsd_kern_pa((uint64_t)(uintptr_t)stub);
	if (!stub_phys) {
		fbsd_step(FBSD_STEP_PAGES, "the dead stub of the kernel is not "
			 "mapped");
		return;
	}

	tables = fbsd_pt_mem;
	if (!tables) {
		fbsd_step(FBSD_STEP_PAGES, "the page tables were not "
			 "pre-allocated");
		return;
	}
	tables_phys = fbsd_kern_pa((uint64_t)(uintptr_t)tables);
	if (tables_phys < layout.first) {
		fbsd_step(FBSD_STEP_PAGES, "the page tables at 0x%llx overlap "
			 "the boot layout (first=0x%llx)",
			 (unsigned long long)tables_phys,
			 (unsigned long long)layout.first);
		return;
	}
	if (tables_phys & FBSD_PAGE_MASK) {
		uint64_t misalign = tables_phys & FBSD_PAGE_MASK;

		tables_phys -= misalign;
		tables = (uint8_t *)tables - misalign;
	}
	if (fbsd_build_pagetables_reloc(tables, tables_phys, layout.kernphys,
					layout.first,
					(fbsd_dmap_base >> 39) & 0x1ff,
					(uint64_t)(uintptr_t)stub,
					stub_phys, &pt) < 0) {
		fbsd_step(FBSD_STEP_PAGES, "the page tables could not be built");
		return;
	}
	fbsd_step(FBSD_STEP_PAGES, "the page tables are at 0x%llx (the cr3 is "
		 "0x%llx)", (unsigned long long)tables_phys,
		 (unsigned long long)pt.base_phys);

	/*
	 * 5. The window of the kernel that maps the low memory: the image,
	 * the scratch page, the metadata and the environment are written
	 * through it.
	 */
	if (fbsd_pick_window(&window, layout.image_paddr,
			     layout.kernend - FBSD_PAGE_SIZE) < 0) {
		fbsd_step(FBSD_STEP_SCRATCH, "the low memory of the console is "
			 "not mapped in the kernel (the direct map is at "
			 "0x%llx and the kernel map at 0x%llx)",
			 (unsigned long long)fbsd_dmap_base,
			 (unsigned long long)FBSD_KERNBASE);
		return;
	}

	fbsd_step(FBSD_STEP_SCRATCH, "the window that maps the low memory is "
		 "at 0x%llx", (unsigned long long)window);

	/* 6. The scratch page: the GDT of the loader. */
	fbsd_step(FBSD_STEP_SCRATCH, "the GDT is prepared");

	scratch = (uint8_t *)(window + layout.scratch_paddr);
	fbsd_memset(scratch, 0, FBSD_PAGE_SIZE);
	setup_gdt(scratch + FBSD_SCRATCH_GDT,
		  (uint64_t *)(scratch + FBSD_SCRATCH_GDTDESC));

	stack = (uint8_t *)(window + layout.stack_paddr);
	fbsd_memset(stack, 0, FBSD_PAGE_SIZE);

	/*
	 * 6. From here on the kernel of the console must not be used any
	 * more: the FreeBSD kernel image is written over the low memory.
	 */
	fbsd_step(FBSD_STEP_PLACE, "the kernel image is copied to 0x%llx",
		  (unsigned long long)layout.image_paddr);

	if (fbsd_place_image((void *)window, fbsd_image,
			     fbsd_image_size, &elf) < 0) {
		fbsd_step(FBSD_STEP_PLACE, "the kernel image could not be "
			 "placed");
		return;
	}

	/* 7. The metadata and the environment. */
	fbsd_step(FBSD_STEP_WRITE, "the metadata and the environment are "
		 "written");

	fbsd_memcpy((void *)(window + layout.meta_paddr), fbsd_meta_buf,
		    mb.used);
	fbsd_memcpy((void *)(window + layout.env_paddr), fbsd_env_buf, eb.used);

	fbsd_step(FBSD_STEP_JUMP, "jumping into the FreeBSD kernel at 0x%llx",
		  (unsigned long long)elf.entry);

	/*
	 * 8. Go.
	 *
	 * The change of the CR3 is made by a stub in the text of the kernel
	 * of the console: it is the only memory that is executable and that
	 * the loader can map at the same address before and after the
	 * change.  The stub jumps to the code that enters the kernel, which
	 * runs in the identity map of the loader.
	 *
	 * The lgdt descriptor and the stack are addressed through the
	 * window: the lgdt operand is a virtual address and the stack has to
	 * stay reachable after the change of the CR3.
	 */
	{
		size_t enter_size = (size_t)(fbsd_enter_kernel_end -
					     fbsd_enter_kernel);
		uint8_t *enter_dst = scratch + FBSD_SCRATCH_CODE;
		uint64_t wp;

		if (FBSD_SCRATCH_CODE + enter_size > FBSD_PAGE_SIZE) {
			fbsd_step(FBSD_STEP_JUMP, "the entry thunk does not "
				 "fit on the scratch page");
			return;
		}

		/*
		 * Copy the entry thunk and its arguments onto the single
		 * physically-contiguous scratch page (< 16 MiB), because the
		 * module itself is in kmem_alloc memory (non-contiguous and
		 * potentially above 4 GiB).
		 */
		fbsd_memcpy(enter_dst, fbsd_enter_kernel, enter_size);

#define SET_THUNK_ARG(sym, val) do { \
	size_t off = (size_t)((uint8_t *)&(sym) - fbsd_enter_kernel); \
	uint64_t v = (val); \
	fbsd_memcpy(enter_dst + off, &v, sizeof(v)); \
} while (0)

		SET_THUNK_ARG(fbsd_enter_entry, elf.entry);
		SET_THUNK_ARG(fbsd_enter_gdt,
			      layout.scratch_paddr + FBSD_SCRATCH_GDTDESC);
		SET_THUNK_ARG(fbsd_enter_stack,
			      layout.stack_paddr + FBSD_STACK_OFFSET);
		SET_THUNK_ARG(fbsd_enter_modulep, layout.modulep_arg);
		SET_THUNK_ARG(fbsd_enter_kernend, layout.kernend_arg);
#undef SET_THUNK_ARG

		/* the transition is copied into the dead stub of the kernel */
		wp = write_protect_disable();
		fbsd_memcpy(stub, fbsd_transition,
			    fbsd_transition_end - fbsd_transition);
		write_protect_restore(wp);

		fbsd_step(FBSD_STEP_JUMP, "the page tables are switched and the "
			 "kernel is entered at 0x%llx",
			 (unsigned long long)elf.entry);

		/*
		 * The stub changes the CR3 and jumps to the entry code in the
		 * identity map on the scratch page.
		 */
		((fbsd_transition_t)stub)(
			pt.base_phys,
			layout.scratch_paddr + FBSD_SCRATCH_CODE);
	}

	/* it should never reach here */
	fbsd_step(FBSD_STEP_JUMP, "the kernel returned (?): the boot failed");
}

/*
 * configure_vram() - move the GPU memory controller VRAM aperture out of low
 * RAM into [FBSD_VRAM_BASE, FBSD_VRAM_BASE + vram_size) before booting FreeBSD.
 * Matches ps4-kexec so [0x7f000000, 0x80000000) is safely reclaimed as CPU RAM.
 */
static void configure_vram(void)
{
	uint64_t mmio_base = 0xe4800000ULL;
	uint64_t fb_base = 0x0f00000000ULL;
	uint64_t vram_size = fbsd_vram_size_bytes(fbsd_vram_gb);
	uint64_t fb_top = fb_base + vram_size - 1;

	/* Quiesce stale Orbis GPU IH ring buffer DMA before booting FreeBSD. */
	{
		volatile uint32_t *ih_cntl =
			(volatile uint32_t *)fbsd_phys_ptr(mmio_base + 0x3e00);
		*ih_cntl = *ih_cntl & ~((1u << 0) | (1u << 8));
		*(volatile uint32_t *)fbsd_phys_ptr(mmio_base + 0x3e08) = 0;
		*(volatile uint32_t *)fbsd_phys_ptr(mmio_base + 0x3e0c) = 0;
	}

	*(volatile uint32_t *)fbsd_phys_ptr(mmio_base + 0x2024) = 0;
	*(volatile uint32_t *)fbsd_phys_ptr(mmio_base + 0x2c04) = 0;

	*(volatile uint32_t *)fbsd_phys_ptr(mmio_base + 0x2024) =
		(uint32_t)(((fb_top >> 24) << 16) | (fb_base >> 24));
	*(volatile uint32_t *)fbsd_phys_ptr(mmio_base + 0x2068) =
		(uint32_t)(FBSD_VRAM_BASE >> 22);
	*(volatile uint32_t *)fbsd_phys_ptr(mmio_base + 0x2c04) =
		(uint32_t)(fb_base >> 8);
	*(volatile uint32_t *)fbsd_phys_ptr(mmio_base + 0x5428) =
		(uint32_t)(vram_size >> 20);
}

/*
 * setup_mtrr() - the types of the memory that the kernel expects.
 *
 * AMD Jaguar has 40-bit physical addresses and 8 variable MTRRs.  We mark
 * [0, 2G) and [4G, 10G) as WB, then overlay up to two power-of-two UC MTRRs
 * over the GPU VRAM region [4G, 4G + vram_gb * 1G) (on x86, UC overrides WB).
 */
static void setup_mtrr(void)
{
#define IA32_MTRR_DEF_TYPE 0x2ff
#define MTRR_BASE(i)      (0x200 + 2 * (i))
#define MTRR_MASK(i)      (0x201 + 2 * (i))
#define MTRR_MASK_1G      0xffc0000800ULL
#define MTRR_MASK_2G      0xff80000800ULL
#define MTRR_MASK_4G      0xff00000800ULL

	uint64_t cr0 = cr0_read();
	int vgb = fbsd_vram_gb;
	int next_mtrr = 3;
	int i;

	if (vgb < FBSD_MIN_VRAM_GB || vgb > FBSD_MAX_VRAM_GB)
		vgb = FBSD_DEFAULT_VRAM_GB;

	disable_interrupts();
	cr0_write((cr0 | CR0_CD) & (~(uint64_t)CR0_NW));
	wbinvd();
	cr3_write(cr3_read());	/* the flush of the TLB */

	wrmsr(IA32_MTRR_DEF_TYPE, 0);	/* the MTRRs are disabled */

	/* the low memory (0GB-2GB) is WB */
	wrmsr(MTRR_BASE(0), 0x0000000006ULL);
	wrmsr(MTRR_MASK(0), MTRR_MASK_2G);
	/* the high memory (4GB-8GB) is WB */
	wrmsr(MTRR_BASE(1), 0x0100000006ULL);
	wrmsr(MTRR_MASK(1), MTRR_MASK_4G);
	/* the high memory (8GB-10GB) is WB */
	wrmsr(MTRR_BASE(2), 0x0200000006ULL);
	wrmsr(MTRR_MASK(2), MTRR_MASK_2G);

	/* overlay GPU VRAM [4GB, 4GB + vram_gb*1GB) as UC using valid power-of-2 ranges */
	switch (vgb) {
	case 1:
		wrmsr(MTRR_BASE(3), 0x0100000000ULL);
		wrmsr(MTRR_MASK(3), MTRR_MASK_1G);
		next_mtrr = 4;
		break;
	case 2:
		wrmsr(MTRR_BASE(3), 0x0100000000ULL);
		wrmsr(MTRR_MASK(3), MTRR_MASK_2G);
		next_mtrr = 4;
		break;
	case 3:
		wrmsr(MTRR_BASE(3), 0x0100000000ULL);
		wrmsr(MTRR_MASK(3), MTRR_MASK_2G);
		wrmsr(MTRR_BASE(4), 0x0180000000ULL);
		wrmsr(MTRR_MASK(4), MTRR_MASK_1G);
		next_mtrr = 5;
		break;
	case 4:
		wrmsr(MTRR_BASE(3), 0x0100000000ULL);
		wrmsr(MTRR_MASK(3), MTRR_MASK_4G);
		next_mtrr = 4;
		break;
	case 5:
		wrmsr(MTRR_BASE(3), 0x0100000000ULL);
		wrmsr(MTRR_MASK(3), MTRR_MASK_4G);
		wrmsr(MTRR_BASE(4), 0x0200000000ULL);
		wrmsr(MTRR_MASK(4), MTRR_MASK_1G);
		next_mtrr = 5;
		break;
	default: /* 6 GiB (covers all high GDDR5 up to 0x280000000) */
		wrmsr(MTRR_BASE(3), 0x0100000000ULL);
		wrmsr(MTRR_MASK(3), MTRR_MASK_4G);
		wrmsr(MTRR_BASE(4), 0x0200000000ULL);
		wrmsr(MTRR_MASK(4), MTRR_MASK_2G);
		next_mtrr = 5;
		break;
	}

	/* clear any unused variable MTRRs left behind by Orbis */
	for (i = next_mtrr; i < 8; i++) {
		wrmsr(MTRR_BASE(i), 0);
		wrmsr(MTRR_MASK(i), 0);
	}

	wbinvd();
	cr3_write(cr3_read());
	wrmsr(IA32_MTRR_DEF_TYPE, (3 << 10));	/* on, the default is UC */
	cr0_write(cr0);
	/* Keep interrupts disabled for the remainder of the handover. */

#undef IA32_MTRR_DEF_TYPE
#undef MTRR_BASE
#undef MTRR_MASK
#undef MTRR_MASK_1G
#undef MTRR_MASK_2G
#undef MTRR_MASK_4G
}

/*
 * cleanup_interrupts() - reset the local APIC of the CPU.
 */
static void cleanup_interrupts(void)
{
	int i;

	disable_interrupts();

	*(volatile uint32_t *)fbsd_phys_ptr(0xfee00410) = 1;
	for (i = 0x320; i < 0x380; i += 0x10)
		*(volatile uint32_t *)fbsd_phys_ptr(0xfee00000 + i) = 0x10000;
	for (i = 0x480; i < 0x500; i += 0x10)
		*(volatile uint32_t *)fbsd_phys_ptr(0xfee00000 + i) = 0xffffffff;
	for (i = 0x500; i < 0x540; i += 0x10)
		*(volatile uint32_t *)fbsd_phys_ptr(0xfee00000 + i) = 0x10000;
	*(volatile uint32_t *)fbsd_phys_ptr(0xfee00410) = 0;

	/* the offset of the thresholding of the LVT */
	wrmsr(0x413, (1L << 24) | (1L << 52));
	wrmsr(0xc0000408, (1L << 24) | (1L << 52));
}

/*
 * fbsd_cpu_quiesce_gate() - it runs on every CPU: the boot processor
 * continues with the boot once the other CPUs have stopped.
 */
static void fbsd_cpu_quiesce_gate(void *arg)
{
	int i;

	/* the pages of the kernel have to be writable */
	cr0_write(cr0_read() & ~CR0_WP);

	cleanup_interrupts();
	setup_mtrr();

	/*
	 * The FPU and the SSE have to be available for the kernel: the
	 * compiler turns the copies of the printf into SSE2 code and the
	 * kernel of the console leaves the thread with the FPU busy (the
	 * CR0.TS bit), so an instruction that uses the FPU would raise
	 * "device not available".
	 */
	fpu_enable();

	if (fbsd_curcpu() != 0) {
		/* it is not the boot processor: it stops here */
		__sync_fetch_and_add(&fbsd_halted_cpus, 1);
		cpu_stop();
	}

	fbsd_step(FBSD_STEP_INTERRUPTS, "the interrupts of the CPU are "
		 "cleaned up");
	fbsd_step(FBSD_STEP_MTRR, "the MTRRs are set up");

	fbsd_step(FBSD_STEP_WAIT, "waiting for the secondary CPUs");

	while (!__sync_bool_compare_and_swap(&fbsd_halted_cpus, 7, 7))
		;

	fbsd_step(FBSD_STEP_QUIESCE, "the secondary CPUs are quiesced");

	/* the IOMMU is disabled */
	*(volatile uint64_t *)fbsd_phys_ptr(0xfc000018) &= ~1ULL;

	/* the MSIs of Aeolia are disabled */
	for (i = 0; i < 8; i++)
		*(volatile uint32_t *)fbsd_phys_ptr(0xd03c844c + i * 4) = 0;

	/* the timers of the HPET are stopped */
	*(volatile uint64_t *)fbsd_phys_ptr(0xd0382010) = 0;
	*(volatile uint64_t *)fbsd_phys_ptr(0xd0382100) = 0;
	*(volatile uint64_t *)fbsd_phys_ptr(0xd0382120) = 0;
	*(volatile uint64_t *)fbsd_phys_ptr(0xd0382140) = 0;
	*(volatile uint64_t *)fbsd_phys_ptr(0xd0382160) = 0;

	/* move GPU VRAM aperture to high GDDR5 before resetting GPU rings */
	configure_vram();

	/* the GPU is reset */
	*(volatile uint64_t *)fbsd_phys_ptr(0xe48086d8) = 0x15000000;
	*(volatile uint64_t *)fbsd_phys_ptr(0xe4808234) = 0x50000000;
	*(volatile uint64_t *)fbsd_phys_ptr(0xe480d048) = 1;
	*(volatile uint64_t *)fbsd_phys_ptr(0xe480d848) = 1;
	*(volatile uint64_t *)fbsd_phys_ptr(0xe480c300) = 0;

	*(volatile uint64_t *)fbsd_phys_ptr(0xe480c1a8) &= ~0x180000ULL;
	*(volatile uint64_t *)fbsd_phys_ptr(0xe4808020) |= 0x30005ULL;
	*(volatile uint64_t *)fbsd_phys_ptr(0xe4808020) &= ~0x30005ULL;
	*(volatile uint64_t *)fbsd_phys_ptr(0xe4800e60) |= 0x00100140ULL;
	*(volatile uint64_t *)fbsd_phys_ptr(0xe4800e60) &= ~0x00100140ULL;

	/*
	 * Enable AMD Liverpool Azalia HDA audio endpoints and set clean pin
	 * configuration defaults before booting FreeBSD (matches ps4-kexec):
	 *   Pin 0 (0x5e00): HDMI/DP digital out  (0x185600f0)
	 *   Pin 1 (0x5e18): Not connected        (0x500000f0)
	 *   Pin 2 (0x5e30): Optical S/PDIF out   (0x014510f0)
	 */
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e00) = 0x154;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e04) = 0x80000000;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e18) = 0x154;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e1c) = 0x00000000;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e30) = 0x154;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e34) = 0x80000000;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4813404) = 1;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe481340c) = 1;

	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e00) = 0x156;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e04) = 0x185600f0;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e18) = 0x156;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e1c) = 0x500000f0;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e30) = 0x156;
	*(volatile uint32_t *)fbsd_phys_ptr(0xe4805e34) = 0x014510f0;

	fbsd_boot();
}

/*
 * fbsd_silence_console() - the console of the kernel of the console goes
 * quiet.
 *
 * The kernel of the console panics while it shuts down (the FPU is not
 * available any more at that point) and it dumps its state on the console:
 * the output of the FreeBSD kernel would be mixed with the dump, byte by
 * byte.  The first bytes of its printf are replaced with a "return 0" so
 * that the dump stops.
 *
 * The loader writes to the UART directly, so its own output is not
 * affected.
 */
#if 0
static void fbsd_silence_console(void)
{
	uint8_t *printf_addr = kdlsym(sym_printf);
	uint8_t stub[3] = { 0x31, 0xc0, 0xc3 };	/* xor eax, eax; ret */
	uint64_t wp;

	if (!printf_addr)
		return;

	fbsd_log("[fbsd] the console of the kernel of the console is "
		 "silenced\n");

	wp = write_protect_disable();
	fbsd_memcpy(printf_addr, stub, sizeof(stub));
	write_protect_restore(wp);
}
#endif

/*
 * fbsd_hook_icc_query_nowait() - the kernel of the console calls this
 * while it shuts down: it is the last moment where the CPUs are still
 * alive.
 */
int fbsd_hook_icc_query_nowait(uint8_t *icc_msg)
{
	fbsd_step(FBSD_STEP_SHUTDOWN, "the console is shutting down: the hook "
		 "of the loader fires");

	/*
	 * The console of the kernel of the console is *not* silenced here:
	 * the kernel of the console panics while it shuts down and dumps
	 * its state, and that dump is the only report of a fault of the
	 * FreeBSD kernel that happens before it sets up its own IDT.
	 */

	/* the bluetooth and the wifi have to be reset: they are disabled */
	if (fbsd_kern.wlanbt)
		fbsd_kern.wlanbt(0x2);

	fbsd_fix_acpi_tables(fbsd_phys_ptr(0xe0000), 0xe0000);

	fbsd_step(FBSD_STEP_ACPI, "the ACPI tables are fixed");

	/*
	 * Parse ps4.vram_gb from env.txt BEFORE smp_rendezvous so every CPU
	 * programs identical MTRRs in fbsd_cpu_quiesce_gate().
	 */
	fbsd_vram_gb = fbsd_parse_vram_gb((const char *)fbsd_env_text,
					  (size_t)fbsd_env_text_size);

	/*
	 * The transition to the boot processor and the stop of the other
	 * CPUs.
	 *
	 * smp_no_rendevous_barrier is a nullsub, but it is treated specially
	 * by smp_rendezvous.  It is the easiest way to do this, since the
	 * hook cannot assume that it runs on the boot processor.  The
	 * rendezvous waits for all the CPUs to finish their callbacks, so
	 * the hook never returns.
	 */
	fbsd_kern.smp_rendezvous((void (*)(void *))fbsd_kern.smp_no_rendevous_barrier,
				 fbsd_cpu_quiesce_gate,
				 (void (*)(void *))fbsd_kern.smp_no_rendevous_barrier,
				 NULL);

	/* it should never reach here */
	fbsd_step(FBSD_STEP_SHUTDOWN, "the hook returned: the boot did not "
		 "happen");
	return 0;
}
