#!/usr/bin/env python3
"""Read DataModel fields from a live Roblox client.

Usage:
    peek-dm.py --pid <pid> [--dm <hex>] [--watch <seconds>]

Without --dm the DataModel pointer is resolved through the client's
FakeDataModel global (0.750 offsets).
"""
from __future__ import annotations

import argparse
import ctypes
import struct
import sys
import time

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)

PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
INVALID_HANDLE_VALUE = ctypes.c_void_p(-1).value

FAKE_DATAMODEL_POINTER = 0x9B1EF88
FAKE_TO_DATAMODEL = 0x1F8
PLACE_ID = 0x1A8
GAME_LOADED_CANDIDATES = (0x5B8, 0x5C0, 0x670, 0x480)


class Process:
    def __init__(self, pid: int) -> None:
        self.handle = kernel32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, pid)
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
        if not fake:
            return 0
        dm = self.u64(fake + FAKE_TO_DATAMODEL)
        return dm or 0


def snapshot(proc: Process, dm: int) -> dict[str, str]:
    out: dict[str, str] = {}
    place = proc.read(dm + PLACE_ID, 8)
    out["place"] = str(struct.unpack("<q", place)[0]) if place else "?"
    for off in GAME_LOADED_CANDIDATES:
        raw = proc.read(dm + off, 1)
        out[f"b{off:x}"] = str(raw[0]) if raw else "?"
    # pointer at ServerIP candidate
    ip = proc.u64(dm + 0x5A8)
    text = "-"
    if ip and 0x10000 < ip < 0x7FFFFFFFFFFF:
        raw = proc.read(ip, 40)
        if raw:
            text = raw.split(b"\0", 1)[0].decode("ascii", "replace")
    out["ip"] = text
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, required=True)
    ap.add_argument("--dm", type=lambda v: int(v, 16), default=0)
    ap.add_argument("--watch", type=float, default=0.0)
    ap.add_argument("--interval", type=float, default=0.25)
    args = ap.parse_args()

    proc = Process(args.pid)
    dm = args.dm or proc.datamodel()
    if not dm:
        raise SystemExit("could not resolve DataModel")
    print(f"pid={args.pid} dm={dm:#x}")

    last = None
    deadline = time.time() + args.watch if args.watch else time.time()
    while True:
        if not args.dm:
            current = proc.datamodel()
            if current and current != dm:
                dm = current
                print(f"{time.strftime('%H:%M:%S')} datamodel -> {dm:#x}", flush=True)
        snap = snapshot(proc, dm)
        if snap != last:
            stamp = time.strftime("%H:%M:%S")
            print(f"{stamp} " + " ".join(f"{k}={v}" for k, v in snap.items()), flush=True)
            last = snap
        if time.time() >= deadline:
            break
        time.sleep(args.interval)
    return 0


if __name__ == "__main__":
    sys.exit(main())
