#!/usr/bin/env python3
"""bin2c.py - convert a binary blob into a C header with array + size."""

import argparse
import sys


def main():
    p = argparse.ArgumentParser()
    p.add_argument("-o", "--output", required=True)
    p.add_argument("-n", "--name", default="module")
    p.add_argument("input")
    args = p.parse_args()

    data = open(args.input, "rb").read()
    with open(args.output, "w") as out:
        out.write("/* Auto-generated from %s (%d bytes). Do not edit. */\n"
                  % (args.input, len(data)))
        out.write("#ifndef %s_BLOB_H\n#define %s_BLOB_H\n\n"
                  % (args.name.upper(), args.name.upper()))
        out.write("static const unsigned char %s[%d] = {\n"
                  % (args.name, len(data)))
        for i in range(0, len(data), 16):
            chunk = data[i:i + 16]
            out.write("\t" + ", ".join("0x%02x" % b for b in chunk) + ",\n")
        out.write("};\n")
        out.write("static const unsigned long long %s_size = %dULL;\n\n"
                  % (args.name, len(data)))
        out.write("#endif\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
