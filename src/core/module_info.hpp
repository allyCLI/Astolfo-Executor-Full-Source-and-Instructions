#pragma once

#include "core/roblox/security/xorstr.hpp"

#ifndef ASTOLFO_VERSION
#define ASTOLFO_VERSION "1.2.3"
#endif

namespace ModuleInfo
{
// Executor & branding identity
inline const char* ExecutorName = XORSTR_STATIC("Astolfo");
inline constexpr const wchar_t* ExecutorNameW = L"Astolfo";
inline const char* BrandTitle = XORSTR_STATIC("ASTOLFO");
inline constexpr const char* Version = ASTOLFO_VERSION;
inline constexpr const char* VersionLabel = "v" ASTOLFO_VERSION;
// Keep the existing user-data contract while the executor identity changes.
inline constexpr const char* StorageName = "Astolfo";

// Build & release artifacts
inline constexpr const char* ModuleAssetName = "Astolfo Module.dll";
inline constexpr const wchar_t* ModuleFileNameW = L"Astolfo Module.dll";
inline constexpr const char* DecompilerAssetName = "decompiler.exe";
inline constexpr const wchar_t* DecompilerFileNameW = L"decompiler.exe";
inline constexpr const char* ChecksumsAssetName = "SHA256SUMS.txt";

// Auto-update configuration
// The module updater is intentionally disabled. Astolfo.Host owns the
// AlwaysData update flow and verifies the downloaded bytes before injection.
inline const char* RepoSlug = XORSTR_STATIC("");
inline const char* AutoUpdateUrl = XORSTR_STATIC("");
inline const char* UpdaterUserAgent = XORSTR_STATIC("Astolfo-Updater");

// HTTP identity headers
inline const char* ExecutorUserAgent = XORSTR_STATIC("Astolfo/1.0");
inline const char* FingerprintHeader = XORSTR_STATIC("Astolfo-Fingerprint");
inline const char* UserIdentifierHeader = XORSTR_STATIC("Astolfo-User-Identifier");

// Local services & endpoints
inline constexpr const char* CommHost = "127.0.0.1";
inline constexpr const char* CommPort = "6969";
inline constexpr const char* DecompilerUrl = "http://127.0.0.1:3000/decompile/raw";
inline constexpr const char* DecompilerProbeUrl = "http://127.0.0.1:3000/";

// Environment & paths
inline const char* HiddenGuiName = XORSTR_STATIC("AstolfoHiddenGui");
inline constexpr const char* WorkspaceSubdir = "workspace";
} // namespace ModuleInfo
