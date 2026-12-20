#!/usr/bin/env python3
"""audit_module_pointers.py - check an image for absolute addresses.

The psfbsdk loads a kernel module by copying the image into the kernel memory
with kmem_alloc() and copyin() and then executing it there. The loader does not
process the relocations of the image, so every address in the image has to be
relative to the instruction that uses it.

The same is true of the payload (examples/holygrail/holygrail.bin): the loader
of the userland copies it into the memory of the process and does not apply the
relocations of the ELF.

An array of pointers in the data of the image breaks that rule: the pointers
still hold the addresses of the link time, and using one of them is a page
fault (in kernel mode) or a jump to nowhere (in userland).

The audit checks:

  * the image must not have any relocation section: the linker resolved
    everything, so there is nothing for the loader to apply (the images are
    linked at the address 0, so a relocation would be the only way for the
    linker to leave an absolute address behind),
  * the image must not have a GOT: every call of the image is a direct one,
  * the data sections must not hold a pointer into the image,
  * the code must not have an absolute immediate (a movabs of an address).

    python3 tools/audit_module_pointers.py modules/holygrail/holygrail.elf
"""

import subprocess
import sys


def sections(path):
    out = subprocess.run(["readelf", "-S", "-W", path], capture_output=True, text=True).stdout
    result = {}
    for line in out.splitlines():
        parts = line.split()
        if not parts or not parts[0].startswith("["):
            continue
        names = [i for i, p in enumerate(parts) if p.startswith(".")]
        if not names:
            continue
        i = names[0]
        name = parts[i]
        try:
            addr = int(parts[i + 2], 16)
            off = int(parts[i + 3], 16)
            size = int(parts[i + 4], 16)
        except (IndexError, ValueError):
            continue
        result[name] = (addr, off, size)
    return result


def relocation_sections(path):
    out = subprocess.run(["readelf", "-S", "-W", path], capture_output=True, text=True).stdout
    result = []
    for line in out.splitlines():
        parts = line.split()
        if not parts or not parts[0].startswith("["):
            continue
        names = [i for i, p in enumerate(parts) if p.startswith(".rela")]
        if names:
            result.append(parts[names[0]])
    return result


def main():
    if len(sys.argv) != 2:
        print("usage: audit_module_pointers.py <module.elf>")
        return 2

    path = sys.argv[2 - 1]
    secs = sections(path)
    if ".text" not in secs:
        print("no .text section in %s" % path)
        return 2

    bad = 0

    # the loader does not apply the relocations, so there must not be any
    rela = relocation_sections(path)
    if rela:
        bad += 1
        print("%s has the relocation section(s) %s: the loader would not apply them"
              % (path, ", ".join(rela)))
    else:
        print("ok  : %s has no relocation" % path)

    # a GOT means that a call goes through a pointer that the loader would have
    # to fill
    for name in (".got", ".got.plt"):
        if name in secs and secs[name][2]:
            bad += 1
            print("%s has the section %s (%d bytes): the calls of the image go "
                  "through it" % (path, name, secs[name][2]))
        else:
            print("ok  : %s has no %s" % (path, name))

    lo = secs[".text"][0]
    hi = lo + secs[".text"][2]
    for name in (".rodata", ".data", ".data.rel.ro"):
        if name in secs:
            hi = max(hi, secs[name][0] + secs[name][2])

    data = open(path, "rb").read()
    for name, (addr, off, size) in sorted(secs.items()):
        if not name.startswith(".data") and not name.startswith(".got"):
            continue
        blob = data[off:off + size]
        for i in range(0, max(0, len(blob) - 7), 8):
            value = int.from_bytes(blob[i:i + 8], "little")
            if value and lo <= value < hi:
                print("%s+0x%x: the pointer 0x%x points into the image (0x%x..0x%x)"
                      % (name, i, value, lo, hi))
                bad += 1

    # the code must not have an absolute address (a movabs of one)
    addr, off, size = secs[".text"]
    blob = data[off:off + size]
    for i in range(max(0, len(blob) - 10)):
        if blob[i] in (0x48, 0x49) and 0xB8 <= blob[i + 1] <= 0xBF:
            value = int.from_bytes(blob[i + 2:i + 10], "little")
            if value and lo <= value < hi:
                print(".text+0x%x: the absolute address 0x%x points into the image"
                      % (i, value))
                bad += 1

    if bad:
        print("%d problem(s) in %s" % (bad, path))
        return 1

    print("no absolute pointers in the data of %s" % path)
    return 0


if __name__ == "__main__":
    sys.exit(main())
