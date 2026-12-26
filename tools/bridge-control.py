#!/usr/bin/env python3
"""Inspect, park or re-arm an Astolfo module over its loopback HTTP bridge.

The token file written by the module is "<port> <32-hex token>".  Requests carry
the Solara-style headers User-Agent: AstolfoUI/1.0 and GUID: <token>:

    POST /state    -> current bridge state
    POST /request  -> {"request": "pause" | "resume" | "Attach"}
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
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
    port = int(parts[0]) if len(parts) > 1 else 6969
    token = parts[-1]
    if len(token) != 32:
        raise SystemExit(f"token in {path} is {len(token)} chars, expected 32")
    return port, token


def post_json(port: int, token: str, route: str, payload: dict, timeout: float = 5.0) -> tuple[int, dict, str]:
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
            raw = response.read().decode("utf-8", "replace")
            status = response.status
    except urllib.error.HTTPError as error:
        raw = error.read().decode("utf-8", "replace")
        status = error.code
    try:
        parsed = json.loads(raw)
    except json.JSONDecodeError:
        parsed = {}
    if not isinstance(parsed, dict):
        parsed = {}
    return status, parsed, raw


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, required=True)
    ap.add_argument("command", nargs="?", choices=["state", "pause", "resume"], default="state")
    args = ap.parse_args()
    port, token = load_instance(args.pid)

    try:
        if args.command == "state":
            status, reply, raw = post_json(port, token, "state", {})
            if status != 200 or not reply.get("ok"):
                detail = reply.get("error") or raw.strip() or f"HTTP {status}"
                raise SystemExit(f"bridge error: {detail}")
            print(
                f"pid {args.pid} port {port} state {reply.get('state', '?')} "
                f"(initialized={bool(reply.get('initialized'))}, "
                f"suspended={bool(reply.get('suspended'))})"
            )
            return 0

        status, reply, raw = post_json(port, token, "request", {"request": args.command})
        if status != 200 or not reply.get("ok"):
            detail = reply.get("error") or raw.strip() or f"HTTP {status}"
            raise SystemExit(f"bridge error: {detail}")
        was = "parked" if reply.get("was_suspended") else "live"
        print(f"pid {args.pid} sent {args.command}; was {was} (state {reply.get('state', '?')})")
        return 0
    except OSError as error:
        raise SystemExit(f"bridge error: {error}")


if __name__ == "__main__":
    raise SystemExit(main())
