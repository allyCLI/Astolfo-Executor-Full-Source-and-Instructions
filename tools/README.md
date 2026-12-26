# tools

- `package-portable.ps1`: publishes Host and MCP and assembles the payload in `%TEMP%\astolfo-portable-payload`.
- `finish-package.ps1`: packs the payload into `dist\Astolfo.exe` and `dist\Astolfo-build-<date>.zip`.
- `publish-release.ps1`: builds, packages and (with `-Upload`) publishes runtime files.
- `upload-module.ps1`: uploads a single file to the site; requires `ASTOLFO_ADMIN_TOKEN`.
- `protect-release.ps1`, `protect-managed-assembly.ps1`: VMProtect protection.
- `create-update-manifest.ps1`, `sign-release.ps1`, `release-audit.ps1`, `bootstrap-release-key.ps1`, `publish-update.ps1`: manifest, signing and release audit.
- `bridge-send.py`, `bridge-control.py`, `exec-probe.py`, `send_script.py`: module HTTP bridge clients.
- `auto_sunc.py`, `auto_debunc.py`, `sunc-run.ps1`: test runners over the bridge.
- `AstolfoMcp/`: MCP server (`Astolfo.Mcp.exe`).
- `PortableLauncher/`: portable launcher (`Astolfo.exe`).
- `vmprotect/`: VMProtect profiles.
- Other `probe-*.lua`, `sunc-*.lua`, `*.py`, `*.ps1` files: debugging and research scripts for manual runs.
