"""D2R.exe under Unicorn: runs the game's own functions on our inputs.

The image is the decrypted 3.3.93847 executable. Functions run in a flat map:
the image, a stack and a heap. Three helpers are answered in Python (memcpy,
the stack probe, the stack-cookie check); a call anywhere else outside the
function under test is recorded as a stray, and a run with strays, faults or
an MXCSR other than the default is not clean. Only `.text` is executable, so a
jump anywhere else faults.
"""
from __future__ import annotations

import hashlib
import struct

import pefile
from unicorn import (Uc, UcError, UC_ARCH_X86, UC_MODE_64, UC_HOOK_CODE, UC_HOOK_MEM_INVALID,
                     UC_PROT_READ, UC_PROT_WRITE, UC_PROT_EXEC)
from unicorn.x86_const import (UC_X86_REG_RAX, UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8,
                               UC_X86_REG_R9, UC_X86_REG_RSP, UC_X86_REG_RIP, UC_X86_REG_MXCSR,
                               UC_X86_REG_XMM0, UC_X86_REG_XMM1, UC_X86_REG_XMM2, UC_X86_REG_XMM3)

IMAGE = r"D:\ReverseEngineer\Diablo\d2r\D2R.decrypted.exe"
IMAGE_SHA256 = "a2f4439bcf74e546be2376fde11a8656c3e8a422d428a21fd014736ae4f372fd"
BASE = 0x140000000

# Functions (research report section 4).
BITKNIT_DECODE = 0x140E26A40  # int (u8* dst, i64 dstLen, u8* src, i64 srcLen, i64* consumed); 0 = ok

# Helpers answered in Python.
ALLOCA_PROBE = 0x14155FD20
MEMCPY = 0x1415624E0
COOKIE_CHECK = 0x14155EEB0

MXCSR_DEFAULT = 0x1F80
STACK, STACK_SIZE = 0x20000000, 0x100000
HEAP, HEAP_SIZE = 0x30000000, 0x10000000
RET_SENTINEL = 0x10000000


class Result:
    def __init__(self):
        self.rax = 0
        self.xmm0 = b""
        self.strays: list[int] = []
        self.faults: list[str] = []
        self.mxcsr_before = 0
        self.mxcsr_after = 0

    @property
    def clean(self) -> bool:
        return (not self.strays and not self.faults and self.mxcsr_before == MXCSR_DEFAULT
                and self.mxcsr_after == MXCSR_DEFAULT)


class Oracle:
    def __init__(self):
        raw = open(IMAGE, "rb").read()
        self.sha256 = hashlib.sha256(raw).hexdigest()
        pe = pefile.PE(data=raw, fast_load=True)
        self.text = next((BASE + s.VirtualAddress, BASE + s.VirtualAddress + s.Misc_VirtualSize)
                         for s in pe.sections if s.Name.rstrip(b"\0") == b".text")
        mu = Uc(UC_ARCH_X86, UC_MODE_64)
        rw = UC_PROT_READ | UC_PROT_WRITE
        mu.mem_map(BASE, (pe.OPTIONAL_HEADER.SizeOfImage + 0xFFF) & ~0xFFF, rw)
        mu.mem_write(BASE, pe.header)
        for s in pe.sections:
            mu.mem_write(BASE + s.VirtualAddress, s.get_data()[:max(s.Misc_VirtualSize, 0)])
        lo, hi = self.text[0] & ~0xFFF, (self.text[1] + 0xFFF) & ~0xFFF
        mu.mem_protect(lo, hi - lo, UC_PROT_READ | UC_PROT_EXEC)
        mu.mem_map(STACK, STACK_SIZE, rw)
        mu.mem_map(HEAP, HEAP_SIZE, rw)
        mu.mem_map(RET_SENTINEL, 0x1000, UC_PROT_READ | UC_PROT_EXEC)
        mu.mem_write(RET_SENTINEL, b"\xf4")
        self.mu = mu
        self._result: Result | None = None
        self._helpers = {ALLOCA_PROBE: None, COOKIE_CHECK: None, MEMCPY: self._memcpy}
        for addr in self._helpers:
            mu.hook_add(UC_HOOK_CODE, self._helper, begin=addr, end=addr)
        mu.hook_add(UC_HOOK_MEM_INVALID, self._fault)
        self.heap_top = HEAP

    # -- memory --------------------------------------------------------------------
    def alloc(self, size: int, align: int = 64) -> int:
        addr = (self.heap_top + align - 1) & ~(align - 1)
        if addr + size > HEAP + HEAP_SIZE:
            raise MemoryError("oracle heap exhausted")
        self.heap_top = addr + size
        return addr

    def reset_heap(self):
        self.heap_top = HEAP

    def write(self, addr: int, data: bytes):
        self.mu.mem_write(addr, bytes(data))

    def read(self, addr: int, size: int) -> bytes:
        return bytes(self.mu.mem_read(addr, size))

    # -- hooks ---------------------------------------------------------------------
    def _memcpy(self, mu):
        dst, src, n = (mu.reg_read(r) for r in (UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8))
        if n:
            mu.mem_write(dst, bytes(mu.mem_read(src, n)))
        mu.reg_write(UC_X86_REG_RAX, dst)

    def _helper(self, mu, address, size, user):
        body = self._helpers.get(address)
        if body:
            body(mu)
        rsp = mu.reg_read(UC_X86_REG_RSP)
        mu.reg_write(UC_X86_REG_RSP, rsp + 8)
        mu.reg_write(UC_X86_REG_RIP, struct.unpack("<Q", mu.mem_read(rsp, 8))[0])

    def _fault(self, mu, access, address, size, value, user):
        if self._result is not None:
            self._result.faults.append(f"access {access} at {address:#x}")
        return False

    # -- calls ---------------------------------------------------------------------
    def call(self, fn: int, args: list[int], stack_args: list[int] | None = None,
             floats: list[bytes] | None = None, limit: int = 0) -> Result:
        """Win64 call: four integer registers, the rest on the stack."""
        mu = self.mu
        res = Result()
        self._result = res
        rsp = STACK + STACK_SIZE - 0x10000
        mu.mem_write(rsp, struct.pack("<Q", RET_SENTINEL))
        for i, v in enumerate(stack_args or []):
            mu.mem_write(rsp + 0x28 + 8 * i, struct.pack("<Q", v & 0xFFFFFFFFFFFFFFFF))
        mu.reg_write(UC_X86_REG_RSP, rsp)
        for reg, v in zip((UC_X86_REG_RCX, UC_X86_REG_RDX, UC_X86_REG_R8, UC_X86_REG_R9), args):
            mu.reg_write(reg, v & 0xFFFFFFFFFFFFFFFF)
        for reg, v in zip((UC_X86_REG_XMM0, UC_X86_REG_XMM1, UC_X86_REG_XMM2, UC_X86_REG_XMM3),
                          floats or []):
            mu.reg_write(reg, int.from_bytes(v.ljust(16, b"\0"), "little"))
        mu.reg_write(UC_X86_REG_MXCSR, MXCSR_DEFAULT)
        res.mxcsr_before = mu.reg_read(UC_X86_REG_MXCSR)
        try:
            mu.emu_start(fn, RET_SENTINEL, count=limit)
        except UcError as e:
            res.faults.append(str(e))
            res.strays.append(mu.reg_read(UC_X86_REG_RIP))
        res.rax = mu.reg_read(UC_X86_REG_RAX)
        res.xmm0 = mu.reg_read(UC_X86_REG_XMM0).to_bytes(16, "little")
        res.mxcsr_after = mu.reg_read(UC_X86_REG_MXCSR)
        self._result = None
        return res

    # -- BitKnit ---------------------------------------------------------------------
    def bitknit(self, comp: bytes, out_size: int) -> tuple[bytes | None, Result]:
        """One stream through D2R's one-shot decoder (sub_140E26A40)."""
        self.reset_heap()
        src = self.alloc(len(comp) + 64)
        dst = self.alloc(out_size + 64)
        consumed = self.alloc(8)
        self.write(src, comp + b"\0" * 64)
        self.write(dst, b"\0" * (out_size + 64))
        self.write(consumed, b"\0" * 8)
        res = self.call(BITKNIT_DECODE, [dst, out_size, src, len(comp)], stack_args=[consumed])
        ok = res.clean and (res.rax & 0xFFFFFFFF) == 0
        return (self.read(dst, out_size) if ok else None), res


_shared: Oracle | None = None


def shared() -> Oracle:
    global _shared
    if _shared is None:
        _shared = Oracle()
    return _shared
