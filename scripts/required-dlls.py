#!/usr/bin/env python3
"""The DLLs Windows must find before a program starts.

    required-dlls.py <exe>                 lists them
    required-dlls.py <exe> --not a.dll ... fails when one of these is among them

vulkan-1.dll comes with a graphics driver and an old Windows has no d3d12.dll:
the viewer loads both on first use, and starts without them. Linking either
the plain way again would undo that on every computer that lacks it, and on
none that has it, which is every computer the viewer is built on.
"""

import struct
import sys


def required(path):
    with open(path, "rb") as f:
        data = f.read()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe : pe + 4] != b"PE\0\0":
        sys.exit(f"{path}: not a Windows program")
    sections, optional_size = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    optional = pe + 24
    directories = optional + (112 if struct.unpack_from("<H", data, optional)[0] == 0x20B else 96)
    table = []
    for i in range(sections):
        size, address, raw_size, raw = struct.unpack_from("<IIII", data, optional + optional_size + 40 * i + 8)
        table.append((address, max(size, raw_size), raw))

    def at(rva):
        for address, size, raw in table:
            if address <= rva < address + size:
                return rva - address + raw
        sys.exit(f"{path}: damaged import table")

    names = []
    entry = struct.unpack_from("<I", data, directories + 8)[0]
    if not entry:
        return names
    entry = at(entry)
    while name := struct.unpack_from("<I", data, entry + 12)[0]:
        start = at(name)
        names.append(data[start : data.index(b"\0", start)].decode("ascii").lower())
        entry += 20
    return names


def main():
    args = sys.argv[1:]
    if not args:
        sys.exit(__doc__)
    names = required(args[0])
    if len(args) == 1:
        print("\n".join(names))
        return
    if args[1] != "--not":
        sys.exit(__doc__)
    bad = [name for name in args[2:] if name.lower() in names]
    if bad:
        sys.exit(f"{args[0]} does not start without {', '.join(bad)}")
    print(f"{len(names)} DLLs, none of {', '.join(args[2:])}")


main()
