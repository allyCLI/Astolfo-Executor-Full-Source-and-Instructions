# UNC and sUNC tests

## Current result

- UNC: 99.
- sUNC: 83 passed, 3 failed.

The three sUNC failures are caused by bytecode issues on the sUNC developers' side; they are not a regression in Astolfo.

## Runners

- `Host/ui/tests/unc.lua`: UNC runner. Downloads the test suite, waits for the game to load, and writes `unc-console.txt`, `unc-report.json`, `unc-result.txt`, `unc-done.txt` to `Workspace`.
- `Host/ui/tests/sunc.lua`: official sUNC runner. Writes `sunc-console.txt`, `sunc-result.txt`, `sunc-fails.txt`, `sunc-done.txt`.

## How to run

1. Start Roblox and join the official sUNC test place `90441122676618` (the sUNC runner prints a warning in any other place).
2. Wait for the game to finish loading: the runners wait for `game:IsLoaded()` and pause for 1.5 seconds.
3. Start Astolfo Host, select the client and inject.
4. Open `Host/ui/tests/sunc.lua` (or `unc.lua`) in the editor and click Execute.
5. Read the summary in `Workspace\sunc-result.txt` and `Workspace\sunc-fails.txt` (or `Workspace\unc-result.txt`).

Additional scripts are in `tests/`: `luarmor_compatibility_test.lua`, `send_flags.lua`, `debunc.lua`, `sunc.lua`.
