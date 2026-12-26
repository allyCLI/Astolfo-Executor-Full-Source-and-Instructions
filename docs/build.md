# Сборка из исходников

## Требования

- Windows 10/11 x64.
- Visual Studio 18 с toolset `v145` (MSVC) и Windows SDK 10.
- .NET 8 SDK.
- PowerShell 5.1+.
- Microsoft Edge WebView2 Runtime (для запуска хоста).

Проекты `Astolfo.vcxproj` и `ManualMapper\injector.vcxproj` собираются в `Release|x64`. Команды ниже выполняются из корня репозитория в консоли, где доступен `MSBuild.exe` (Developer PowerShell for VS), либо укажите полный путь к MSBuild. Если установлен другой toolset, поменяйте `PlatformToolset` в соответствующих vcxproj.

## Модуль

```powershell
MSBuild.exe Astolfo.vcxproj /p:Configuration=Release /p:Platform=x64 /m /v:minimal
```

Выход: `build\bin\x64\Release\Astolfo Module.dll`.

## ManualMapper

```powershell
MSBuild.exe ManualMapper\injector.vcxproj /p:Configuration=Release /p:Platform=x64 /m /v:minimal
Copy-Item ManualMapper\x64\Release\injector.exe Host\ManualMapper.exe -Force
```

Хост и упаковка ищут `Host\ManualMapper.exe`, а проект собирается под именем `injector.exe`.

## Host

```powershell
dotnet build Host\Astolfo.Host.csproj -c Release
```

Выход: `Host\bin\Release\net8.0-windows\Astolfo.Core.exe`. Проект копирует рядом `Astolfo Module.dll`, `ManualMapper.exe` и `puhh.dll`, если они есть на момент сборки.

## MCP-сервер (опционально)

```powershell
dotnet build tools\AstolfoMcp\Astolfo.Mcp.csproj -c Release
```

Выход: `tools\AstolfoMcp\bin\Release\net8.0\Astolfo.Mcp.exe`.

## LicenseTool (опционально)

```powershell
dotnet build LicenseTool\Astolfo.LicenseTool.csproj -c Release
```

## Портативная сборка

```powershell
.\tools\package-portable.ps1
.\tools\finish-package.ps1
```

`package-portable.ps1` публикует Host и MCP как self-contained single-file приложения, собирает payload в `%TEMP%\astolfo-portable-payload` и требует готовый `Astolfo Module.dll`, `Host\ManualMapper.exe` и `Host\puhh.dll`. `finish-package.ps1` запечатывает payload в лаунчер и пересоздаёт архивы.

В `dist\` после этого лежат два файла:

- `Astolfo.exe` — портативный лаунчер;
- `Astolfo-build-<дата>.zip` — архив payload.

Промежуточный `Astolfo-PortablePayload.zip` остаётся в `build\release-staging`. Параметры `-Version`, `-BuildDate`, `-CertificateThumbprint` и `-RequireSignedManifest` у `finish-package.ps1` задают версию, дату, подпись Authenticode и подписанный манифест.

## Защита и публикация

Для релиза с VMProtect Professional 3.10.x:

```powershell
.\tools\protect-release.ps1 -VmProtectCon '<путь к VMProtect_Con,2.exe>'
```

Скрипт защищает нативный модуль профилем `tools\vmprotect\Astolfo.NativePack.vmp` (лимит файла для сайта — 8 MiB), затем собирает портативный пакет. Профиль `Astolfo.ManagedPack.vmp` используется для управляемых сборок. Передавать .NET single-file бинарники через нативный профиль нельзя: CLR не запустит защищённый файл.

Публикация runtime-файлов (`Astolfo Module.dll`, `decompiler.exe.zip`, `ManualMapper.exe`) на сайт:

```powershell
$env:ASTOLFO_ADMIN_TOKEN = '<admin token>'
.\tools\publish-release.ps1 -Upload
# или только один файл:
.\tools\upload-module.ps1 -Path 'build\bin\x64\Release\Astolfo Module.dll'
```

Без токена публикация не выполняется. Токен не хранится в репозитории.

## Если MSBuild или сеть ругаются на прокси и сертификаты

В текущей сессии PowerShell:

```powershell
Remove-Item Env:http_proxy, Env:https_proxy, Env:SSL_CERT_DIR, Env:SSL_CERT_FILE -ErrorAction SilentlyContinue
$env:no_proxy = '*'
```

## Примечания

- `Host\puhh.dll` — готовый бинарный компонент Hyperion Emulator, не собирается из исходников.
- `third_party\tovek\decompiler.exe` — готовый декомпилятор (MIT), лицензия рядом: `third_party\tovek\LICENSE.txt`.
- `Host\Astolfo Module.dll` и `Host\ManualMapper.exe` в репозиторий не входят: это копии собранных `src` и `ManualMapper`.
