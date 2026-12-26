#!/usr/bin/env python3
"""Call a tiny leaf getter inside a live Roblox client and print its result.

Usage:
    call-getter.py --pid <pid> --rva 0xf162e0 [--this <hex> ...]

With no --this, the DataModel pointer and the surrounding object bases are
tried. The target function must follow the Win32 thread signature
(DWORD WINAPI fn(LPVOID)) which matches `bool getter(void* this)`.
"""
from __future__ import annotations

import argparse
import ctypes
import struct
import sys

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)

PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
PROCESS_VM_OPERATION = 0x0008
PROCESS_VM_WRITE = 0x0020
PROCESS_CREATE_THREAD = 0x0002

FAKE_DATAMODEL_POINTER = 0x9B1EF88
FAKE_TO_DATAMODEL = 0x1F8
INSTANCE_SUBOBJECT = 0x1F0


class Process:
    def __init__(self, pid: int) -> None:
        access = (
            PROCESS_QUERY_INFORMATION
            | PROCESS_VM_READ
            | PROCESS_VM_OPERATION
            | PROCESS_VM_WRITE
            | PROCESS_CREATE_THREAD
        )
        self.handle = kernel32.OpenProcess(access, False, pid)
        if not self.handle:
            raise SystemExit(f"OpenProcess({pid}) failed: {ctypes.get_last_error()}")
        self.pid = pid

    def read(self, address: int, size: int) -> bytes | None:
        buf = ctypes.create_string_buffer(size)
        got = ctypes.c_size_t()
        ok = kernel32.ReadProcessMemory(
            self.handle, ctypes.c_void_p(address), buf, size, ctypes.byref(got)
        )
        if not ok or got.value != size:
            return None
        return buf.raw

    def u64(self, address: int) -> int | None:
        raw = self.read(address, 8)
        return struct.unpack("<Q", raw)[0] if raw else None

    def module_base(self) -> int:
        mods = (ctypes.c_void_p * 1024)()
        needed = ctypes.c_ulong()
        if not psapi.EnumProcessModules(
            self.handle, mods, ctypes.sizeof(mods), ctypes.byref(needed)
        ):
            raise SystemExit(f"EnumProcessModules failed: {ctypes.get_last_error()}")
        return int(mods[0]) if mods[0] else 0

    def datamodel(self) -> int:
        base = self.module_base()
        fake = self.u64(base + FAKE_DATAMODEL_POINTER) if base else None
        return (self.u64(fake + FAKE_TO_DATAMODEL) or 0) if fake else 0

    def call(self, address: int, argument: int) -> int:
        thread = kernel32.CreateRemoteThread(
            self.handle, None, 0, ctypes.c_void_p(address), ctypes.c_void_p(argument), 0, None
        )
        if not thread:
            return -ctypes.get_last_error()
        kernel32.WaitForSingleObject(thread, 5000)
        code = ctypes.c_ulong()
        kernel32.GetExitCodeThread(thread, ctypes.byref(code))
        kernel32.CloseHandle(thread)
        return code.value


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, required=True)
    ap.add_argument("--rva", type=lambda v: int(v, 16), required=True)
    ap.add_argument("--this", type=lambda v: int(v, 16), action="append", default=[])
    args = ap.parse_args()

    proc = Process(args.pid)
    base = proc.module_base()
    dm = proc.datamodel()
    print(f"pid={args.pid} base={base:#x} dm={dm:#x} fn={base + args.rva:#x}")

    targets = args.this or [dm, dm - INSTANCE_SUBOBJECT, dm + INSTANCE_SUBOBJECT]
    for target in targets:
        result = proc.call(base + args.rva, target)
        print(f"  this={target:#x} -> {result} (0x{result & 0xFFFFFFFF:08x})")
    return 0


if __name__ == "__main__":
    sys.exit(main())
