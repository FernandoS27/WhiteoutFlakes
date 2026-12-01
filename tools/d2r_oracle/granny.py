"""The Granny container as D2R ships it: header, section table, tables."""
from __future__ import annotations

import struct
import zlib

MAGIC = bytes.fromhex("e59b495e6f631f141e13eba990beedc4")
TYPE_TAG = 0x80000039


class Section:
    __slots__ = ("fmt", "offset", "size", "raw", "align", "stop0", "stop1",
                 "fix_offset", "fix_count", "mar_offset", "mar_count")

    def __init__(self, fields):
        for name, value in zip(self.__slots__, fields):
            setattr(self, name, value)


class File:
    def __init__(self, data: bytes, sections: list[Section], tag: int, crc_ok: bool):
        self.data = data
        self.sections = sections
        self.tag = tag
        self.crc_ok = crc_ok


def read_file(b: bytes) -> File:
    if b[:16] != MAGIC:
        raise ValueError("not a 64-bit Granny file")
    ver, total, crc, sec_off, nsec = struct.unpack_from("<5I", b, 32)
    tag = struct.unpack_from("<I", b, 32 + 0x24)[0]
    secs = [Section(struct.unpack_from("<11I", b, 32 + sec_off + 44 * i)) for i in range(nsec)]
    crc_ok = (zlib.crc32(b[32 + sec_off:]) & 0xFFFFFFFF) == crc
    return File(b, secs, tag, crc_ok)


def _table(orc, f: File, sec: Section, offset: int, count: int, stride: int):
    if not count:
        return b""
    if sec.fmt == 4:
        csize = struct.unpack_from("<I", f.data, offset)[0]
        out, _ = orc.bitknit(f.data[offset + 4:offset + 4 + csize], stride * count)
        return out
    return f.data[offset:offset + stride * count]


def decode_file(orc, f: File):
    """[(section bytes, fixup table, marshalling table)] or None on any failure."""
    result = []
    for sec in f.sections:
        if not sec.raw:
            data = b""
        elif sec.fmt == 4:
            data, _ = orc.bitknit(f.data[sec.offset:sec.offset + sec.size], sec.raw)
        elif sec.fmt == 0:
            data = f.data[sec.offset:sec.offset + sec.raw]
        else:
            return None
        fix = _table(orc, f, sec, sec.fix_offset, sec.fix_count, 12)
        mar = _table(orc, f, sec, sec.mar_offset, sec.mar_count, 16)
        if data is None or fix is None or mar is None:
            return None
        result.append((data, fix, mar))
    return result
