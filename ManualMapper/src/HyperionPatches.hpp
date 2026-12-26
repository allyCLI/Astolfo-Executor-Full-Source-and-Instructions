#pragma once

// Hyperion patch tables for RobloxPlayerBeta.dll.
//
// Supported builds are selected by the SHA-256 of the module file on disk, so
// a table of RVAs is never applied to a build it was not verified against.
//
//   43c2aca1168645f1 / 0.751.0.7511594
//       SHA-256 68a5c74a0b2e03bf1f09b399d6cb5bfc328833914f49e8f187785e409002f37e
//       69 sites, original dumper_rs union.
//
//   c1f9d027352b4852 / 0.751.0.7511602
//       SHA-256 2d7dd9c99670a10115f4b6d8a24c2c1adcc4e90b73c8c83752d85583bb1bab74
//       55 of 69 sites are verified for this build (14 old->new pairings are
//       still unresolved: 10 non-giant branches/syscall and 4 giant sites:
//       1 leaf check and 3 switches). The missing sites are NOT silently
//       patched with stale RVAs; verify_image and apply_remote report the
//       smaller verified count for this build.

#include <windows.h>
#include <bcrypt.h>
#include <psapi.h>
#pragma comment(lib, "bcrypt.lib")

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace hyperion_patches
{

constexpr const char* kOldBuildSha256 =
    "68a5c74a0b2e03bf1f09b399d6cb5bfc328833914f49e8f187785e409002f37e";
constexpr const char* kNewBuildSha256 =
    "2d7dd9c99670a10115f4b6d8a24c2c1adcc4e90b73c8c83752d85583bb1bab74";

struct Site
{
    uint32_t rva;
    uint8_t length;
    uint8_t original[6];
    uint8_t replacement[6];
};

// 43c2aca1168645f1: 69 sites.
inline constexpr Site kSitesOld[] = {
    {0x00028A51u, 1, {0x74}, {0xEB}},
    {0x000433C0u, 1, {0x55}, {0xC3}},
    {0x0016831Eu, 1, {0x74}, {0xEB}},
    {0x001AC65Eu, 1, {0x74}, {0xEB}},
    {0x001CDA12u, 1, {0x74}, {0xEB}},
    {0x0021B97Cu, 1, {0x74}, {0xEB}},
    {0x00245407u, 1, {0x74}, {0xEB}},
    {0x00718AD1u, 2, {0x0F,0x84}, {0x90,0xE9}},
    {0x007586BFu, 1, {0x74}, {0xEB}},
    {0x0079E4F0u, 3, {0x49,0xBB,0xFF}, {0xFF,0xE0,0xC3}},
    {0x00853D9Cu, 1, {0x74}, {0xEB}},
    {0x008D2924u, 1, {0x74}, {0xEB}},
    {0x008D682Bu, 1, {0x74}, {0xEB}},
    {0x008DF820u, 1, {0x74}, {0xEB}},
    {0x008F9A78u, 5, {0x48,0x83,0x78,0x10,0x00}, {0x48,0x85,0xE4,0x90,0x90}},
    {0x00930EC0u, 2, {0x0F,0x83}, {0x90,0xE9}},
    {0x009B1901u, 2, {0x0F,0x05}, {0x31,0xC0}},
    {0x00A0E35Bu, 1, {0x74}, {0xEB}},
    {0x00A505A0u, 1, {0x74}, {0xEB}},
    {0x00A5182Cu, 1, {0x74}, {0xEB}},
    {0x00A52AA4u, 1, {0x74}, {0xEB}},
    {0x00A53B6Bu, 1, {0x74}, {0xEB}},
    {0x00A55DD3u, 1, {0x74}, {0xEB}},
    {0x00A58022u, 1, {0x74}, {0xEB}},
    {0x00A5926Eu, 1, {0x74}, {0xEB}},
    {0x00A5C2FAu, 1, {0x74}, {0xEB}},
    {0x00A5CBDEu, 1, {0x74}, {0xEB}},
    {0x00A5D5E6u, 6, {0x0F,0x85,0xC5,0xED,0x0B,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00A5DD66u, 1, {0x74}, {0xEB}},
    {0x00A5EA3Eu, 6, {0x0F,0x85,0xB7,0xD9,0x0B,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00A6DF92u, 6, {0x0F,0x85,0xFE,0xDF,0x0A,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00A6F299u, 1, {0x74}, {0xEB}},
    {0x00A6FD82u, 6, {0x0F,0x85,0xA5,0xC2,0x0A,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00A70398u, 1, {0x74}, {0xEB}},
    {0x00A708AFu, 1, {0x74}, {0xEB}},
    {0x00A71BA2u, 1, {0x74}, {0xEB}},
    {0x00A723FCu, 6, {0x0F,0x85,0x4F,0xA0,0x0A,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00A72D2Du, 1, {0x74}, {0xEB}},
    {0x00A7352Fu, 1, {0x74}, {0xEB}},
    {0x00A77786u, 6, {0x0F,0x85,0x22,0x4E,0x0A,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00A93627u, 6, {0x0F,0x85,0x0C,0x90,0x08,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00A9A53Fu, 1, {0x74}, {0xEB}},
    {0x00AB424Du, 1, {0x74}, {0xEB}},
    {0x00AC2EB3u, 2, {0x74,0x04}, {0xEB,0x04}},
    {0x00AC2FD4u, 2, {0xFF,0xD2}, {0xB2,0x01}},
    {0x00AC31CAu, 2, {0x74,0x04}, {0xEB,0x04}},
    {0x00ADF2FFu, 6, {0x0F,0x85,0xA8,0xD6,0x03,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00AE4867u, 6, {0x0F,0x85,0xDE,0x81,0x03,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00AEB65Eu, 1, {0x74}, {0xEB}},
    {0x00AEDB06u, 6, {0x0F,0x85,0xA3,0xED,0x02,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00B1C060u, 1, {0x74}, {0xEB}},
    {0x00B1E043u, 6, {0x0F,0x85,0x2F,0xEC,0x00,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00B35904u, 1, {0x74}, {0xEB}},
    {0x00B741D0u, 1, {0x74}, {0xEB}},
    {0x00B813D5u, 6, {0x0F,0x85,0xB5,0x1C,0x00,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00BA9B27u, 1, {0x74}, {0xEB}},
    {0x00BB5DD4u, 2, {0x0F,0x84}, {0x90,0xE9}},
    {0x00BE9979u, 6, {0x0F,0x85,0xC5,0x00,0x00,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00BEA26Au, 6, {0x0F,0x85,0x9E,0x00,0x00,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00BEAB8Du, 6, {0x0F,0x85,0xF8,0x00,0x00,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00BEB906u, 6, {0x0F,0x85,0xBB,0x00,0x00,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}},
    {0x00CC5D09u, 1, {0x74}, {0xEB}},
    {0x00CF2343u, 1, {0x74}, {0xEB}},
    {0x00DA10FAu, 2, {0x0F,0x05}, {0x31,0xC0}},
    {0x00DFD780u, 1, {0x55}, {0xC3}},
    {0x00EC4EF0u, 1, {0x55}, {0xC3}},
    {0x00EF78C9u, 1, {0x74}, {0xEB}},
    {0x00F14AE4u, 2, {0x0F,0x05}, {0x31,0xC0}},
    {0x00F18463u, 1, {0x74}, {0xEB}},
};

// c1f9d027352b4852: 55 verified sites.
inline constexpr Site kSitesNew[] = {
    {0x002CF3B0u, 3, {0x49,0xBB,0xFF}, {0xFF,0xE0,0xC3}}, // old 0x79E4F0
    {0x00468386u, 1, {0x74}, {0xEB}}, // old 0xA0E35B
    {0x00485D05u, 1, {0x74}, {0xEB}}, // old 0x28A51
    {0x004AC4EEu, 1, {0x74}, {0xEB}}, // old 0x7586BF
    {0x0052CD00u, 1, {0x55}, {0xC3}}, // old 0xEC4EF0
    {0x00597902u, 1, {0x74}, {0xEB}}, // old 0xF18463
    {0x00612412u, 5, {0x49,0x83,0x7A,0x10,0x00}, {0x48,0x85,0xE4,0x90,0x90}}, // old 0x8F9A78
    {0x00643F36u, 2, {0x0F,0x05}, {0x31,0xC0}}, // old 0x9B1901
    {0x00653A9Fu, 2, {0x0F,0x83}, {0x90,0xE9}}, // old 0x930EC0
    {0x00AC1B9Bu, 1, {0x74}, {0xEB}}, // giant short
    {0x00AC28C6u, 1, {0x74}, {0xEB}}, // giant leaf
    {0x00AC3867u, 1, {0x74}, {0xEB}}, // giant short
    {0x00AC457Cu, 1, {0x74}, {0xEB}}, // giant short
    {0x00AC59F7u, 1, {0x74}, {0xEB}}, // giant short
    {0x00AC61D0u, 1, {0x74}, {0xEB}}, // giant short
    {0x00AC6F4Du, 1, {0x74}, {0xEB}}, // giant leaf
    {0x00AC7E05u, 1, {0x74}, {0xEB}}, // giant short
    {0x00AC8593u, 1, {0x74}, {0xEB}}, // giant leaf
    {0x00AC9292u, 1, {0x74}, {0xEB}}, // giant short
    {0x00AC9785u, 1, {0x74}, {0xEB}}, // giant short
    {0x00ACBBEBu, 1, {0x74}, {0xEB}}, // giant short
    {0x00ACCECBu, 1, {0x74}, {0xEB}}, // giant short
    {0x00ACD612u, 1, {0x74}, {0xEB}}, // giant short
    {0x00ACE1E4u, 6, {0x0F,0x85,0x96,0xB9,0x12,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00ACFC8Au, 1, {0x74}, {0xEB}}, // giant short
    {0x00AD073Eu, 6, {0x0F,0x85,0x03,0xA5,0x12,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00ADB12Au, 6, {0x0F,0x85,0xFD,0xEA,0x11,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00AF33DEu, 6, {0x0F,0x85,0xF2,0x68,0x10,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00AF8575u, 1, {0x74}, {0xEB}}, // giant short
    {0x00AFCDCDu, 1, {0x74}, {0xEB}}, // giant short
    {0x00AFD77Du, 6, {0x0F,0x85,0x5D,0xC6,0x0F,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00B00325u, 6, {0x0F,0x85,0x72,0x93,0x0E,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00B01C11u, 6, {0x0F,0x85,0xFF,0x7B,0x0E,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00B1696Du, 1, {0x74}, {0xEB}}, // giant short
    {0x00B16A18u, 2, {0xFF,0xD1}, {0xB2,0x01}}, // old 0xAC2FD4 call reg
    {0x00B16E4Au, 1, {0x74}, {0xEB}}, // giant short
    {0x00B461F7u, 1, {0x74}, {0xEB}}, // giant short
    {0x00B5CB1Eu, 1, {0x74}, {0xEB}}, // giant short
    {0x00B78121u, 6, {0x0F,0x85,0xB3,0xA8,0x00,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant switch
    {0x00B83F66u, 1, {0x74}, {0xEB}}, // giant short
    {0x00B85C2Fu, 6, {0x0F,0x85,0x9E,0x4A,0x07,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00B91FDAu, 1, {0x74}, {0xEB}}, // giant short
    {0x00BB7686u, 1, {0x74}, {0xEB}}, // giant short
    {0x00BB8F9Eu, 6, {0x0F,0x85,0x08,0x18,0x04,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00BD8917u, 6, {0x0F,0x85,0x36,0x1F,0x02,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00C00F83u, 6, {0x0F,0x85,0xD0,0x61,0x02,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00C04306u, 2, {0x0F,0x05}, {0x31,0xC0}}, // old 0xF14AE4
    {0x00C07640u, 2, {0x0F,0x84}, {0x90,0xE9}}, // old 0xBB5DD4 remap
    {0x00C076FEu, 6, {0x0F,0x85,0x2A,0x04,0x00,0x00}, {0x90,0x90,0x90,0x90,0x90,0x90}}, // giant anti-tamper
    {0x00CF89B0u, 1, {0x55}, {0xC3}}, // old 0xDFD780
    {0x00D17500u, 1, {0x55}, {0xC3}}, // old 0x433C0
    {0x00F07961u, 2, {0x0F,0x84}, {0x90,0xE9}}, // old 0x718AD1
    {0x00FD0F0Du, 1, {0x75}, {0xEB}}, // old 0xCC5D09
    {0x0102A26Bu, 1, {0x74}, {0xEB}}, // old 0x853D9C
    {0x010406EDu, 1, {0x74}, {0xEB}}, // old 0xCF2343
};

inline constexpr size_t kOldSiteCount = sizeof(kSitesOld) / sizeof(kSitesOld[0]);
inline constexpr size_t kNewSiteCount = sizeof(kSitesNew) / sizeof(kSitesNew[0]);

struct TableSelection
{
    const Site* sites = nullptr;
    size_t count = 0;
    size_t expected = 0;
    const char* build = "unsupported";
    bool supported = false;
    bool partial() const { return supported && count < expected; }
};

inline TableSelection select_table(const std::string& sha256_hex)
{
    TableSelection selection;
    if (_stricmp(sha256_hex.c_str(), kOldBuildSha256) == 0)
    {
        selection.sites = kSitesOld;
        selection.count = kOldSiteCount;
        selection.expected = kOldSiteCount;
        selection.build = "43c2aca1168645f1 (0.751.0.7511594)";
        selection.supported = true;
    }
    else if (_stricmp(sha256_hex.c_str(), kNewBuildSha256) == 0)
    {
        selection.sites = kSitesNew;
        selection.count = kNewSiteCount;
        selection.expected = 69;
        selection.build = "c1f9d027352b4852 (0.751.0.7511602)";
        selection.supported = true;
    }
    return selection;
}

inline std::string bytes_hex(const uint8_t* data, size_t length)
{
    static const char* digits = "0123456789ABCDEF";
    std::string text;
    for (size_t i = 0; i < length; ++i)
    {
        if (i)
            text += ' ';
        text += digits[data[i] >> 4];
        text += digits[data[i] & 0xF];
    }
    return text;
}

inline bool sha256_file(const std::string& path, std::string& out_hex)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;

    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::vector<BYTE> hash_object;
    bool ok = false;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) == 0)
    {
        DWORD object_size = 0, hash_size = 0, received = 0;
        if (BCryptGetProperty(alg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&object_size),
                              sizeof(object_size), &received, 0) == 0 &&
            BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, reinterpret_cast<PUCHAR>(&hash_size),
                              sizeof(hash_size), &received, 0) == 0)
        {
            hash_object.resize(object_size);
            if (BCryptCreateHash(alg, &hash, hash_object.data(), object_size, nullptr, 0, 0) == 0)
            {
                std::vector<char> buffer(64 * 1024);
                bool read_ok = true;
                while (file)
                {
                    file.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                    std::streamsize got = file.gcount();
                    if (got > 0 &&
                        BCryptHashData(hash, reinterpret_cast<PUCHAR>(buffer.data()),
                                       static_cast<ULONG>(got), 0) != 0)
                    {
                        read_ok = false;
                        break;
                    }
                }
                std::vector<BYTE> digest(hash_size);
                if (read_ok && BCryptFinishHash(hash, digest.data(), hash_size, 0) == 0)
                {
                    static const char* digits = "0123456789abcdef";
                    out_hex.clear();
                    out_hex.reserve(hash_size * 2);
                    for (BYTE value : digest)
                    {
                        out_hex += digits[value >> 4];
                        out_hex += digits[value & 0xF];
                    }
                    ok = true;
                }
            }
        }
    }
    if (hash)
        BCryptDestroyHash(hash);
    if (alg)
        BCryptCloseAlgorithmProvider(alg, 0);
    return ok;
}

struct Report
{
    int total = 0;
    int applied = 0;
    int already = 0;
    int skipped = 0;
    int read_fail = 0;
    int mismatch = 0;
    int write_fail = 0;
    std::string skipped_sites;
    std::string mismatch_sites;

    bool ok() const { return skipped == 0; }

    std::string summary() const
    {
        char head[256]{};
        std::snprintf(head, sizeof(head),
                      "hyperion patches: total=%d applied=%d already=%d skipped=%d "
                      "(read=%d mismatch=%d write=%d)",
                      total, applied, already, skipped, read_fail, mismatch, write_fail);
        std::string text(head);
        if (!skipped_sites.empty())
            text += " skipped_at=" + skipped_sites;
        if (!mismatch_sites.empty())
            text += " mismatch_at=" + mismatch_sites;
        return text;
    }

    void skip(uint32_t rva, const char* reason)
    {
        ++skipped;
        if (reason && std::strcmp(reason, "read") == 0)
            ++read_fail;
        else if (reason && std::strcmp(reason, "mismatch") == 0)
            ++mismatch;
        else
            ++write_fail;
        char item[48]{};
        std::snprintf(item, sizeof(item), "%s0x%X:%s", skipped_sites.empty() ? "" : ",",
                      rva, reason ? reason : "unknown");
        if (skipped_sites.size() + std::strlen(item) < 2048)
            skipped_sites += item;
    }
};

inline const char* protection_name(DWORD protect)
{
    switch (protect & 0xFF)
    {
    case PAGE_NOACCESS: return "NOACCESS";
    case PAGE_READONLY: return "READONLY";
    case PAGE_READWRITE: return "READWRITE";
    case PAGE_WRITECOPY: return "WRITECOPY";
    case PAGE_EXECUTE: return "EXECUTE";
    case PAGE_EXECUTE_READ: return "EXECUTE_READ";
    case PAGE_EXECUTE_READWRITE: return "EXECUTE_READWRITE";
    case PAGE_EXECUTE_WRITECOPY: return "EXECUTE_WRITECOPY";
    default: return "OTHER";
    }
}

// Writes one site and logs every step and every GetLastError. Pages that are
// already writable (READWRITE / WRITECOPY / EXECUTE_READWRITE /
// EXECUTE_WRITECOPY) are written directly; read-only pages are switched to a
// copy-on-write protection first because Hyperion maps its image from a
// read-only file-backed view, and only then to RW/RWX if copy-on-write is
// refused. The original page protection is restored after the write.
inline bool write_remote_site(HANDLE process, uintptr_t address, const Site& site, const char*& why)
{
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQueryEx(process, reinterpret_cast<LPCVOID>(address), &info, sizeof(info)))
    {
        const DWORD err = GetLastError();
        std::fprintf(stderr,
                     "patch 0x%08X: VirtualQueryEx(%p) failed lasterror=%lu\n",
                     site.rva, reinterpret_cast<void*>(address), err);
        why = "query";
        return false;
    }

    std::fprintf(stderr,
                 "patch 0x%08X: addr=%p len=%u original=[%s] replacement=[%s] "
                 "query=%p base=%p region=%llu alloc=%lu state=0x%lX protect=0x%lX(%s)\n",
                 site.rva, reinterpret_cast<void*>(address), site.length,
                 bytes_hex(site.original, site.length).c_str(),
                 bytes_hex(site.replacement, site.length).c_str(),
                 info.BaseAddress, reinterpret_cast<void*>(address),
                 static_cast<unsigned long long>(info.RegionSize),
                 static_cast<unsigned long>(info.AllocationProtect),
                 static_cast<unsigned long>(info.State),
                 static_cast<unsigned long>(info.Protect),
                 protection_name(info.Protect));

    if (info.State != MEM_COMMIT ||
        (info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0)
    {
        std::fprintf(stderr,
                     "patch 0x%08X: rejected state=0x%lX protect=0x%lX\n",
                     site.rva, static_cast<unsigned long>(info.State),
                     static_cast<unsigned long>(info.Protect));
        why = "protect";
        return false;
    }

    const DWORD base_protect = info.Protect & 0xFF;
    const bool already_writable =
        base_protect == PAGE_READWRITE || base_protect == PAGE_WRITECOPY ||
        base_protect == PAGE_EXECUTE_READWRITE || base_protect == PAGE_EXECUTE_WRITECOPY;
    const bool executable =
        base_protect == PAGE_EXECUTE || base_protect == PAGE_EXECUTE_READ ||
        base_protect == PAGE_EXECUTE_READWRITE || base_protect == PAGE_EXECUTE_WRITECOPY;

    DWORD old_protect = 0;
    bool restore_protect = false;
    DWORD desired_protect = 0;
    if (!already_writable)
    {
        desired_protect = executable ? PAGE_EXECUTE_WRITECOPY : PAGE_WRITECOPY;
        if (VirtualProtectEx(process, reinterpret_cast<LPVOID>(address), site.length,
                             desired_protect, &old_protect))
        {
            restore_protect = true;
            std::fprintf(stderr,
                         "patch 0x%08X: VirtualProtectEx desired=0x%lX(%s) ok old=0x%lX(%s)\n",
                         site.rva, static_cast<unsigned long>(desired_protect),
                         protection_name(desired_protect), static_cast<unsigned long>(old_protect),
                         protection_name(old_protect));
        }
        else
        {
            const DWORD first_error = GetLastError();
            desired_protect = executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE;
            if (VirtualProtectEx(process, reinterpret_cast<LPVOID>(address), site.length,
                                 desired_protect, &old_protect))
            {
                restore_protect = true;
                std::fprintf(stderr,
                             "patch 0x%08X: copy protect failed lasterror=%lu; "
                             "VirtualProtectEx desired=0x%lX(%s) ok old=0x%lX(%s)\n",
                             site.rva, first_error, static_cast<unsigned long>(desired_protect),
                             protection_name(desired_protect), static_cast<unsigned long>(old_protect),
                             protection_name(old_protect));
            }
            else
            {
                const DWORD second_error = GetLastError();
                std::fprintf(stderr,
                             "patch 0x%08X: unprotect failed copy_lasterror=%lu direct_lasterror=%lu "
                             "old_protect=0x%lX\n",
                             site.rva, first_error, second_error,
                             static_cast<unsigned long>(info.Protect));
                why = "unprotect";
                return false;
            }
        }
    }
    else
    {
        std::fprintf(stderr, "patch 0x%08X: page already writable protect=0x%lX(%s), no unprotect\n",
                     site.rva, static_cast<unsigned long>(info.Protect),
                     protection_name(info.Protect));
    }

    SIZE_T written = 0;
    const BOOL write_ok = WriteProcessMemory(process, reinterpret_cast<LPVOID>(address),
                                             site.replacement, site.length, &written);
    const DWORD write_error = write_ok ? 0 : GetLastError();
    std::fprintf(stderr,
                 "patch 0x%08X: WriteProcessMemory ok=%d written=%llu/%u lasterror=%lu\n",
                 site.rva, write_ok ? 1 : 0, static_cast<unsigned long long>(written),
                 site.length, write_error);

    if (restore_protect)
    {
        DWORD ignored = 0;
        if (!VirtualProtectEx(process, reinterpret_cast<LPVOID>(address), site.length,
                              old_protect, &ignored))
        {
            std::fprintf(stderr,
                         "patch 0x%08X: restore VirtualProtectEx(old=0x%lX) failed lasterror=%lu\n",
                         site.rva, static_cast<unsigned long>(old_protect), GetLastError());
        }
        else
        {
            std::fprintf(stderr, "patch 0x%08X: restored protect=0x%lX(%s)\n",
                         site.rva, static_cast<unsigned long>(old_protect),
                         protection_name(old_protect));
        }
    }

    if (!FlushInstructionCache(process, reinterpret_cast<LPCVOID>(address), site.length))
    {
        std::fprintf(stderr, "patch 0x%08X: FlushInstructionCache failed lasterror=%lu\n",
                     site.rva, GetLastError());
    }

    if (!write_ok || written != site.length)
    {
        why = "write";
        return false;
    }

    uint8_t readback[6]{};
    SIZE_T read = 0;
    const BOOL read_ok = ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address),
                                           readback, site.length, &read);
    const DWORD read_error = read_ok ? 0 : GetLastError();
    if (!read_ok || read != site.length ||
        std::memcmp(readback, site.replacement, site.length) != 0)
    {
        std::fprintf(stderr,
                     "patch 0x%08X: verify failed read_ok=%d read=%llu lasterror=%lu "
                     "readback=[%s]\n",
                     site.rva, read_ok ? 1 : 0, static_cast<unsigned long long>(read),
                     read_error, bytes_hex(readback, site.length).c_str());
        why = "verify";
        return false;
    }
    std::fprintf(stderr, "patch 0x%08X: verified readback=[%s]\n", site.rva,
                 bytes_hex(readback, site.length).c_str());
    return true;
}

inline Report apply_remote(HANDLE process, uintptr_t module_base, const Site* sites, size_t count)
{
    Report report;
    report.total = static_cast<int>(count);
    if (!process || module_base == 0 || !sites)
    {
        for (size_t i = 0; i < count; ++i)
            report.skip(sites[i].rva, "no-process");
        return report;
    }

    std::printf("hyperion target: module_base=0x%p sites=%zu\n",
                reinterpret_cast<void*>(module_base), count);
    for (size_t i = 0; i < count; ++i)
    {
        const Site& site = sites[i];
        const uintptr_t address = module_base + static_cast<uintptr_t>(site.rva);
        uint8_t current[6]{};
        SIZE_T got = 0;
        if (!ReadProcessMemory(process, reinterpret_cast<LPCVOID>(address), current, site.length, &got) ||
            got != site.length)
        {
            std::fprintf(stderr,
                         "patch 0x%08X: ReadProcessMemory(%p) failed lasterror=%lu got=%llu\n",
                         site.rva, reinterpret_cast<void*>(address), GetLastError(),
                         static_cast<unsigned long long>(got));
            report.skip(site.rva, "read");
            continue;
        }
        if (std::memcmp(current, site.replacement, site.length) == 0)
        {
            std::fprintf(stderr, "patch 0x%08X: already patched\n", site.rva);
            ++report.already;
            continue;
        }
        if (std::memcmp(current, site.original, site.length) != 0)
        {
            std::fprintf(stderr,
                         "patch 0x%08X: mismatch actual=[%s] expected=[%s]\n",
                         site.rva, bytes_hex(current, site.length).c_str(),
                         bytes_hex(site.original, site.length).c_str());
            report.skip(site.rva, "mismatch");
            char item[48]{};
            std::snprintf(item, sizeof(item), "%s0x%X",
                          report.mismatch_sites.empty() ? "" : ",", site.rva);
            if (report.mismatch_sites.size() + std::strlen(item) < 1024)
                report.mismatch_sites += item;
            continue;
        }
        const char* why = nullptr;
        if (!write_remote_site(process, address, site, why))
        {
            std::fprintf(stderr, "patch 0x%08X: write_remote_site failed reason=%s\n",
                         site.rva, why ? why : "unknown");
            report.skip(site.rva, why);
            continue;
        }
        ++report.applied;
    }
    return report;
}

// Read-only verification of a PE image on disk. Translates each RVA through
// the section table and checks that it carries the pristine original bytes or
// the replacement bytes. No process is opened and no bytes are written.
inline Report verify_image(const std::string& path, const Site* sites, size_t count)
{
    Report report;
    report.total = static_cast<int>(count);
    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        std::fprintf(stderr, "verify: cannot open %s\n", path.c_str());
        for (size_t i = 0; i < count; ++i)
            report.skip(sites[i].rva, "read");
        return report;
    }
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(file)),
                              std::istreambuf_iterator<char>());
    if (data.size() < sizeof(IMAGE_DOS_HEADER))
    {
        std::fprintf(stderr, "verify: file too small (%zu bytes)\n", data.size());
        for (size_t i = 0; i < count; ++i)
            report.skip(sites[i].rva, "read");
        return report;
    }
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(data.data());
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew <= 0 ||
        static_cast<size_t>(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > data.size())
    {
        std::fprintf(stderr, "verify: invalid PE header in %s\n", path.c_str());
        for (size_t i = 0; i < count; ++i)
            report.skip(sites[i].rva, "read");
        return report;
    }
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(data.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE)
    {
        std::fprintf(stderr, "verify: invalid NT signature in %s\n", path.c_str());
        for (size_t i = 0; i < count; ++i)
            report.skip(sites[i].rva, "read");
        return report;
    }
    const IMAGE_SECTION_HEADER* sections = IMAGE_FIRST_SECTION(nt);
    for (size_t i = 0; i < count; ++i)
    {
        const Site& site = sites[i];
        DWORD offset = 0;
        bool mapped = false;
        for (WORD s = 0; s < nt->FileHeader.NumberOfSections; ++s)
        {
            const IMAGE_SECTION_HEADER& sec = sections[s];
            const DWORD span = sec.Misc.VirtualSize > sec.SizeOfRawData
                ? sec.Misc.VirtualSize : sec.SizeOfRawData;
            if (site.rva >= sec.VirtualAddress && site.rva < sec.VirtualAddress + span)
            {
                offset = sec.PointerToRawData + (site.rva - sec.VirtualAddress);
                mapped = true;
                break;
            }
        }
        if (!mapped || static_cast<size_t>(offset) + site.length > data.size())
        {
            std::fprintf(stderr, "verify 0x%08X: RVA not mapped in file\n", site.rva);
            report.skip(site.rva, "read");
            continue;
        }
        const uint8_t* actual = data.data() + offset;
        if (std::memcmp(actual, site.replacement, site.length) == 0)
        {
            ++report.already;
            continue;
        }
        if (std::memcmp(actual, site.original, site.length) != 0)
        {
            std::fprintf(stderr,
                         "verify 0x%08X: mismatch actual=[%s] expected=[%s]\n",
                         site.rva, bytes_hex(actual, site.length).c_str(),
                         bytes_hex(site.original, site.length).c_str());
            report.skip(site.rva, "mismatch");
            char item[48]{};
            std::snprintf(item, sizeof(item), "%s0x%X", report.mismatch_sites.empty() ? "" : ",",
                          site.rva);
            if (report.mismatch_sites.size() + std::strlen(item) < 1024)
                report.mismatch_sites += item;
            continue;
        }
        ++report.applied;
    }
    return report;
}

} // namespace hyperion_patches
