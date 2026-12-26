#!/usr/bin/env python3
"""External (no-injection) probe of a live Roblox client.

Reads the same structures the external engine will use:
  FakeDataModel -> DataModel -> ScriptContext -> TaskScheduler jobs.
Only OpenProcess(PROCESS_VM_READ) and ReadProcessMemory are used.

Usage:
    ext_probe.py [--pid N] [--build 52ce|c1f9]
"""
from __future__ import annotations

import argparse
import ctypes
import ctypes.wintypes as wt
import struct
import sys

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)

PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010

BUILDS = {
    "c1f9": {
        "fake_dm": 0x940D350,
        "scheduler": (0x939D9E8, 0x939D9E8),
    },
    "52ce": {
        "fake_dm": 0x940D350,
        "scheduler": (0x939D9D8, 0x939D9E8),
    },
}

FAKE_TO_DM = 0x1F8
JOB_START = 0xC8
JOB_END = 0xD0
JOB_STRIDE = 0x10
JOB_TYPE_NAME = 0xF8
JOB_SCRIPT_CONTEXT = 0x1C0
SC_DATAMODEL = 0x60
DM_INSTANCE_SUBOBJECT = 0x1F0


class Process:
    def __init__(self, pid: int) -> None:
        self.pid = pid
        kernel32.OpenProcess.restype = wt.HANDLE
        self.handle = kernel32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, pid)
        if not self.handle:
            raise SystemExit(f"OpenProcess({pid}) failed: {ctypes.get_last_error()}")
        kernel32.ReadProcessMemory.argtypes = [
            wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t,
            ctypes.POINTER(ctypes.c_size_t),
        ]
        kernel32.CloseHandle.argtypes = [wt.HANDLE]

    def close(self) -> None:
        kernel32.CloseHandle(self.handle)

    def read(self, address: int, size: int) -> bytes | None:
        if address < 0x10000 or address > 0x7FFFFFFFFFFF:
            return None
        buf = ctypes.create_string_buffer(size)
        got = ctypes.c_size_t()
        ok = kernel32.ReadProcessMemory(
            self.handle, ctypes.c_void_p(address), buf, size, ctypes.byref(got)
        )
        if not ok or got.value != size:
            return None
        return buf.raw

    def u64(self, address: int) -> int:
        raw = self.read(address, 8)
        return struct.unpack("<Q", raw)[0] if raw else 0

    def u32(self, address: int) -> int:
        raw = self.read(address, 4)
        return struct.unpack("<I", raw)[0] if raw else 0

    def u8(self, address: int) -> int:
        raw = self.read(address, 1)
        return raw[0] if raw else 0

    def cstring(self, address: int, limit: int = 260) -> str:
        raw = self.read(address, limit)
        if not raw:
            return ""
        return raw.split(b"\0", 1)[0].decode("utf-8", "replace")

    def stdout(self, address: int) -> str:
        """Read a libc++ std::string (inline for capacity < 16, heap otherwise)."""
        head = self.read(address, 0x20)
        if not head:
            return ""
        ptr, size, cap = struct.unpack_from("<QQQ", head, 0)
        if size > 512 or cap < size:
            return ""
        if cap < 16:
            return head[:size].decode("utf-8", "replace")
        raw = self.read(ptr, size)
        return raw.decode("utf-8", "replace") if raw else ""

    def module_base(self) -> int:
        mods = (ctypes.c_void_p * 4)()
        needed = wt.DWORD()
        if not psapi.EnumProcessModules(self.handle, mods, ctypes.sizeof(mods), ctypes.byref(needed)):
            return 0
        return int(mods[0]) if mods[0] else 0


def find_roblox_pids() -> list[int]:
    pids: list[int] = []
    snap = kernel32.CreateToolhelp32Snapshot(0x2, 0)
    if snap == wt.HANDLE(-1).value:
        return pids
    entry = (ctypes.c_byte * 556)()
    struct.pack_into("<I", entry, 0, 556)
    if kernel32.Process32First(snap, entry):
        while True:
            name = bytes(entry[36:36 + 260]).split(b"\0", 1)[0].decode("latin1", "replace")
            pid = struct.unpack_from("<I", entry, 8)[0]
            if name.lower() == "robloxplayerbeta.exe":
                pids.append(pid)
            if not kernel32.Process32Next(snap, entry):
                break
    kernel32.CloseHandle(snap)
    return pids


def read_jobs(proc: Process, base: int, sched_rva: int) -> list[tuple[int, str]]:
    sched = proc.u64(base + sched_rva)
    if not sched:
        return []
    start = proc.u64(sched + JOB_START)
    end = proc.u64(sched + JOB_END)
    if not start or not end or start >= end or (end - start) % JOB_STRIDE or (end - start) // JOB_STRIDE > 65536:
        return []
    jobs: list[tuple[int, str]] = []
    for cur in range(start, end, JOB_STRIDE):
        job = proc.u64(cur)
        if not job:
            continue
        name = proc.stdout(job + JOB_TYPE_NAME)
        jobs.append((job, name))
    return jobs


def probe(pid: int, build: str) -> int:
    cfg = BUILDS[build]
    proc = Process(pid)
    try:
        base = proc.module_base()
        print(f"pid={pid} base={base:#x}")
        fake = proc.u64(base + cfg["fake_dm"])
        dm = proc.u64(fake + FAKE_TO_DM) if fake else 0
        print(f"fakedm={fake:#x} dm={dm:#x}")
        if not dm:
            return 1

        for off in (0x1A8, 0xC8):
            print(f"  dm+{off:#x} q={proc.u64(dm + off):#x}")
        for off in (0x480, 0x5E8, 0x670):
            print(f"  dm+{off:#x} b={proc.u8(dm + off)}")

        for rva in cfg["scheduler"]:
            jobs = read_jobs(proc, base, rva)
            print(f"scheduler rva={rva:#x}: jobs={len(jobs)}")
            for job, name in jobs[:40]:
                print(f"  job {job:#x} {name!r}")

        # DataModel class name through the instance descriptor.
        desc = proc.u64(dm + 0x18)
        cls = proc.cstring(proc.u64(desc + 8)) if desc else ""
        print(f"  dm class={cls!r}")

        # ScriptContext from the WaitingHybridScriptsJob entries.
        for rva in cfg["scheduler"]:
            jobs = read_jobs(proc, base, rva)
            for job, name in jobs:
                if not name.startswith("WaitingHybridScriptsJob"):
                    continue
                sc = proc.u64(job + JOB_SCRIPT_CONTEXT)
                owner = proc.u64(sc + SC_DATAMODEL) if sc else 0
                match = owner in (dm, dm - DM_INSTANCE_SUBOBJECT) or owner + DM_INSTANCE_SUBOBJECT == dm
                print(f"WHSJ={job:#x} name={name!r} ScriptContext={sc:#x} sc_dm={owner:#x} dm_match={match}")
                if sc:
                    sdesc = proc.u64(sc + 0x18)
                    scls = proc.cstring(proc.u64(sdesc + 8)) if sdesc else ""
                    print(f"  sc class={scls!r} sc+0xB58={proc.u8(sc + 0xB58)}")
                if match:
                    break
            if jobs:
                break

        # DataModel children: try vector layout at dm+0x70
        for off in (0x70,):
            begin = proc.u64(dm + off)
            end = proc.u64(dm + off + 8)
            print(f"  dm+{off:#x} vec begin={begin:#x} end={end:#x}")
        return 0
    finally:
        proc.close()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, default=0)
    ap.add_argument("--build", choices=sorted(BUILDS), default="52ce")
    args = ap.parse_args()
    pids = [args.pid] if args.pid else find_roblox_pids()
    if not pids:
        raise SystemExit("no RobloxPlayerBeta.exe process found")
    rc = 0
    for pid in pids:
        rc |= probe(pid, args.build)
    return rc


if __name__ == "__main__":
    sys.exit(main())
