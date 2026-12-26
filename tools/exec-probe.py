#!/usr/bin/env python3
"""Send scripts through the host's exact execution wrapper and print the capture.

Used to isolate whether loadstring, yields and HttpGet work the same way the
"Execute" button runs them.
"""
from __future__ import annotations

import argparse
import json
import os
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path

OPENER = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def load_instance(pid: int) -> tuple[int, str]:
    folder = Path(os.environ["LOCALAPPDATA"]) / "Astolfo" / "instances"
    path = folder / f"{pid}.token"
    raw = path.read_text(encoding="ascii").strip()
    parts = raw.split()
    if len(parts) == 1:
        return 6969, parts[0]
    return int(parts[0]), parts[-1]


def lua_quote(value: str) -> str:
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def resolve_workspace() -> Path:
    """Mirror the module's workspace resolution (entry.cpp).

    The portable launcher records the real Workspace next to the launcher in
    %APPDATA%\\Astolfo\\workspace-path.txt; only a manual-map run without that
    pointer falls back to the app-data folder. Reading the hardcoded fallback
    made every probe report "(no capture file)" while the module wrote into
    the launcher's Workspace.
    """
    appdata = Path(os.environ["APPDATA"])
    pointer = appdata / "Astolfo" / "workspace-path.txt"
    try:
        configured = pointer.read_text(encoding="utf-8-sig").strip().strip('"')
        if configured and Path(configured).is_absolute():
            return Path(configured)
    except OSError:
        pass
    return appdata / "Astolfo" / "workspace"


def build_wrapper(script: str, file_name: str) -> str:
    equals = 1
    while equals < 64 and ("]" + "=" * equals + "]") in script:
        equals += 1
    eq = "=" * equals
    open_b = "[" + eq + "["
    close_b = "]" + eq + "]"
    return (
        "local __astolfo_file = " + lua_quote(file_name) + "\n"
        "pcall(function() delfile(__astolfo_file) end)\n"
        "local __astolfo_connection\n"
        "pcall(function()\n"
        "    __astolfo_connection = game:GetService(\"LogService\").MessageOut:Connect(function(message, messageType)\n"
        "        pcall(function()\n"
        "            local prefix = \"\"\n"
        "            if messageType == Enum.MessageType.MessageError then prefix = \"error: \"\n"
        "            elseif messageType == Enum.MessageType.MessageWarning then prefix = \"warning: \" end\n"
        "            appendfile(__astolfo_file, prefix .. tostring(message) .. \"\\n\")\n"
        "        end)\n"
        "    end)\n"
        "end)\n"
        "pcall(function() task.delay(10, function() if __astolfo_connection then __astolfo_connection:Disconnect() end end) end)\n"
        "local __astolfo_source = " + open_b + "\n" + script + "\n" + close_b + "\n"
        "local __astolfo_ok, __astolfo_error = pcall(function()\n"
        "    local __astolfo_chunk, __astolfo_compile_error = loadstring(__astolfo_source)\n"
        "    if not __astolfo_chunk then error(__astolfo_compile_error) end\n"
        "    __astolfo_chunk()\n"
        "end)\n"
        "if not __astolfo_ok then\n"
        "    pcall(function() appendfile(__astolfo_file, \"[Error] \" .. tostring(__astolfo_error) .. \"\\n\") end)\n"
        "end\n"
    )


def send(pid: int, payload: str) -> None:
    port, token = load_instance(pid)
    data = payload.encode("utf-8")
    request = urllib.request.Request(
        f"http://127.0.0.1:{port}/execute_script",
        data=json.dumps({"script": payload, "client_id": str(pid)}, ensure_ascii=False).encode("utf-8"),
        headers={
            "User-Agent": "AstolfoUI/1.0",
            "GUID": token,
            "Content-Type": "application/json; charset=utf-8",
        },
        method="POST",
    )
    try:
        with OPENER.open(request, timeout=5) as response:
            status = response.status
            body = response.read().decode("utf-8", "replace")
    except urllib.error.HTTPError as error:
        status = error.code
        body = error.read().decode("utf-8", "replace")
    except OSError as error:
        raise RuntimeError(f"bridge error on 127.0.0.1:{port}: {error}") from error

    try:
        reply = json.loads(body)
    except json.JSONDecodeError:
        reply = {}
    if status != 200 or not reply.get("ok"):
        detail = reply.get("error") or body.strip() or f"HTTP {status}"
        raise RuntimeError(f"bridge rejected the script: {detail}")


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--pid", type=int, required=True)
    ap.add_argument("--wait", type=float, default=4.0)
    ap.add_argument("script", nargs="?")
    ap.add_argument("-f", "--file")
    args = ap.parse_args()

    source = Path(args.file).read_text(encoding="utf-8-sig") if args.file else args.script
    if not source:
        raise SystemExit("no script")

    name = "probe-" + str(time.time_ns()) + "-console.txt"
    wrapper = build_wrapper(source, name)
    send(args.pid, wrapper)
    time.sleep(args.wait)

    path = resolve_workspace() / name
    print("capture:", path)
    print(path.read_text(encoding="utf-8") if path.exists() else "(no capture file)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
