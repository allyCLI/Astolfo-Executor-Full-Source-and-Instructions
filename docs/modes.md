# Режимы Host

## Hyperion Emulator (по умолчанию)

Хост ищет установленный клиент `0.751.0.7511602` (`version-c1f9d027352b4852`) в `%LOCALAPPDATA%\Bloxstrap\Versions`, `%LOCALAPPDATA%\Fishstrap\Versions` и `%LOCALAPPDATA%\Roblox\Versions`. Совпадение проверяется по размеру и SHA-256 `RobloxPlayerBeta.exe`, поэтому подходят и папки-алиасы с тем же бинарником.

Для запуска собирается теневая папка: файлы клиента подключаются hardlink'ами (или копируются, если hardlink недоступен), `puhh.dll` кладётся как `RobloxPlayerBeta.dll`, рядом — `Astolfo Module.dll` и `emu.ini`. Запускается `RobloxPlayerBeta.exe` из теневой папки. Установленный Roblox не изменяется.

Требования: `puhh.dll` рядом с `Astolfo.Core.exe`, установленный клиент нужной версии, `Astolfo Module.dll`.

## Solara

Режим для уже запущенного `RobloxPlayerBeta.exe`. Хост проверяет SHA-256 `RobloxPlayerBeta.dll` и запускает `ManualMapper.exe` для ручного маппинга `Astolfo Module.dll` без патчей Hyperion. Поддерживается только `0.751.0.7511605` (`version-52ce6b53b208434f`).

Auto-attach выключен по умолчанию. Если включить, хост сам подключится к подходящему запущенному клиенту; в режиме Hyperion Emulator автоинжекта нет.

## Hyperion Patcher

Отключён в этой сборке.

## Что выбрать

| Ситуация | Режим |
| --- | --- |
| Установлен клиент `0.751.0.7511602` (`version-c1f9d027352b4852`) | Hyperion Emulator |
| Нужно подключиться к запущенному Roblox `0.751.0.7511605` | Solara |
| Другая версия Roblox | не поддерживается |
