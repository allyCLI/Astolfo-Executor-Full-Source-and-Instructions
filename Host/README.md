# Astolfo Host

`Astolfo.Core.exe` — оболочка на C# (.NET 8, WinForms + WebView2). Её запускает лаунчер `Astolfo.exe` или сборка из `Host\bin\Release\net8.0-windows`. Интерфейс лежит в `Host/ui` и встраивается в exe при сборке.

## Сборка

```powershell
dotnet build .\Astolfo.Host.csproj -c Release
```

`Astolfo.Host.csproj` копирует в выходную папку `puhh.dll`, `ManualMapper.exe` и `..\build\bin\x64\Release\Astolfo Module.dll`, если они есть. Модуль и маппер собираются из `src` и `ManualMapper` (см. `../docs/build.md`). `puhh.dll` — готовый компонент режима Hyperion Emulator.

## Режимы

- **Hyperion Emulator** (по умолчанию): находит установленный клиент `0.751.0.7511602` (`version-c1f9d027352b4852`) в `%LOCALAPPDATA%\{Bloxstrap,Fishstrap,Roblox}\Versions`, собирает теневую папку с hardlink'ами, кладёт туда `puhh.dll` как `RobloxPlayerBeta.dll`, модуль и `emu.ini`, запускает клиент. Файлы установленного Roblox не меняются.
- **Solara**: инжектит `Astolfo Module.dll` в уже запущенный `RobloxPlayerBeta.exe` через `ManualMapper.exe` без патчей Hyperion. Поддерживается только `0.751.0.7511605` (`version-52ce6b53b208434f`): хост сверяет SHA-256 `RobloxPlayerBeta.dll` и отказывается работать с другими сборками.
- **Hyperion Patcher**: отключён.

Auto-attach по умолчанию выключен и работает только в режиме Solara. Маппинг идёт только через x64 `ManualMapper.exe` рядом с хостом. Манифест требует права администратора (`requireAdministrator`).

## Bridge

Модуль поднимает loopback HTTP/1.1 JSON bridge. Хост общается с ним напрямую, интерфейс WebView2 — отдельно.

- Адрес: `127.0.0.1`
- Порт: `6969`, для дополнительного клиента — эфемерный
- Токен: `%LOCALAPPDATA%\Astolfo\instances\<pid>.token`, формат `"<port> <token>"`, токен 32 hex-символа. `%LOCALAPPDATA%\Astolfo\port.token` дублирует токен клиента на порту `6969`.
- Заголовки: `User-Agent: AstolfoUI/1.0`, `GUID: <token>`, `Content-Type: application/json; charset=utf-8`
- Ответы: JSON, `Connection: close`; ошибки: `401` неверный токен, `404` неизвестный маршрут, `405` неверный метод, `400` битый запрос, `413` слишком большой запрос.
- Лимиты: 16 KiB заголовки, 32 MiB тело JSON, 8 MiB скрипт после декодирования.

Маршруты:

- `GET`/`POST /state`: `ok`, `state` (`loading`, `ready`, `parked`), `initialized`, `suspended`, `pid`, `port`, `version`, `multi_client`.
- `POST /request`: `{"request":"pause"}` паркует исполнитель, `{"request":"resume"}` или `{"request":"Attach"}` возвращает его в работу. В ответе `was_suspended` — состояние до запроса.
- `POST /client_manager`: `{"request":"scan_clients"}` возвращает карту pid → `username`, `thumb`, `status`, `initialized`, `suspended`, `ready`; `{"request":"enable_mc","value":true|false}` переключает `multi_client`.
- `POST /execute_script`: `{"script":"...","client_id":"<pid>"}` ставит Lua-скрипт в очередь. Если модуль запаркован, возвращает `ok:false, suspended:true`; если Roblox ещё грузится — `initialized:false`.

Старый протокол с raw TCP и длиной кадра удалён. HTTP-маршруты используют `tools\bridge-send.py`, `tools\bridge-control.py`, `tools\exec-probe.py`, `tools\auto_sunc.py`, `tools\auto_debunc.py`, `tools\send_script.py` и `tools\AstolfoMcp`.

## Workspace и Auto-Execute

`Workspace` — песочница файловой системы: скрипты, вывод `saveinstance`, лог хоста. `Auto-Execute` сканируется после каждой успешной инжекции (и после возобновления запаркованного модуля); каждый `*.lua` запускается в своём `task.spawn`, чтобы yield одного скрипта не блокировал остальные. Портативный лаунчер создаёт обе папки рядом с собой и передаёт путь через `--root "<folder>"` (и `ASTOLFO_ROOT` для старых хостов). Хост пишет корень в `%APPDATA%\Astolfo\workspace-path.txt`, модуль читает его при старте. Хост, запущенный из папки сборки, держит папки рядом с exe.

`Scripts` — папка по умолчанию для открытия и сохранения скриптов. `%LOCALAPPDATA%\Astolfo` хранит лицензию, кэш и токены экземпляров; `%APPDATA%\Astolfo` — настройки и конфиг Discord.

## Обновления и проверки

Удалённая загрузка модуля и автообновление в локальной сборке отключены: инжект берёт `Astolfo Module.dll` и `ManualMapper.exe` из payload (или из папки сборки) и не запускает запрос обновления. Проверки лицензии и policy работают как обычно (`https://athaya.alwaysdata.net/astolfo/v1`).

## Требования

Нужен Microsoft Edge WebView2 Runtime. UI-ассеты (`Host/ui`) встраиваются в `Astolfo.Core.exe` как ресурсы и отдаются из памяти, папка `ui` рядом с exe не нужна.

## Discord RPC

`DiscordPresence.cs` подключается к локальному `discord-ipc-*` и держит `SET_ACTIVITY`, пока запущен хост. В активности видны ссылка на приглашение, статус подключения клиента и кнопка Visit на `https://discord.gg/haM5KSREFv`.

Имя приложения в Discord задаёт application id, а не payload RPC. По умолчанию используется публичный id (отображается как "AstolfoBot"). Свой id можно положить в `%APPDATA%\Astolfo\discord-client-id.txt`. Остальные поля читаются из `%APPDATA%\Astolfo\discord-rpc.json` и перечитываются примерно раз в 15 секунд:

```json
{
  "details": "Astolfo Executor",
  "state": "",
  "largeImage": "https://example.com/avatar.png",
  "largeText": "Astolfo",
  "smallImage": "",
  "smallText": "",
  "buttons": [ { "label": "Visit", "url": "https://discord.gg/haM5KSREFv" } ]
}
```

Если `details` и `state` пустые, показываются `Tab: <текущая вкладка>` и `Injected - PID: <pid Roblox>`. Поле `largeImage` принимает ключ ассета приложения или https-URL. Кнопок максимум две. Закрытие хоста снимает активность.
