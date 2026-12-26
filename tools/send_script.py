#!/usr/bin/env python3
r"""
Send a Lua script to the Astolfo module's loopback HTTP bridge.

Protocol (Communication.cpp):
  - token files live under %LOCALAPPDATA%\Astolfo\instances\<pid>.token as
    "<port> <32-hex token>"; the legacy port.token mirrors the port-6969 token
  - POST http://127.0.0.1:<port>/execute_script
  - headers: User-Agent: AstolfoUI/1.0, GUID: <token>
  - JSON body: {"script": "<lua source>", "client_id": "<pid>"}

Usage:
  python send_script.py "print('hi')"
  python send_script.py -f path/to/script.lua
  echo "print('hi')" | python send_script.py -
  python send_script.py --pid 1234 "print('hi')"
"""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import sys
import urllib.error
import urllib.request

OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def instances_dir() -> Path:
    return Path(os.environ.get("LOCALAPPDATA", "")) / "Astolfo" / "instances"


def parse_token_file(path: Path) -> tuple[int, str] | None:
    try:
        raw = path.read_text(encoding="ascii").strip()
    except OSError:
        return None
    parts = raw.split()
    if not parts:
        return None
    if len(parts) == 1:
        port, token = 6969, parts[0]
    else:
        if not parts[0].isdigit():
            return None
        port, token = int(parts[0]), parts[-1]
    if not 0 < port <= 65535 or len(token) != 32:
        return None
    if any(c not in "0123456789abcdefABCDEF" for c in token):
        return None
    return port, token


def discover_candidates(pid: int | None = None, port: int | None = None) -> list[tuple[int, int, str]]:
    folder = instances_dir()
    found: list[tuple[float, int, int, str]] = []
    if pid is not None:
        path = folder / f"{pid}.token"
        parsed = parse_token_file(path)
        if parsed is not None:
            found.append((path.stat().st_mtime, pid, parsed[0], parsed[1]))
    elif folder.is_dir():
        for path in folder.glob("*.token"):
            if path.name.lower() == "port.token" or not path.stem.isdigit():
                continue
            parsed = parse_token_file(path)
            if parsed is not None:
                try:
                    mtime = path.stat().st_mtime
                except OSError:
                    continue
                found.append((mtime, int(path.stem), parsed[0], parsed[1]))

    if not found and pid is None:
        legacy = Path(os.environ.get("LOCALAPPDATA", "")) / "Astolfo" / "port.token"
        parsed = parse_token_file(legacy)
        if parsed is not None:
            found.append((legacy.stat().st_mtime, 0, parsed[0], parsed[1]))

    found.sort(key=lambda item: (item[0], item[1]), reverse=True)
    candidates = [(item[1], item[2], item[3]) for item in found]
    if port is not None:
        candidates = [item for item in candidates if item[1] == port]
    return candidates


def post_script(
    script: str,
    client_id: str,
    host: str = "127.0.0.1",
    port: int = 6969,
    token: str = "",
    timeout: float = 5.0,
) -> tuple[int, dict, str]:
    request = urllib.request.Request(
        f"http://{host}:{port}/execute_script",
        data=json.dumps({"script": script, "client_id": client_id}, ensure_ascii=False).encode("utf-8"),
        headers={
            "User-Agent": "AstolfoUI/1.0",
            "GUID": token,
            "Content-Type": "application/json; charset=utf-8",
        },
        method="POST",
    )
    try:
        with OPENER.open(request, timeout=timeout) as response:
            raw = response.read().decode("utf-8", "replace")
            status = response.status
    except urllib.error.HTTPError as error:
        raw = error.read().decode("utf-8", "replace")
        status = error.code
    try:
        reply = json.loads(raw)
    except json.JSONDecodeError:
        reply = {}
    if not isinstance(reply, dict):
        reply = {}
    return status, reply, raw


def send(
    script: str,
    host: str = "127.0.0.1",
    port: int | None = None,
    timeout: float = 5.0,
    token: str | None = None,
    pid: int | None = None,
) -> None:
    data = script.encode("utf-8")
    if not data:
        raise SystemExit("script is empty")
    if len(data) > 8 * 1024 * 1024:
        raise SystemExit("script too large (>8MB)")

    candidates: list[tuple[int, int, str]] = []
    if token is not None:
        if port is None:
            port = 6969
        candidates.append((pid or 0, port, token))
    else:
        candidates = discover_candidates(pid=pid, port=port)
        if not candidates:
            raise SystemExit(f"no Astolfo bridge token found under {instances_dir()}")

    last_error = "bridge did not answer"
    for candidate_pid, candidate_port, candidate_token in candidates:
        try:
            status, reply, raw = post_script(
                script,
                str(candidate_pid or pid or "send-script"),
                host=host,
                port=candidate_port,
                token=candidate_token,
                timeout=timeout,
            )
        except OSError as error:
            last_error = f"bridge error on {host}:{candidate_port}: {error}"
            continue

        if status == 200 and reply.get("ok"):
            print(f"sent {len(data)} bytes to {host}:{candidate_port}")
            return
        if status in (401, 403) and len(candidates) > 1:
            last_error = f"token rejected on {host}:{candidate_port}"
            continue
        detail = reply.get("error") or raw.strip() or f"HTTP {status}"
        raise SystemExit(f"bridge rejected the script: {detail}")

    raise SystemExit(last_error)


def main() -> int:
    ap = argparse.ArgumentParser(description="Send a Lua script to the Astolfo loopback HTTP bridge")
    ap.add_argument("script", nargs="?", help="Lua script text, or '-' to read stdin")
    ap.add_argument("-f", "--file", help="Read script from a file")
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int)
    ap.add_argument("--pid", type=int)
    ap.add_argument("--timeout", type=float, default=5.0)
    ap.add_argument("--token", help="32-character bridge token (default: discover from instances)")
    args = ap.parse_args()

    if args.file:
        with open(args.file, "r", encoding="utf-8-sig") as f:
            script = f.read()
    elif args.script == "-":
        script = sys.stdin.read()
    elif args.script is not None:
        script = args.script
    else:
        ap.error("provide a script, -f FILE, or '-' for stdin")

    if args.token is not None and (len(args.token) != 32 or any(c not in "0123456789abcdefABCDEF" for c in args.token)):
        ap.error("--token must be exactly 32 hex characters")

    try:
        send(script, host=args.host, port=args.port, timeout=args.timeout, token=args.token, pid=args.pid)
    except OSError as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
