# Тесты UNC и sUNC

## Текущий результат

- UNC: 99.
- sUNC: 83 passed, 3 failed.

Три падения sUNC вызваны проблемами с байткодом на стороне самих разработчиков sUNC; для Astolfo это не регрессия.

## Раннеры

- `Host/ui/tests/unc.lua` — UNC-раннер. Скачивает набор тестов, ждёт загрузки игры, пишет `unc-console.txt`, `unc-report.json`, `unc-result.txt`, `unc-done.txt` в `Workspace`.
- `Host/ui/tests/sunc.lua` — официальный sUNC-раннер. Пишет `sunc-console.txt`, `sunc-result.txt`, `sunc-fails.txt`, `sunc-done.txt`.

## Как запустить

1. Запустите Roblox и зайдите на официальный тестовый плейс sUNC `90441122676618` (в другом месте sUNC-раннер выведет предупреждение).
2. Дождитесь полной загрузки игры: раннеры ждут `game:IsLoaded()` и делают паузу 1.5 с.
3. Запустите Astolfo Host, выберите клиент и выполните инжект.
4. Откройте `Host/ui/tests/sunc.lua` (или `unc.lua`) в редакторе и нажмите Execute.
5. Итог смотрите в `Workspace\sunc-result.txt` и `Workspace\sunc-fails.txt` (или `Workspace\unc-result.txt`).

В `tests/` лежат дополнительные скрипты: `luarmor_compatibility_test.lua`, `send_flags.lua`, `debunc.lua`, `sunc.lua`.
