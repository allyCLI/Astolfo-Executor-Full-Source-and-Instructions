#!/usr/bin/env python3
"""Send a Lua script to one Astolfo module instance over its loopback API.

The token file written by the module is "<port> <32-hex token>".  The module
hosts the Solara-style JSON bridge:

    POST /execute_script
    Headers: User-Agent: AstolfoUI/1.0, GUID: <token>
    Body:    {"script": "...", "client_id": "<pid>"}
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


def load_instance(pid: int) -> tuple[int, str]:
    folder = Path(os.environ["LOCALAPPDATA"]) / "Astolfo" / "instances"
    path = folder / f"{pid}.token"
    if not path.is_file():
        raise SystemExit(f"no bridge token at {path}")
    raw = path.read_text(encoding="ascii").strip()
    parts = raw.split()
    if len(parts) == 1:
        return 6969, parts[0]
    port, token = parts[0], parts[-1]
    if len(token) != 32:
        raise SystemExit(f"token in {path} is {len(token)} chars, expected 32")
    return int(port), token


def post_json(port: int, token: str, route: str, payload: dict, timeout: float) -> tuple[int, str]:
    request = urllib.request.Request(
        f"http://127.0.0.1:{port}/{route}",
        data=json.dumps(payload, ensure_ascii=False).encode("utf-8"),
        headers={
            "User-Agent": "AstolfoUI/1.0",
            "GUID": token,
            "Content-Type": "application/json; charset=utf-8",
        },
        method="POST",
    )
    try:
        with OPENER.open(request, timeout=timeout) as response:
            return response.status, response.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as error:
        return error.code, error.read().decode("utf-8", "replace")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, required=True)
    ap.add_argument("-f", "--file")
    ap.add_argument("script", nargs="?")
    ap.add_argument("--timeout", type=float, default=5.0)
    args = ap.parse_args()

    if args.file:
        script = Path(args.file).read_text(encoding="utf-8-sig")
    elif args.script == "-" or args.script is None:
        script = sys.stdin.read()
    else:
        script = args.script

    data = script.encode("utf-8")
    if not data:
        raise SystemExit("empty script")
    port, token = load_instance(args.pid)

    try:
        status, body = post_json(
            port,
            token,
            "execute_script",
            {"script": script, "client_id": str(args.pid)},
            args.timeout,
        )
    except OSError as error:
        raise SystemExit(f"bridge error on 127.0.0.1:{port}: {error}")

    try:
        reply = json.loads(body)
    except json.JSONDecodeError:
        reply = {}
    if status != 200 or not reply.get("ok"):
        detail = reply.get("error") or body.strip() or f"HTTP {status}"
        raise SystemExit(f"bridge error on 127.0.0.1:{port}: {detail}")

    print(f"sent {len(data)} bytes to pid {args.pid} on port {port} (queued {reply.get('bytes', len(data))})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
