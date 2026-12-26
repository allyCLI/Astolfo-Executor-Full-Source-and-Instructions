#include "core/license/license.hpp"

#include "client/env/libs/http/http.hpp"
#include "core/diagnostics/log.hpp"
#include "core/module_info.hpp"

#include <Windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <cpr/cpr.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "crypt32.lib")

namespace License
{
namespace
{
constexpr const char* kClientVersion = ModuleInfo::Version;
// A fresh server answer is reused for this long, so injecting several clients
// in a row does not produce one HTTP request per client.
constexpr long long kFreshMs = 10 * 60 * 1000;
// A successful online check may be used while the service is unreachable for
// at most this long. The timestamp is protected together with the cache.
constexpr long long kOfflineWindowMs = 72LL * 60 * 60 * 1000;

struct CacheEntry
{
    std::string key;
    std::string device;
    long long expires = 0;
    long long checked = 0;
};

long long NowMs()
{
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string RootFolder()
{
    char appdata[MAX_PATH]{};
    if (!GetEnvironmentVariableA("LOCALAPPDATA", appdata, MAX_PATH) || appdata[0] == '\0')
        return {};
    std::string folder(appdata);
    folder += XORSTR("\\Astolfo");
    CreateDirectoryA(folder.c_str(), nullptr);
    return folder;
}

bool Exists(const std::string& path)
{
    return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::string ReadAll(const std::string& path)
{
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        return {};
    return std::string(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());
}

void Trim(std::string& value);

std::string ReadProtectedKey(const std::string& path)
{
    const std::string blob = ReadAll(path);
    if (blob.empty())
        return {};

    DATA_BLOB input{};
    input.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(blob.data()));
    input.cbData = static_cast<DWORD>(blob.size());
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, 0, &output))
        return {};

    std::string key(reinterpret_cast<char*>(output.pbData), output.cbData);
    if (output.pbData)
        LocalFree(output.pbData);
    Trim(key);
    return key;
}

bool ReadProtectedText(const std::string& path, std::string& plaintext)
{
    const std::string blob = ReadAll(path);
    if (blob.empty())
        return false;

    DATA_BLOB input{};
    input.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(blob.data()));
    input.cbData = static_cast<DWORD>(blob.size());
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, 0, &output))
        return false;

    plaintext.assign(reinterpret_cast<char*>(output.pbData), output.cbData);
    if (output.pbData)
        LocalFree(output.pbData);
    return !plaintext.empty();
}

void Trim(std::string& value)
{
    const auto notSpace = [](unsigned char c) { return !std::isspace(c); };
    value.erase(value.begin(), std::find_if(value.begin(), value.end(), notSpace));
    value.erase(std::find_if(value.rbegin(), value.rend(), notSpace).base(), value.end());
}

std::string Sha256Hex(const std::string& input)
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    DWORD hashLength = 0;
    DWORD done = 0;

    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0)
        return {};

    std::string result;
    if (BCryptGetProperty(algorithm, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hashLength),
                          sizeof(hashLength), &done, 0) == 0 &&
        hashLength == 32 && BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0)
    {
        if (BCryptHashData(hash, reinterpret_cast<PUCHAR>(const_cast<char*>(input.data())),
                           static_cast<ULONG>(input.size()), 0) == 0)
        {
            std::array<unsigned char, 32> digest{};
            if (BCryptFinishHash(hash, digest.data(), hashLength, 0) == 0)
            {
                static constexpr char kHex[] = "0123456789abcdef";
                result.reserve(64);
                for (unsigned char byte : digest)
                {
                    result.push_back(kHex[(byte >> 4) & 0xF]);
                    result.push_back(kHex[byte & 0xF]);
                }
            }
        }
        BCryptDestroyHash(hash);
    }

    BCryptCloseAlgorithmProvider(algorithm, 0);
    return result;
}

bool ReadCache(const std::string& path, CacheEntry& entry)
{
    std::string text;
    // DPAPI failure intentionally rejects the old plaintext cache format.
    if (!ReadProtectedText(path, text))
        return false;

    nlohmann::json json = nlohmann::json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object())
        return false;

    entry.key = json.value("key", std::string{});
    entry.device = json.value("device", std::string{});
    entry.expires = json.value("expires", 0LL);
    entry.checked = json.value("checked", 0LL);
    return !entry.key.empty();
}

void WriteCache(const std::string& path, const CacheEntry& entry)
{
    nlohmann::json json{
        {"key", entry.key},
        {"device", entry.device},
        {"expires", entry.expires},
        {"checked", entry.checked},
    };
    const std::string plaintext = json.dump();
    DATA_BLOB input{};
    input.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(plaintext.data()));
    input.cbData = static_cast<DWORD>(plaintext.size());
    DATA_BLOB output{};
    if (!CryptProtectData(&input, nullptr, nullptr, nullptr, nullptr, 0, &output))
        return;

    const std::string temporary = path + ".tmp";
    std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
    if (stream)
    {
        stream.write(reinterpret_cast<const char*>(output.pbData), output.cbData);
        stream.close();
        MoveFileExA(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    }
    else
    {
        DeleteFileA(temporary.c_str());
    }

    if (output.pbData)
        LocalFree(output.pbData);
}

void DeleteCache(const std::string& path)
{
    DeleteFileA(path.c_str());
}

bool WithinOfflineWindow(const CacheEntry& entry, long long now)
{
    return entry.checked > 0 && entry.checked <= now && now - entry.checked <= kOfflineWindowMs;
}

bool IsTerminalReason(const std::string& reason)
{
    return reason == "revoked" || reason == "expired" || reason == "service_disabled";
}
} // namespace

bool Check(std::string& reason)
{
    // Kept out of the plain string table on purpose.
    const std::string endpoint = XORSTR("https://athaya.alwaysdata.net/astolfo/v1/license");
    const std::string projectId = XORSTR("astolfo-xs");

    const std::string root = RootFolder();
    if (root.empty())
    {
        reason = "LOCALAPPDATA is unavailable";
        return false;
    }

#if defined(ASTOLFO_DEV)
    const std::string devFlag = root + XORSTR("\\dev.flag");
    if (Exists(devFlag))
    {
        reason = "developer mode (dev.flag)";
        return true;
    }
#endif

    const std::string keyPath = root + XORSTR("\\license.bin");
    std::string key = ReadProtectedKey(keyPath);
    if (key.empty())
    {
        reason = "license key is missing";
        return false;
    }

    const std::string device = module::core::environment::c_http::get_hwid();
    const std::string keyHash = Sha256Hex(key);
    const long long now = NowMs();

    CacheEntry cached{};
    const std::string cachePath = root + XORSTR("\\license.cache");
    const bool haveCache =
        ReadCache(cachePath, cached) && cached.key == keyHash && cached.device == device && cached.expires > now;
    const bool offlineCache = haveCache && WithinOfflineWindow(cached, now);

    if (haveCache && now - cached.checked < kFreshMs)
    {
        reason = "cached license, valid until " + std::to_string(cached.expires);
        return true;
    }

    nlohmann::json request{
        {"project", projectId},
        {"key", key},
        {"client_version", kClientVersion},
        {"device_id", device},
    };

    cpr::Response response = cpr::Post(
        cpr::Url{endpoint},
        cpr::Header{{"Content-Type", "application/json"}, {"User-Agent", "Astolfo/1.0"}},
        cpr::Body{request.dump()},
        cpr::Timeout{8000});

    if (response.status_code == 0)
    {
        if (offlineCache)
        {
            reason = "license server unreachable, cached license until " + std::to_string(cached.expires);
            return true;
        }
        reason = "license server unreachable and offline license window expired";
        return false;
    }

    nlohmann::json answer = nlohmann::json::parse(response.text, nullptr, false);
    if (answer.is_discarded() || !answer.is_object())
    {
        reason = "license server returned invalid JSON";
        return false;
    }

    const bool active = answer.value("active", false);
    const std::string why = answer.value("reason", std::string("invalid"));
    const std::string project = answer.value("project", std::string{});
    const long long expires = answer.value("expires", 0LL);

    if (!active)
    {
        if (IsTerminalReason(why))
            DeleteCache(cachePath);
        reason = "license denied: " + why;
        return false;
    }
    if (!project.empty() && project != projectId)
    {
        DeleteCache(cachePath);
        reason = "license belongs to project " + project;
        return false;
    }
    if (expires <= now)
    {
        DeleteCache(cachePath);
        reason = "license expired";
        return false;
    }

    WriteCache(cachePath, CacheEntry{keyHash, device, expires, now});
    reason = "license ok, valid until " + std::to_string(expires);
    return true;
}
} // namespace License
