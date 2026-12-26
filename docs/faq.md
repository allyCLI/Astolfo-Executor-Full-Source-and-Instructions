# FAQ

### Почему у sUNC 3 failed?

Это проблемы с байткодом на стороне самих разработчиков sUNC. Результат Astolfo: 83 passed, 3 failed; UNC — 99.

### Hyperion Emulator пишет, что puhh.dll отсутствует

Положите `puhh.dll` рядом с `Astolfo.Core.exe` (в репозитории он лежит в `Host\puhh.dll`) и пересоберите или переупакуйте Host.

### Hyperion Emulator не находит Roblox

Нужен установленный клиент `0.751.0.7511602` (`version-c1f9d027352b4852`) в `%LOCALAPPDATA%\Bloxstrap\Versions`, `%LOCALAPPDATA%\Fishstrap\Versions` или `%LOCALAPPDATA%\Roblox\Versions`. Проверяется SHA-256 `RobloxPlayerBeta.exe`.

### Solara отказывается инжектить

Режим поддерживает только `0.751.0.7511605` (`version-52ce6b53b208434f`). Хост сверяет SHA-256 `RobloxPlayerBeta.dll`; на других сборках инжект заблокирован.

### Ошибка "Invalid invite code" или лицензии

Ключ и invite-код проверяются на `https://athaya.alwaysdata.net/astolfo/v1`. Ключ привязан к устройству (HWID). Проверьте раскладку и пробелы; для переноса на другой ПК используйте сброс устройства, если он доступен для ключа.

### Почему запрашиваются права администратора

Манифест `Astolfo.Core` требует `requireAdministrator`: без прав администратора невозможен ручной маппинг DLL в процесс Roblox.

### Закрыл Host, скрипты перестали работать

Так и задумано: при закрытии хоста модуль паркуется и снимает хуки с окружением. Запустите Host снова; Roblox перезапускать не нужно.

### Нужен ли WebView2?

Да, Microsoft Edge WebView2 Runtime. В Windows 11 он обычно уже установлен. UI встроен в `Astolfo.Core.exe`, отдельная папка `ui` не нужна.

### Где хранятся файлы?

- `Workspace` рядом с лаунчером или хостом: файлы скриптов, вывод `saveinstance`, логи;
- `%LOCALAPPDATA%\Astolfo`: лицензия, кэш, `instances\<pid>.token`, `Crashlogs`, `Logs.log`;
- `%APPDATA%\Astolfo`: настройки, `discord-rpc.json`, `discord-client-id.txt`, `workspace-path.txt`, `mcp\`.

### Работает ли на других версиях Roblox?

Нет. Оффсеты и проверки привязаны к `0.751.0.7511605` (Solara) и `0.751.0.7511602` (Hyperion Emulator). На неподдерживаемой сборке хост откажет в инжекте.

### Автообновление есть?

В локальной сборке удалённые обновления модуля отключены. Проверки лицензии и policy при этом работают.
