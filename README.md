# freebsdloader

Standalone PlayStation 4 (FW 12.00) payload and kernel-resident handover module
for booting a custom FreeBSD amd64 kernel (`kernel.image`).

Zero external SDK dependencies — builds with standard Linux `gcc`, `objcopy`,
`readelf`, and `python3`.

## Architecture

- **`payload/`** — Userland GoldHEN payload (`fbsdloader.bin` / `fbsdloader.elf`):
  - Escalates privileges via syscall 11 (`kexec`) to escape the Orbis sandbox.
  - Loads `kernel.image` (and optional `env.txt`) from `/mnt/usb0/`, `/mnt/usb1/`,
    or `/data/freebsd/boot/`.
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
- `fbsdloader.elf` — Linked ELF executable.
- `module/fbsdloader_module.bin` — Embedded kernel-resident boot module.

## Running Host Unit Tests

```sh
make test
# Or against a specific kernel.image:
make test KERNEL_IMAGE=/path/to/kernel.image
```

## Deploying to PS4 (FW 12.00)

1. Place `kernel.image` (and optionally `env.txt`) on a USB drive root
   (`/mnt/usb0/kernel.image`) or internal HDD (`/data/freebsd/boot/kernel.image`).
2. Send `fbsdloader.bin` to GoldHEN's BinLoader server (port 9020):

```sh
make send PS4_IP=192.168.x.x
```
