# freebsdloader

Standalone PlayStation 4 (FW 12.00) payload and kernel-resident handover module
for booting a custom FreeBSD amd64 kernel (`kernel.image`).

Zero external SDK dependencies — builds with standard Linux `gcc`, `objcopy`,
`readelf`, and `python3`.

## Architecture

- **`payload/`** — Userland GoldHEN payload (`fbsdloader.bin` / `fbsdloader.elf`):
  - Escalates privileges via syscall 11 (`kexec`) to escape the Orbis sandbox.
  - Extracts the eight Aeolia Liverpool GPU microcode images from the live
    FW 12.00 Orbis kernel and writes wrapped `liverpool_*.bin` files to
    `/data/freebsd/firmware/liverpool/` before looking for `kernel.image`.
    Existing files are replaced through temporary files and `rename`.
  - Loads `kernel.image` (and optional `env.txt`) from `/data/freebsd/boot/`
    (with fallback to `/mnt/usb0/freebsd/boot/` and `/mnt/usb1/freebsd/boot/`).
  - When `system.img` exists, passes `hw.ps4fb.disabled=1` to FreeBSD so
    Radeon KMS starts without an early framebuffer handoff. Installer boots
    still use `ps4fb`; an explicit `env.txt` value takes priority.
  - Enables RWX `kmem_alloc` on FW 12.00, copies the embedded kernel module into
    executable kernel memory, and initializes it.
  - Passes `kernel.image` and `env.txt` to the module via syscall `153`.
  - Triggers a clean Orbis shutdown (`SceSysCoreReboot` + `SIGUSR1` to PID 1).
- **`module/`** — Kernel-resident FreeBSD boot module (`fbsdloader_module.bin`):
  - Recovers the Orbis direct map base (`DMPML4I`/`DMPDPI`) and the PS4 internal
    HDD `eap_hdd_key` (passed to FreeBSD via `ps4.eap_hdd_key` in kenv).
  - Hooks `icc_query_nowait()` to intercept Orbis shutdown.
  - Builds FreeBSD `amd64` boot metadata (`MODINFO_*`, SMAP, `kenv`), patches
    ACPI tables, constructs 4-level identity + kernel page tables, quiesces APs,
    IOMMU, Aeolia MSI, HPET, and GPU rings, and jumps directly to FreeBSD's
    `btext` entry point.
- **`tests/`** — Host unit tests for ELF parsing, FreeBSD `modulep` metadata
  encoding, and page table generation.
- **`tools/`** — Build-time binary embedding (`bin2c.py`) and safety audits
  (`audit_module_libc.py`, `audit_module_pointers.py`).

## Building

```sh
make
```

Outputs:
- `fbsdloader.bin` — Flat PIC payload ready to send to GoldHEN (TCP port 9020).
- `fbsdloader-recovery.bin` — separate payload that sets `ps4.recovery=1` and
  boots `install.img` even when `system.img` exists (`make recovery`).
- `fbsdloader.elf` — Linked ELF executable.
- `module/fbsdloader_module.bin` — Embedded kernel-resident boot module.

## Running Host Unit Tests

```sh
make test
# Or against a specific kernel.image:
make test KERNEL_IMAGE=/path/to/kernel.image
```

## Configuring CPU RAM / GPU VRAM Split (`env.txt`)

The PS4's 8 GiB unified GDDR5 memory is split between FreeBSD system RAM and
reserved GPU VRAM starting at physical address `0x100000000` (4 GiB).
You can set `ps4.vram_gb` (`1` through `6`) in `env.txt`:

| `ps4.vram_gb` | Usable FreeBSD RAM | Reserved GPU VRAM |
| ------------- | ------------------ | ----------------- |
| `6` (default) | ~2.0 GiB (low 2 GiB) | ~6.0 GiB (6128 MiB) |
| `5`           | ~3.0 GiB           | 5.0 GiB (5120 MiB) |
| `4`           | ~4.0 GiB           | 4.0 GiB (4096 MiB) |
| `3`           | ~5.0 GiB           | 3.0 GiB (3072 MiB) |
| `2`           | ~6.0 GiB           | 2.0 GiB (2048 MiB) |
| `1`           | ~7.0 GiB           | 1.0 GiB (1024 MiB) |

Example `env.txt`:

```ini
# Reserve 2 GiB for GPU VRAM and expose ~6 GiB RAM to FreeBSD
ps4.vram_gb=2
```

The loader configures matching MTRRs on all 8 cores, updates the GPU MC VRAM
aperture before handover, and exports `ps4.vram_gb`, `ps4.vram_base`, and
`ps4.vram_size` into FreeBSD's `kenv`.

## Deploying to PS4 (FW 12.00)

1. Place `kernel.image` (and optionally `env.txt`) in `/data/freebsd/boot/`.
   Place `install.img` or `system.img` in `/data/freebsd/`. USB fallback paths
   use the same `freebsd/boot/` and `freebsd/` layout under `/mnt/usb0/` or
   `/mnt/usb1/`.
2. Send `fbsdloader.bin` to GoldHEN's BinLoader server (port 9020):

```sh
make send PS4_IP=192.168.x.x
```
