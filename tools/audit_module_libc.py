#!/usr/bin/env python3
"""Flags the calls of the psfbsdk libc inside a built kernel module.

The libc of the psfbsdk is not available in a kernel module: the pointers of
libSceLibcInternal.sprx stay NULL there, so a call of one of them is a jump
to a NULL pointer and the kernel dies with a page fault (Fatal trap 12).

Every function of the module that uses one of them has to declare the kernel
side pointer first, so that the local variable shadows the libc one:

    kdlfast_memcpy();   /* int (*memcpy)(void*, const void*, size_t) = kdlsym(sym_memcpy); */

The tool disassembles the module, finds every call through a libc pointer of
the image and reports the function that contains it. A function that calls the
libc directly is a bug in a kernel module: the pointer of the libc is NULL
there, whatever the function does around it.

    python3 tools/audit_module_libc.py modules/holygrail/holygrail.elf
"""

import re
import subprocess
import sys

LIBC = {
    "sprintf", "strlen", "printf", "memcpy", "memset", "strcmp", "strncmp",
    "strtok", "vsnprintf", "scanf", "sscanf", "malloc", "free", "calloc",
    "realloc", "memmove", "strcpy", "strncpy", "snprintf", "fprintf",
}

# "    3dcc:\tlea    0x848d(%rip),%rsi        # c260 <printf>"
LEA_RE = re.compile(r"^\s*([0-9a-f]+):\s+.*?\b(lea|mov)\b\s+[^,]*,\s*%(\w+)\s+"
                    r"(?:#\s*([0-9a-f]+)\s+<([^>]+)>)?")
# "    3de7:\tcall   *(%rsi)" and "    3de7:\tcall   *%rax"
CALL_RE = re.compile(r"^\s*([0-9a-f]+):\s+.*?\bcall\b\s+\*\s*(?:\(\s*%(\w+)\s*\)|%(\w+))")
# "0000000000002320 t keymgr_set_key_for_pfs__enc_hook"
SYM_RE = re.compile(r"^([0-9a-f]+)\s+([0-9a-f]+)\s+([tTdDbBrR])\s+(\S+)$")


def disassemble(path):
    out = subprocess.run(
        ["objdump", "-d", "--no-show-raw-insn", path],
        capture_output=True, text=True, check=True).stdout
    return out.splitlines()


def symbols(path):
    out = subprocess.run(["nm", "-S", path], capture_output=True, text=True).stdout
    syms = []
    for line in out.splitlines():
        m = SYM_RE.match(line.strip())
        if m:
            syms.append((int(m.group(1), 16), int(m.group(2), 16), m.group(4)))
    return syms


def owner(syms, addr):
    best = None
    for start, size, name in syms:
        if start <= addr < start + size:
            if best is None or size < best[1]:
                best = (name, size)
    return best[0] if best else None


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2

    path = sys.argv[1]
    syms = symbols(path)
    libc_slots = {addr: name for addr, size, name in syms if name in LIBC}

    findings = {}
    # the registers that hold a pointer of the libc
    loaded = {}

    for line in disassemble(path):
        m = LEA_RE.match(line)
        if m:
            reg = m.group(3)
            target = m.group(4)
            name = m.group(5)
            if target is not None and int(target, 16) in libc_slots:
                loaded[reg] = libc_slots[int(target, 16)]
            elif name in LIBC:
                loaded[reg] = name
            else:
                loaded.pop(reg, None)
            continue

        m = CALL_RE.match(line)
        if m:
            addr = int(m.group(1), 16)
            reg = m.group(2) or m.group(3)
            name = loaded.get(reg)
            if name:
                func = owner(syms, addr) or "?"
                findings.setdefault(func, set()).add(name)
            loaded = {}

    if not findings:
        print("no calls of the psfbsdk libc in %s" % path)
        return 0

    print("%d function(s) of %s call the psfbsdk libc:" % (len(findings), path))
    for func in sorted(findings):
        print("  %s: %s" % (func, ", ".join(sorted(findings[func]))))
    print()
    print("in a kernel module these pointers are NULL: use kdlfast_memcpy(),")
    print("kdlfast_memset(), kdlfast_printf() in every function that uses them,")
    print("or a local implementation that does not need the libc at all.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
