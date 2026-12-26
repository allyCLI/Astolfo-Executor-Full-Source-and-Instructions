# Astolfo

Исполнитель Luau-скриптов для Roblox под Windows x64: инжектируемый модуль, хост с WebView2-интерфейсом, ручной маппер и служебные утилиты.

## Статус

- Live-инжект (режим Solara): Roblox `0.751.0.7511605` (`version-52ce6b53b208434f`).
- Hyperion Emulator: запускает установленный клиент `0.751.0.7511602` (`version-c1f9d027352b4852`) из теневой папки с подменённым `RobloxPlayerBeta.dll` (`puhh.dll`). Файлы установленного Roblox не изменяются.
- UNC: 99.
- sUNC: 83 passed, 3 failed. Три падения вызваны проблемами с байткодом на стороне самих разработчиков sUNC.

## Возможности

- Luau-окружение: `loadstring`, `getgenv`, `hookfunction`, `newcclosure`, замыкания и хуки, метатаблицы, рефлексия, сигналы (`firesignal`, `getconnections`, `fireclickdetector`, `firetouchinterest`), `getscriptbytecode`, `decompile`, `saveinstance` с декомпиляцией `LocalScript` и `ModuleScript`.
- Файловая система в `Workspace`, `getcustomasset`, HTTP (`request`, `HttpGet`, `HttpPost`), WebSocket.
- `Drawing`, DX11-оверлей (ImGui), встроенный редактор скриптов.
- RakNet, криптография, `bit`, регулярные выражения, файловые диалоги, rconsole.
- Хост: режимы Hyperion Emulator и Solara, Auto-Execute, MCP-сервер для Claude Desktop и Codex, Discord RPC.

## Состав репозитория

| Путь | Назначение |
| --- | --- |
| `src/` | исходники `Astolfo Module.dll` (C++20) |
| `Host/` | `Astolfo.Core.exe`: WinForms + WebView2, инжект, лицензия, policy, Discord RPC |
| `Host/ui/` | HTML/CSS/JS интерфейса, тесты UNC и sUNC |
| `ManualMapper/` | исходники `ManualMapper.exe` (ручной маппинг DLL в процесс Roblox) |
| `LicenseTool/` | проверка ключа и HWID |
| `tools/` | сборка, упаковка, публикация, MCP-сервер, портативный лаунчер, отладочные скрипты |
| `third_party/` | Luau, ImGui, cpr, curl, mbedtls, zstd, nlohmann/json, httplib, tovek/decompiler |
| `tests/` | тестовые Lua-скрипты |
| `docs/` | инструкции |

## Сборка

Нужны Windows 10/11 x64, Visual Studio 18 с MSVC v145, .NET 8 SDK и WebView2 Runtime.

```powershell
MSBuild.exe Astolfo.vcxproj /p:Configuration=Release /p:Platform=x64 /m /v:minimal
MSBuild.exe ManualMapper\injector.vcxproj /p:Configuration=Release /p:Platform=x64 /m /v:minimal
Copy-Item ManualMapper\x64\Release\injector.exe Host\ManualMapper.exe -Force
dotnet build Host\Astolfo.Host.csproj -c Release
dotnet build tools\AstolfoMcp\Astolfo.Mcp.csproj -c Release
```

Результат: `build\bin\x64\Release\Astolfo Module.dll` и `Host\bin\Release\net8.0-windows\Astolfo.Core.exe`. Портативная сборка и защита через VMProtect описаны в [docs/build.md](docs/build.md).

## Документация

- [Установка и запуск](docs/install.md)
- [Режимы Host](docs/modes.md)
- [Сборка из исходников](docs/build.md)
- [UNC и sUNC](docs/tests.md)
- [Bridge-контракт](Host/README.md)
- [FAQ](docs/faq.md)

## Благодарности

nil (nildadev), 27km (32mms), vinyx (rqxcq), angek (angek0870).

## Лицензия

GPL-3.0 ([LICENSE](LICENSE)). У сторонних компонентов в `third_party/` и бинарных зависимостей (`Host/puhh.dll`, `third_party/tovek/decompiler.exe`) свои лицензии.
