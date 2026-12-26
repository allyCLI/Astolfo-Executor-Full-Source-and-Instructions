# tools

- `package-portable.ps1` — публикация Host и MCP, сборка payload в `%TEMP%\astolfo-portable-payload`.
- `finish-package.ps1` — упаковка payload в `dist\Astolfo.exe` и `dist\Astolfo-build-<date>.zip`.
- `publish-release.ps1` — сборка, упаковка и (с `-Upload`) публикация runtime-файлов.
- `upload-module.ps1` — загрузка одного файла на сайт; нужен `ASTOLFO_ADMIN_TOKEN`.
- `protect-release.ps1`, `protect-managed-assembly.ps1` — защита через VMProtect.
- `create-update-manifest.ps1`, `sign-release.ps1`, `release-audit.ps1`, `bootstrap-release-key.ps1`, `publish-update.ps1` — манифест, подпись и аудит релиза.
- `bridge-send.py`, `bridge-control.py`, `exec-probe.py`, `send_script.py` — работа с HTTP bridge модуля.
- `auto_sunc.py`, `auto_debunc.py`, `sunc-run.ps1` — прогон тестов через bridge.
- `AstolfoMcp/` — MCP-сервер (`Astolfo.Mcp.exe`).
- `PortableLauncher/` — портативный лаунчер (`Astolfo.exe`).
- `vmprotect/` — профили VMProtect.
- Остальные `probe-*.lua`, `sunc-*.lua`, `*.py`, `*.ps1` — отладочные и исследовательские скрипты для ручных прогонов.
