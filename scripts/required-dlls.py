#!/usr/bin/env python3
"""What Windows must have before a program starts.

    required-dlls.py <exe>                        lists the DLLs
    required-dlls.py <exe> --functions            and each function of them
    required-dlls.py <exe> --windows7             fails on what Windows 7 SP1 lacks
    required-dlls.py <exe> --windows7-any-toolset the same, of a build with any compiler

A DLL or a function a program imports the plain way and Windows lacks stops it
before its first line, and never on the computers it is built on. --windows7
holds the exe, and the DLLs beside it that it needs, to the functions
windows7-imports.txt lists. That leaves out vulkan-1.dll, which comes with a
graphics driver, and d3d12.dll: the viewer loads both on first use.

--windows7-any-toolset lets through what the compiler brings and a release,
built with WDX_TARGET_WINDOWS7, does not have: the C runtime's DLLs, and the
Windows 8 functions in Visual Studio 2026's std::filesystem and std::chrono.
"""

import re
import struct
import sys
from pathlib import Path

LIST = Path(__file__).with_name("windows7-imports.txt")
RUNTIME = re.compile(r"(msvcp|vcruntime|concrt)\d+.*\.dll|api-ms-win-crt-.*\.dll|ucrtbased?\.dll")
TOOLSET = {"kernel32.dll!CreateFile2", "kernel32.dll!CopyFile2", "kernel32.dll!GetSystemTimePreciseAsFileTime"}


def required(path):
    """The functions of each DLL in the import table; #n is one taken by its number."""
    data = Path(path).read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe : pe + 4] != b"PE\0\0":
        sys.exit(f"{path}: not a Windows program")
    sections, optional_size = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    optional = pe + 24
    wide = struct.unpack_from("<H", data, optional)[0] == 0x20B
    directories = optional + (112 if wide else 96)
    table = []
    for i in range(sections):
        size, address, raw_size, raw = struct.unpack_from("<IIII", data, optional + optional_size + 40 * i + 8)
        table.append((address, max(size, raw_size), raw))

    def at(rva):
        for address, size, raw in table:
            if address <= rva < address + size:
                return rva - address + raw
        sys.exit(f"{path}: damaged import table")

    def text(offset):
        return data[offset : data.index(b"\0", offset)].decode("ascii")

    imports = {}
    entry = struct.unpack_from("<I", data, directories + 8)[0]
    if not entry:
        return imports
    entry = at(entry)
    step, by_number = ("<Q", 1 << 63) if wide else ("<I", 1 << 31)
    while name := struct.unpack_from("<I", data, entry + 12)[0]:
        functions = imports.setdefault(text(at(name)).lower(), [])
        # The names, which a linker may leave only in the table of addresses.
        thunk = at(struct.unpack_from("<I", data, entry)[0] or struct.unpack_from("<I", data, entry + 16)[0])
        while value := struct.unpack_from(step, data, thunk)[0]:
            functions.append(f"#{value & 0xFFFF}" if value & by_number else text(at(value) + 2))
            thunk += struct.calcsize(step)
        entry += 20
    return imports


def windows7():
    """The functions windows7-imports.txt lists, as dll!function."""
    known, dll = set(), ""
    for line in LIST.read_text(encoding="utf-8").splitlines():
        if line.startswith("["):
            dll = line.strip("[] ")
        elif not line.startswith("# "):
            known.update(f"{dll}!{function}" for function in line.split())
    return known


def check(exe, any_toolset):
    known = windows7()
    dlls = {name.split("!")[0] for name in known}
    if any_toolset:
        known |= TOOLSET
    bad, seen, waiting = [], set(), [Path(exe)]
    while waiting:
        file = waiting.pop()
        seen.add(file.name.lower())
        for dll, functions in required(file).items():
            if dll in dlls:
                bad += [f"{file.name}: {dll}!{f}" for f in functions if f"{dll}!{f}" not in known]
            elif any_toolset and RUNTIME.fullmatch(dll) or dll in seen:
                continue
            elif (file.parent / dll).is_file():
                waiting.append(file.parent / dll)
            else:
                bad.append(f"{file.name}: {dll}")
    if bad:
        sys.exit(
            "Not known to be in Windows 7 SP1, where the program would then not start:\n  "
            + "\n  ".join(bad)
            + f"\nA function whose page at learn.microsoft.com gives Windows 7 or older as the minimum goes in {LIST.name}."
            + "\nFind a newer one with GetProcAddress, or leave its DLL to /DELAYLOAD."
        )
    print(f"{', '.join(sorted(seen))}: nothing Windows 7 SP1 lacks")


def main():
    args = sys.argv[1:]
    option = args[1] if len(args) == 2 else ""
    if not 1 <= len(args) <= 2 or option not in ("", "--functions", "--windows7", "--windows7-any-toolset"):
        sys.exit(__doc__)
    if option.startswith("--windows7"):
        check(args[0], option != "--windows7")
        return
    for dll, functions in required(args[0]).items():
        print(dll, *(sorted(functions) if option else []))


main()
