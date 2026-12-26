#include <iostream>
#include <vector>
#include <algorithm>
#include <filesystem>
#include "Memory/Memory.hpp"
#include "Mapper/Mapper.hpp"
#include "Defs.hpp"
#include "HyperionPatches.hpp"
#include "PoolParty/PoolParty.hpp"
#include <psapi.h>

typedef LONG(NTAPI* NtCreateSection_t)(PHANDLE, ACCESS_MASK, PVOID, PLARGE_INTEGER, ULONG, ULONG, HANDLE);
typedef LONG(NTAPI* NtMapViewOfSection_t)(HANDLE, HANDLE, PVOID*, ULONG_PTR, SIZE_T, PLARGE_INTEGER, PSIZE_T, DWORD, ULONG, ULONG);

struct ImageMapInfo {
    uint64_t imageBase = 0;
    uint32_t sizeOfImage = 0;
    uint32_t entryRva = 0;
    uint32_t excRva = 0, excSize = 0;
    uint32_t impRva = 0, impSize = 0;
    uint32_t tlsRva = 0, tlsSize = 0;
    uint32_t iatRva = 0, iatSize = 0;
};

static bool ReadImageMapInfo(const std::string& path, ImageMapInfo& info) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    IMAGE_DOS_HEADER dos{};
    if (!f.read(reinterpret_cast<char*>(&dos), sizeof(dos)) || dos.e_magic != IMAGE_DOS_SIGNATURE) return false;
    IMAGE_NT_HEADERS64 nt{};
    f.seekg(dos.e_lfanew);
    if (!f.read(reinterpret_cast<char*>(&nt), sizeof(nt)) || nt.Signature != IMAGE_NT_SIGNATURE) return false;
    info.imageBase = nt.OptionalHeader.ImageBase;
    info.sizeOfImage = nt.OptionalHeader.SizeOfImage;
    info.entryRva = nt.OptionalHeader.AddressOfEntryPoint;
    const auto& dd = nt.OptionalHeader.DataDirectory;
    info.excRva = dd[IMAGE_DIRECTORY_ENTRY_EXCEPTION].VirtualAddress;
    info.excSize = dd[IMAGE_DIRECTORY_ENTRY_EXCEPTION].Size;
    info.impRva = dd[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    info.impSize = dd[IMAGE_DIRECTORY_ENTRY_IMPORT].Size;
    info.tlsRva = dd[IMAGE_DIRECTORY_ENTRY_TLS].VirtualAddress;
    info.tlsSize = dd[IMAGE_DIRECTORY_ENTRY_TLS].Size;
    info.iatRva = dd[IMAGE_DIRECTORY_ENTRY_IAT].VirtualAddress;
    info.iatSize = dd[IMAGE_DIRECTORY_ENTRY_IAT].Size;
    return true;
}

uintptr_t Hook(uintptr_t a1, uintptr_t a2, uintptr_t a3) {
    auto s = (Shared*)0x100000000;
    if (s->Status == State::Inject) {
        auto d = s->dllSt;
        if (s->ExcSz)
            s->AddTab((PRUNTIME_FUNCTION)((BYTE*)d + s->ExcVA), s->ExcSz / sizeof(RUNTIME_FUNCTION), (DWORD64)d);
        auto i = (PIMAGE_IMPORT_DESCRIPTOR)(d + s->ImpVA);
        auto ie = (PIMAGE_IMPORT_DESCRIPTOR)((uint8_t*)i + s->ImpSz);
        // Every byte here runs as a transplanted blob in the client, so it may
        // only call function pointers from Shared and must stay inline: no CRT,
        // no helper functions. A dependency that cannot be resolved is a hard
        // stop. Skipping it used to map a module with null import slots, and the
        // client died later at a meaningless address.
#define ASTOLFO_MAP_FAIL(dllName, symbolName)                                              \
        do {                                                                               \
            char* _detail = s->Detail;                                                     \
            DWORD _at = 0;                                                                 \
            const DWORD _cap = (DWORD)sizeof(s->Detail) - 1;                               \
            for (const char* _p = (dllName); (_p) && *_p && _at < _cap; ++_p)              \
                _detail[_at++] = *_p;                                                      \
            if ((symbolName) && _at + 3 < _cap) {                                          \
                _detail[_at++] = ' ';                                                      \
                _detail[_at++] = ':';                                                      \
                _detail[_at++] = ' ';                                                      \
                for (const char* _p = (symbolName); *_p && _at < _cap; ++_p)               \
                    _detail[_at++] = *_p;                                                  \
            }                                                                              \
            _detail[_at] = 0;                                                              \
            s->DetailLen = _at;                                                            \
            s->Status = State::Failed;                                                     \
            return 0;                                                                      \
        } while (0)

        while (i < ie && i->Name) {
            const char* importName = (const char*)(d + i->Name);
            HMODULE l = NULL;
            // A copy shipped next to the module wins: app-local deployment of
            // the VC++ runtime only works if it is found before the system one.
            if (s->ModuleDir[0]) {
                char full[MAX_PATH];
                DWORD at = 0;
                for (; s->ModuleDir[at] && at < MAX_PATH - 2; ++at)
                    full[at] = s->ModuleDir[at];
                if (at && full[at - 1] != '\\')
                    full[at++] = '\\';
                for (DWORD k = 0; importName[k] && at < MAX_PATH - 1; ++k)
                    full[at++] = importName[k];
                full[at] = 0;
                l = s->LdrEx ? s->LdrEx(full, NULL, 8) : s->Ldr(full);
            }
            // Then the injector's own folder, which is where the portable
            // payload keeps its runtime copies.
            if (!l && s->RuntimeDir[0]) {
                char full[MAX_PATH];
                DWORD at = 0;
                for (; s->RuntimeDir[at] && at < MAX_PATH - 2; ++at)
                    full[at] = s->RuntimeDir[at];
                if (at && full[at - 1] != '\\')
                    full[at++] = '\\';
                for (DWORD k = 0; importName[k] && at < MAX_PATH - 1; ++k)
                    full[at++] = importName[k];
                full[at] = 0;
                l = s->LdrEx ? s->LdrEx(full, NULL, 8) : s->Ldr(full);
            }
            if (!l)
                l = s->Ldr(importName);
            if (!l)
                ASTOLFO_MAP_FAIL(importName, NULL);

            uintptr_t* t = (uintptr_t*)(d + (i->OriginalFirstThunk ? i->OriginalFirstThunk : i->FirstThunk));
            FARPROC* f = (FARPROC*)(d + i->FirstThunk);
            for (; *t; ++t, ++f) {
                FARPROC resolved = NULL;
                if (IMAGE_SNAP_BY_ORDINAL(*t))
                    resolved = s->Proc(l, MAKEINTRESOURCEA(IMAGE_ORDINAL(*t)));
                else
                    resolved = s->Proc(l, ((IMAGE_IMPORT_BY_NAME*)(d + *t))->Name);
                if (!resolved)
                    ASTOLFO_MAP_FAIL(importName,
                        IMAGE_SNAP_BY_ORDINAL(*t) ? NULL : ((IMAGE_IMPORT_BY_NAME*)(d + *t))->Name);
                *f = resolved;
            }
            ++i;
        }
#undef ASTOLFO_MAP_FAIL

        if (s->Prot) {
            auto dos = (PIMAGE_DOS_HEADER)d;
            auto pe = (PIMAGE_NT_HEADERS)(d + dos->e_lfanew);
            auto sec = IMAGE_FIRST_SECTION(pe);
            for (WORD k = 0; k < pe->FileHeader.NumberOfSections; ++k, ++sec) {
                SIZE_T sectionSize = sec->Misc.VirtualSize;
                if (sectionSize < sec->SizeOfRawData) sectionSize = sec->SizeOfRawData;
                if (!sectionSize) continue;
                sectionSize = (sectionSize + 0xFFF) & ~static_cast<SIZE_T>(0xFFF);

                const bool executable = (sec->Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
                const bool readable = (sec->Characteristics & IMAGE_SCN_MEM_READ) != 0;
                const bool writable = (sec->Characteristics & IMAGE_SCN_MEM_WRITE) != 0;
                DWORD protection = PAGE_NOACCESS;
                if (executable)
                    protection = writable ? PAGE_EXECUTE_READWRITE : (readable ? PAGE_EXECUTE_READ : PAGE_EXECUTE);
                else if (writable)
                    protection = readable ? PAGE_READWRITE : PAGE_WRITECOPY;
                else if (readable)
                    protection = PAGE_READONLY;

                DWORD oldProtection = 0;
                s->Prot((LPVOID)(d + sec->VirtualAddress), sectionSize, protection, &oldProtection);
            }
        }

        if (s->TlsVA && s->TlsSz) {
            auto t = (IMAGE_TLS_DIRECTORY64*)(d + s->TlsVA);
            ULONGLONG rv = t->AddressOfCallBacks;
            if (rv) {
                uintptr_t c = (uintptr_t)rv;
                if (c < d || c >= s->dllEd) c = d + (uintptr_t)rv;
                PIMAGE_TLS_CALLBACK* cl = (PIMAGE_TLS_CALLBACK*)c;
                for (size_t k = 0;; ++k) {
                    if (!cl[k]) break;
                    cl[k]((PVOID)d, DLL_PROCESS_ATTACH, nullptr);
                }
            }
        }
        ((BOOL(__stdcall*)(HMODULE, DWORD, LPVOID))(s->dllEp))((HMODULE)d, DLL_PROCESS_ATTACH, nullptr);

        // Hyperion scans private, non-image memory for PE headers. The image is
        // relocated and every section already has its final protection by now,
        // so the DOS/NT headers only make the mapping discoverable. An image
        // mapped through SEC_IMAGE is backed by the file and keeps its valid
        // headers, so there is nothing to hide.
        if (!s->ImageBacked) {
            auto dosHeader = (PIMAGE_DOS_HEADER)d;
            SIZE_T headerSize = static_cast<SIZE_T>(dosHeader->e_lfanew) + sizeof(IMAGE_NT_HEADERS64);
            if (headerSize < 0x1000)
                headerSize = 0x1000;
            if (s->Prot && headerSize <= 0x1000 * 64) {
                DWORD oldHeaderProtection = 0;
                if (s->Prot((LPVOID)d, headerSize, PAGE_READWRITE, &oldHeaderProtection)) {
                    // Written as a plain byte loop: this code is transplanted into the
                    // target as raw bytes, so it cannot call into the mapper's CRT.
                    volatile unsigned char* headerBytes = (volatile unsigned char*)d;
                    for (SIZE_T i = 0; i < headerSize; ++i)
                        headerBytes[i] = 0;
                    s->Prot((LPVOID)d, headerSize, PAGE_READONLY, &oldHeaderProtection);
                }
            }
        }
        s->Status = State::Done;
    }
    return 0;
}

HANDLE g_hProc = nullptr;
DWORD g_Pid = 0;
extern NTSTATUS g_LastIoCompletionStatus;

// Hyperion treats anonymous, private executable memory as a foreign image and
// terminates the client within a minute or two. A module loaded through the
// normal loader is backed by an image section instead, so the same bytes live
// in memory the anti-cheat already expects to see. This path exists to measure
// that difference without changing the manual-mapping flow above.
static bool LoadLibraryInject(const std::string& dllPath, std::string& outModule) {
    std::cerr << "load: start" << std::endl;
    std::vector<MODULEENTRY32> mods;
    GetMods(g_Pid, { "KERNEL32.dll" }, mods);
    if (mods.empty() || !mods[0].modBaseAddr) return false;
    std::cerr << "load: kernel32=0x" << std::hex << (uintptr_t)mods[0].modBaseAddr << std::dec << std::endl;

    HMODULE localKernel = GetModuleHandleA("kernel32.dll");
    if (!localKernel) return false;
    uintptr_t localLoad = (uintptr_t)GetProcAddress(localKernel, "LoadLibraryW");
    if (!localLoad) return false;
    uintptr_t remoteLoad = (uintptr_t)mods[0].modBaseAddr + (localLoad - (uintptr_t)localKernel);
    uintptr_t remoteGetLastError = (uintptr_t)mods[0].modBaseAddr +
                                   ((uintptr_t)GetProcAddress(localKernel, "GetLastError") - (uintptr_t)localKernel);
    std::cerr << "load: remoteLoadLibraryW=0x" << std::hex << remoteLoad
              << " remoteGetLastError=0x" << remoteGetLastError << std::dec << std::endl;

    std::wstring wide = std::filesystem::absolute(std::filesystem::path(dllPath)).wstring();
    SIZE_T pathBytes = (wide.size() + 1) * sizeof(wchar_t);
    uintptr_t remotePath = Alloc(pathBytes + 32, PAGE_READWRITE);
    if (!remotePath) return false;
    if (!Write(remotePath, wide.c_str(), pathBytes)) return false;
    wchar_t checkPath[260]{};
    Read(remotePath, checkPath, sizeof(checkPath));
    std::wcerr << L"load: path readback=" << checkPath << std::endl;
    uintptr_t remoteStatus = remotePath + pathBytes;
    std::cerr << "load: path at 0x" << std::hex << remotePath << " status at 0x" << remoteStatus
              << std::dec << std::endl;

    std::vector<BYTE> code;
    auto emitMov = [&code](BYTE rex, BYTE opcode, uint64_t value) {
        code.push_back(rex);
        code.push_back(opcode);
        for (int i = 0; i < 8; ++i) code.push_back((BYTE)(value >> (i * 8)));
    };
    emitMov(0x48, 0xB8, remoteLoad);     // mov rax, LoadLibraryW
    emitMov(0x48, 0xB9, remotePath);     // mov rcx, path
    emitMov(0x49, 0xBB, remoteStatus);   // mov r11, status
    const BYTE markStarted[] = {0x49, 0xC7, 0x03, 0x01, 0x00, 0x00, 0x00};  // mov qword [r11], 1
    code.insert(code.end(), markStarted, markStarted + sizeof(markStarted));
    const BYTE preCall[] = {0x48, 0x83, 0xEC, 0x28, 0xFF, 0xD0};  // sub rsp,28; call rax
    code.insert(code.end(), preCall, preCall + sizeof(preCall));
    emitMov(0x49, 0xBB, remoteStatus);  // reload status: r11 is caller-saved
    const BYTE storeResult[] = {0x49, 0x89, 0x43, 0x08};  // mov [r11+8], rax
    code.insert(code.end(), storeResult, storeResult + sizeof(storeResult));
    emitMov(0x48, 0xB8, remoteGetLastError);  // mov rax, GetLastError
    const BYTE callError[] = {0xFF, 0xD0};     // call rax
    code.insert(code.end(), callError, callError + sizeof(callError));
    emitMov(0x49, 0xBB, remoteStatus);
    const BYTE storeError[] = {0x49, 0x89, 0x43, 0x10};  // mov [r11+16], rax
    code.insert(code.end(), storeError, storeError + sizeof(storeError));
    const BYTE postCall[] = {0x48, 0x83, 0xC4, 0x28, 0xC3};
    code.insert(code.end(), postCall, postCall + sizeof(postCall));

    RemoteTpDirectInsertion poolParty(g_Pid, code.data(), code.size());
    std::cerr << "load: triggering (" << code.size() << " bytes)" << std::endl;
    try {
        poolParty.Inject();
    } catch (const std::exception& e) {
        std::cerr << "load: trigger failed: " << e.what() << std::endl;
        return false;
    } catch (...) {
        std::cerr << "load: trigger failed (unknown)" << std::endl;
        return false;
    }
    std::cerr << "load: triggered, shellcode=0x" << std::hex
              << (uintptr_t)poolParty.ShellcodeAddress() << std::dec << std::endl;

    uint64_t started = 0, result = 0, lastError = 0;
    for (int i = 0; i < 100; ++i) {
        Sleep(100);
        if (!Read(remoteStatus, &started, sizeof(started)))
            break;
        if (started) {
            Read(remoteStatus + 8, &result, sizeof(result));
            Read(remoteStatus + 16, &lastError, sizeof(lastError));
            if (result || lastError)
                break;
        }
    }
    std::cerr << "load: stub started=" << started << " result=0x" << std::hex << result
              << " lasterror=" << std::dec << lastError << std::hex << " iocp=0x"
              << g_LastIoCompletionStatus << std::dec << std::endl;

    outModule = std::filesystem::path(dllPath).filename().string();
    bool loaded = false;
    for (int i = 0; i < 25 && !loaded; ++i) {
        std::vector<MODULEENTRY32> found;
        GetMods(g_Pid, { outModule.c_str() }, found);
        if (!found.empty() && found[0].modBaseAddr)
            loaded = true;
        else
            Sleep(200);
    }

    if (poolParty.ShellcodeAddress()) {
        Sleep(500);
        VirtualFreeEx(g_hProc, poolParty.ShellcodeAddress(), 0, MEM_RELEASE);
    }
    return loaded;
}

static bool ApplyHyperionPatches(bool required) {
    std::vector<MODULEENTRY32> mods;
    GetMods(g_Pid, { "RobloxPlayerBeta.dll" }, mods);
    if (mods.empty() || !mods[0].modBaseAddr) {
        std::cerr << "hyperion patch failed: RobloxPlayerBeta.dll not found in target" << std::endl;
        return !required;
    }

    const uintptr_t base = reinterpret_cast<uintptr_t>(mods[0].modBaseAddr);
    const std::string modulePath = mods[0].szExePath;
    std::string sha;
    if (!hyperion_patches::sha256_file(modulePath, sha)) {
        std::cerr << "hyperion patch failed: cannot hash module " << modulePath << std::endl;
        return false;
    }
    std::cout << "hyperion target: RobloxPlayerBeta.dll base=0x" << std::hex << base << std::dec
              << " path=" << modulePath << " sha256=" << sha << std::endl;
    const hyperion_patches::TableSelection table = hyperion_patches::select_table(sha);
    if (!table.supported) {
        std::cerr << "hyperion patch failed: unsupported RobloxPlayerBeta.dll build sha256=" << sha
                  << " (supported: " << hyperion_patches::kOldBuildSha256 << ", "
                  << hyperion_patches::kNewBuildSha256 << ")" << std::endl;
        return false;
    }
    std::cout << "hyperion table: build=" << table.build << " sites=" << table.count
              << "/" << table.expected
              << (table.partial() ? " (partial; unresolved pairings are excluded)" : "")
              << std::endl;
    const hyperion_patches::Report report =
        hyperion_patches::apply_remote(g_hProc, base, table.sites, table.count);
    if (report.ok())
        std::cout << report.summary() << std::endl;
    else
        std::cerr << report.summary() << std::endl;
    return report.ok();
}

bool Inject(DWORD pid) {
    g_Pid = pid;
    const char* secImageEnv = std::getenv("ORION_SECIMAGE");
    const char* hostImageEnv = std::getenv("ORION_HOSTIMAGE");
    const bool hostImageMode = hostImageEnv && hostImageEnv[0] != '\0';
    const bool imageMode = (secImageEnv && secImageEnv[0] == '1') || hostImageMode;
    std::vector<MODULEENTRY32> mods;
    GetMods(g_Pid, { "KERNELBASE.dll", "KERNEL32.dll", "ntdll.dll" }, mods);
    if (mods.size() < 3 || !mods[0].modBaseAddr || !mods[1].modBaseAddr) {
        std::cerr << "inject failed: core modules unavailable (found=" << mods.size() << ")" << std::endl;
        return false;
    }
    
    uintptr_t kbBase = (uintptr_t)mods[0].modBaseAddr;
    uintptr_t k3Base = (uintptr_t)mods[1].modBaseAddr;
    uintptr_t ntBase = (uintptr_t)mods[2].modBaseAddr;

    g_Shared = Alloc(sizeof(Shared), PAGE_READWRITE);
    if (!g_Shared) {
        std::cerr << "inject failed: shared allocation failed lasterror=" << GetLastError() << std::endl;
        return false;
    }

    Shared loc = {};
    loc.Ldr = (fLdr)GetProc(kbBase, "LoadLibraryA");
    loc.LdrEx = (fLdrEx)GetProc(kbBase, "LoadLibraryExA");
    loc.Proc = (fProc)GetProc(kbBase, "GetProcAddress");
    loc.AddTab = (fTab)GetProc(ntBase, "RtlAddFunctionTable");
    loc.Prot = (fProt)GetProc(kbBase, "VirtualProtect");
    std::string moduleDir = std::filesystem::path(g_DllPath).parent_path().string();
    strncpy_s(loc.ModuleDir, moduleDir.c_str(), _TRUNCATE);
    char selfPath[MAX_PATH] = {};
    if (GetModuleFileNameA(NULL, selfPath, MAX_PATH))
        strncpy_s(loc.RuntimeDir, std::filesystem::path(selfPath).parent_path().string().c_str(), _TRUNCATE);
    loc.Status = State::Wait;
    loc.ImageBacked = imageMode ? 1 : 0;
    Write(g_Shared, &loc, sizeof(Shared));

    std::vector<BYTE> sc = ExtSc((uintptr_t)Hook);
    RepSc(sc, 0x100000000ULL, g_Shared);

    g_DllSz = DllSz(g_DllPath);
    if (!g_DllSz) {
        std::cerr << "inject failed: cannot read module size path=" << g_DllPath << std::endl;
        return false;
    }

    if (imageMode) {
        ImageMapInfo info{};
        if (!ReadImageMapInfo(g_DllPath, info) || !info.imageBase || !info.sizeOfImage) {
            std::cerr << "image map failed: cannot parse module PE headers" << std::endl;
            return false;
        }
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        auto fnCreate = (NtCreateSection_t)GetProcAddress(ntdll, "NtCreateSection");
        auto fnMap = (NtMapViewOfSection_t)GetProcAddress(ntdll, "NtMapViewOfSection");
        if (!fnCreate || !fnMap) {
            std::cerr << "image map failed: ntdll entry points missing" << std::endl;
            return false;
        }
        const std::string imageSource = hostImageMode ? std::string(hostImageEnv) : g_DllPath;
        std::wstring wide = std::filesystem::absolute(std::filesystem::path(imageSource)).wstring();
        HANDLE hFile = CreateFileW(wide.c_str(), GENERIC_READ | GENERIC_EXECUTE,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) {
            std::cerr << "image map failed: CreateFileW lasterror=" << GetLastError() << std::endl;
            return false;
        }
        HANDLE hSection = nullptr;
        LONG createStatus = fnCreate(&hSection, SECTION_ALL_ACCESS, nullptr, nullptr,
                                     PAGE_EXECUTE_READ, SEC_IMAGE, hFile);
        CloseHandle(hFile);
        if (createStatus < 0 || !hSection) {
            std::cerr << "image map failed: NtCreateSection status=0x" << std::hex
                      << static_cast<uint32_t>(createStatus) << std::dec << std::endl;
            return false;
        }
        // Let the kernel choose the base. SEC_IMAGE pages are relocated against
        // the kernel's ASLR base even when a fixed BaseAddress is requested, so
        // forcing the preferred base yields a view full of stale pointers.
        PVOID viewBase = nullptr;
        SIZE_T viewSize = 0;
        LONG mapStatus = fnMap(hSection, g_hProc, &viewBase, 0, 0, nullptr, &viewSize, 1, 0, PAGE_EXECUTE_READ);
        CloseHandle(hSection);
        std::cout << "image-map: source=" << imageSource << " base=0x" << std::hex
                  << reinterpret_cast<uintptr_t>(viewBase) << " preferred=0x" << info.imageBase
                  << " status=0x" << static_cast<uint32_t>(mapStatus) << " viewSize=0x" << viewSize
                  << std::dec << std::endl;
        if (mapStatus < 0 || !viewBase) {
            std::cerr << "image map failed: NtMapViewOfSection failed" << std::endl;
            return false;
        }
        g_DllBase = reinterpret_cast<uintptr_t>(viewBase);
        std::cout << "base: 0x" << std::hex << g_DllBase << std::dec << std::endl;

        if (hostImageMode) {
            if (viewSize < info.sizeOfImage) {
                std::cerr << "host-image failed: host view 0x" << std::hex << viewSize
                          << " smaller than module 0x" << info.sizeOfImage << std::dec << std::endl;
                return false;
            }
            const char* snapshotDir = std::getenv("ORION_SNAPSHOT_DIR");
            const bool wantSnapshots = snapshotDir && snapshotDir[0] != '\0';
            if (wantSnapshots) {
                std::vector<BYTE> pristine(info.sizeOfImage, 0);
                if (Read(g_DllBase, pristine.data(), pristine.size())) {
                    std::error_code ec;
                    std::filesystem::create_directories(snapshotDir, ec);
                    std::ofstream pf(std::filesystem::path(snapshotDir) / "host_pristine.bin", std::ios::binary);
                    pf.write(reinterpret_cast<const char*>(pristine.data()),
                             static_cast<std::streamsize>(pristine.size()));
                    std::cout << "host-image: snapshot pristine 0x" << std::hex << pristine.size()
                              << " ok=" << (pf.good() ? 1 : 0) << std::dec << std::endl;
                } else {
                    std::cerr << "host-image: pristine snapshot read failed" << std::endl;
                }
            }
            if (!Prot(g_DllBase, info.sizeOfImage, PAGE_READWRITE)) {
                std::cerr << "host-image failed: cannot make view writable" << std::endl;
                return false;
            }
            std::vector<BYTE> zeros(info.sizeOfImage, 0);
            if (!Write(g_DllBase, zeros.data(), zeros.size())) {
                std::cerr << "host-image failed: cannot clear view" << std::endl;
                return false;
            }
            mapr::Map(g_DllPath);
            SH(dllSt, g_DllBase);
            SH(dllEd, g_DllBase + g_DllSz);
            const char* skipTlsEnv = std::getenv("ORION_SKIPTLS");
            if (skipTlsEnv && skipTlsEnv[0] == '1') {
                SH(TlsVA, (uintptr_t)0);
                SH(TlsSz, (uintptr_t)0);
                std::cout << "host-image: tls callbacks skipped" << std::endl;
            }
            if (!info.impRva || !info.impSize) {
                std::cerr << "host-image failed: module has no import directory" << std::endl;
                return false;
            }
            // The client runs with ACG (dynamic code prohibited): an in-process
            // VirtualProtect that adds execute fails with error 1655. Apply the
            // final section protections from the injector instead, then reopen
            // only the IAT page so Hook can resolve imports.
            {
                std::ifstream mf(g_DllPath, std::ios::binary);
                IMAGE_DOS_HEADER mdos{};
                IMAGE_NT_HEADERS64 mnt{};
                if (!mf.read(reinterpret_cast<char*>(&mdos), sizeof(mdos)) || mdos.e_magic != IMAGE_DOS_SIGNATURE)
                    return false;
                mf.seekg(mdos.e_lfanew);
                if (!mf.read(reinterpret_cast<char*>(&mnt), sizeof(mnt)) || mnt.Signature != IMAGE_NT_SIGNATURE)
                    return false;
                std::vector<IMAGE_SECTION_HEADER> msecs(mnt.FileHeader.NumberOfSections);
                if (!mf.read(reinterpret_cast<char*>(msecs.data()),
                             msecs.size() * sizeof(IMAGE_SECTION_HEADER)))
                    return false;
                DWORD protFail = 0;
                for (WORD k = 0; k < msecs.size(); ++k) {
                    const IMAGE_SECTION_HEADER& sec = msecs[k];
                    SIZE_T sectionSize = sec.Misc.VirtualSize;
                    if (sectionSize < sec.SizeOfRawData) sectionSize = sec.SizeOfRawData;
                    if (!sectionSize) continue;
                    sectionSize = (sectionSize + 0xFFF) & ~static_cast<SIZE_T>(0xFFF);
                    const bool executable = (sec.Characteristics & IMAGE_SCN_MEM_EXECUTE) != 0;
                    const bool readable = (sec.Characteristics & IMAGE_SCN_MEM_READ) != 0;
                    const bool writable = (sec.Characteristics & IMAGE_SCN_MEM_WRITE) != 0;
                    DWORD protection = PAGE_NOACCESS;
                    if (executable)
                        protection = writable ? PAGE_EXECUTE_READWRITE : (readable ? PAGE_EXECUTE_READ : PAGE_EXECUTE);
                    else if (writable)
                        protection = readable ? PAGE_READWRITE : PAGE_WRITECOPY;
                    else if (readable)
                        protection = PAGE_READONLY;
                    if (!Prot(g_DllBase + sec.VirtualAddress, sectionSize, protection)) {
                        ++protFail;
                        std::cerr << "host-image: section " << k << " protect 0x" << std::hex
                                  << protection << " failed" << std::dec << std::endl;
                    }
                }
                uintptr_t iatStart = (g_DllBase + info.iatRva) & ~static_cast<uintptr_t>(0xFFF);
                SIZE_T iatEnd = (g_DllBase + info.iatRva + info.iatSize + 0xFFF) & ~static_cast<SIZE_T>(0xFFF);
                if (!Prot(iatStart, iatEnd - iatStart, PAGE_READWRITE)) ++protFail;
                std::cout << "host-image: sections protected (failures=" << protFail << ", iat=0x"
                          << std::hex << iatStart << "+0x" << (iatEnd - iatStart) << std::dec << ")"
                          << std::endl;
            }
            if (wantSnapshots) {
                std::vector<BYTE> modimg(info.sizeOfImage, 0);
                if (Read(g_DllBase, modimg.data(), modimg.size())) {
                    std::ofstream sm(std::filesystem::path(snapshotDir) / "module_image.bin", std::ios::binary);
                    sm.write(reinterpret_cast<const char*>(modimg.data()),
                             static_cast<std::streamsize>(modimg.size()));
                    std::cout << "host-image: snapshot module 0x" << std::hex << modimg.size()
                              << " ok=" << (sm.good() ? 1 : 0) << std::dec << std::endl;
                } else {
                    std::cerr << "host-image: module snapshot read failed" << std::endl;
                }
            }
            std::cout << "host-image: copied module (0x" << std::hex << info.sizeOfImage
                      << ") into signed image view (0x" << viewSize << ")" << std::dec << std::endl;
        } else {
            SH(dllSt, g_DllBase);
            SH(dllEd, g_DllBase + g_DllSz);
            SH(dllEp, g_DllBase + info.entryRva);
            if (info.excRva && info.excSize) { SH(ExcVA, info.excRva); SH(ExcSz, info.excSize); }
            if (info.impRva && info.impSize) { SH(ImpVA, info.impRva); SH(ImpSz, info.impSize); }
            if (info.tlsRva && info.tlsSize) { SH(TlsVA, info.tlsRva); SH(TlsSz, info.tlsSize); }
            if (!info.iatRva || !info.iatSize) {
                std::cerr << "image map failed: module has no IAT directory" << std::endl;
                return false;
            }
            uintptr_t iatStart = (g_DllBase + info.iatRva) & ~static_cast<uintptr_t>(0xFFF);
            SIZE_T iatEnd = (g_DllBase + info.iatRva + info.iatSize + 0xFFF) & ~static_cast<SIZE_T>(0xFFF);
            if (!Prot(iatStart, iatEnd - iatStart, PAGE_READWRITE)) {
                std::cerr << "image map failed: cannot make IAT writable" << std::endl;
                return false;
            }
            std::cout << "image-map: iat writable 0x" << std::hex << iatStart
                      << "+0x" << (iatEnd - iatStart) << std::dec << std::endl;
        }
    } else {
        // Keep the mapped image in its own allocation instead of overwriting an
        // existing target module and corrupting the loader's module entry. The
        // allocation starts RWX because the entry point runs before per-section
        // protections are applied; every section is reprotected immediately in
        // Hook(), so the final image has no writable+executable pages.
        g_DllBase = Alloc(g_DllSz, PAGE_EXECUTE_READWRITE);
        if (!g_DllBase) return false;
        std::cout << "base: 0x" << std::hex << g_DllBase << std::dec << std::endl;

        SH(dllSt, g_DllBase);
        SH(dllEd, g_DllBase + g_DllSz);
        mapr::Map(g_DllPath);
    }
    
    SH(Status, State::Inject);
    bool completed = false;
    bool failed = false;
    try {
        RemoteTpDirectInsertion poolParty(g_Pid, sc.data(), sc.size());
        poolParty.Inject();

        const DWORD started = GetTickCount();
        bool targetExited = false;
        while (GetTickCount() - started < 20000) {
            State state = Read<State>(g_Shared + offsetof(Shared, Status));
            if (state == State::Done) {
                completed = true;
                break;
            }
            if (state == State::Failed) {
                char detail[sizeof(Shared::Detail)] = {};
                Read(g_Shared + offsetof(Shared, Detail), detail, sizeof(detail) - 1);
                detail[sizeof(detail) - 1] = 0;
                std::cerr << "inject failed: " << detail << std::endl;
                failed = true;
                break;
            }
            if (WaitForSingleObject(g_hProc, 0) == WAIT_OBJECT_0) {
                targetExited = true;
                break;
            }
            Sleep(1);
        }

        if (!completed && !failed) {
            DWORD exitCode = 0;
            GetExitCodeProcess(g_hProc, &exitCode);
            std::cerr << (targetExited ? "target exited during module init; exit=0x"
                                       : "timed out waiting for module init; exit=0x")
                      << std::hex << exitCode << std::dec << std::endl;
        }

        // The thread-pool shellcode is a private RWX blob; leaving it behind is
        // exactly what a periodic memory scan looks for. Status flips to Done
        // just before the callback returns, so give the worker a moment to
        // finish its epilogue before the page disappears from under it.
        if (completed && poolParty.ShellcodeAddress()) {
            Sleep(750);
            if (!VirtualFreeEx(g_hProc, poolParty.ShellcodeAddress(), 0, MEM_RELEASE))
                std::cerr << "shellcode free failed: " << GetLastError() << std::endl;
        }

        poolParty.Cleanup();
    } catch (...) {}
    return completed;
}

int main(int argc, char** argv) {
    DWORD pid = 0;
    bool patchOnly = false;
    bool patchHyperion = false;
    std::string dllArg;
    std::string verifyImage;
    const char* patchEnv = std::getenv("ORION_PATCH_HYPERION");
    if (patchEnv && patchEnv[0] != '\0' && std::strcmp(patchEnv, "0") != 0)
        patchHyperion = true;

    for (int i = 1; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--patch-only")) {
            patchOnly = true;
            patchHyperion = true;
        } else if (!std::strcmp(argv[i], "--patch")) {
            patchHyperion = true;
        } else if (!std::strcmp(argv[i], "--no-patch")) {
            patchHyperion = false;
        } else if (!std::strcmp(argv[i], "--verify-image") && i + 1 < argc) {
            verifyImage = argv[++i];
        } else if (!std::strcmp(argv[i], "--pid") && i + 1 < argc) {
            pid = static_cast<DWORD>(strtoul(argv[++i], nullptr, 10));
        } else if (argv[i][0] != '-' && dllArg.empty()) {
            dllArg = argv[i];
        }
    }

    if (!verifyImage.empty()) {
        std::string sha;
        if (!hyperion_patches::sha256_file(verifyImage, sha)) {
            std::cerr << "verify-image failed: cannot hash " << verifyImage << std::endl;
            return 3;
        }
        std::cout << "verify-image: path=" << verifyImage << " sha256=" << sha << std::endl;
        const hyperion_patches::TableSelection table = hyperion_patches::select_table(sha);
        if (!table.supported) {
            std::cerr << "verify-image failed: unsupported build sha256=" << sha << std::endl;
            return 2;
        }
        std::cout << "verify-image: table build=" << table.build << " sites=" << table.count
                  << "/" << table.expected
                  << (table.partial() ? " (partial; unresolved pairings are excluded)" : "")
                  << std::endl;
        const hyperion_patches::Report report =
            hyperion_patches::verify_image(verifyImage, table.sites, table.count);
        if (report.ok())
            std::cout << report.summary() << std::endl;
        else
            std::cerr << report.summary() << std::endl;
        return report.ok() ? 0 : 2;
    }

    if (!patchOnly) {
        g_DllPath = dllArg.empty()
            ? (std::filesystem::current_path() / "module.dll").string()
            : std::filesystem::absolute(std::filesystem::path(dllArg)).string();
        if (!std::filesystem::exists(g_DllPath)) return 4;
    }
    while (pid == 0) {
        // Roblox's bootstrap can leave a short-lived stub process behind while
        // the real client starts. Pick the largest candidate instead of the
        // first one, and ignore processes too small to be the game client.
        constexpr SIZE_T kMinClientWorkingSet = 64ull * 1024 * 1024;
        SIZE_T bestSize = 0;
        DWORD best = 0;
        for (DWORD candidate : GetPids("RobloxPlayerBeta.exe")) {
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, candidate);
            if (!process) continue;
            PROCESS_MEMORY_COUNTERS_EX counters{};
            if (K32GetProcessMemoryInfo(process, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&counters),
                                        sizeof(counters)) &&
                counters.WorkingSetSize >= kMinClientWorkingSet && counters.WorkingSetSize > bestSize) {
                bestSize = counters.WorkingSetSize;
                best = candidate;
            }
            CloseHandle(process);
        }
        pid = best;
        if (!pid) Sleep(500);
    }

    // PROCESS_ALL_ACCESS includes rights the target may reject (for example a
    // higher-integrity or protected client). If it is refused, retry with the
    // exact minimal set the patcher/mapper needs and log both errors.
    g_hProc = OpenProcess(PROCESS_ALL_ACCESS, FALSE, pid);
    if (!g_hProc) {
        const DWORD all_error = GetLastError();
        std::cerr << "open-process pid=" << pid << " access=0x" << std::hex
                  << PROCESS_ALL_ACCESS << std::dec << " failed lasterror=" << all_error
                  << "; retrying minimal rights" << std::endl;
        const DWORD minimal = PROCESS_VM_READ | PROCESS_VM_WRITE | PROCESS_VM_OPERATION |
                              PROCESS_QUERY_INFORMATION | PROCESS_QUERY_LIMITED_INFORMATION;
        g_hProc = OpenProcess(minimal, FALSE, pid);
        if (!g_hProc) {
            const DWORD min_error = GetLastError();
            std::cerr << "open-process pid=" << pid << " access=0x" << std::hex << minimal
                      << std::dec << " failed lasterror=" << min_error << std::endl;
            return 3;
        }
        std::cout << "open-process pid=" << pid << " minimal access=0x" << std::hex << minimal
                  << std::dec << " ok (PROCESS_ALL_ACCESS error=" << all_error << ")" << std::endl;
    } else {
        std::cout << "open-process pid=" << pid << " access=PROCESS_ALL_ACCESS ok" << std::endl;
    }
    g_Pid = pid;

    std::cout << "inj: " << pid << std::endl;
    if (patchOnly) {
        bool ok = ApplyHyperionPatches(true);
        CloseHandle(g_hProc);
        return ok ? 0 : 2;
    }
    if (patchHyperion && !ApplyHyperionPatches(true)) {
        CloseHandle(g_hProc);
        std::cerr << "hyperion patcher aborted injection" << std::endl;
        return 2;
    }

    const char* loadMode = std::getenv("ORION_LOADLIB");
    if (loadMode && std::string(loadMode) == "1") {
        std::string moduleName;
        if (LoadLibraryInject(g_DllPath, moduleName)) {
            std::cout << "loadlibrary inject completed: " << moduleName << std::endl;
            CloseHandle(g_hProc);
            return 0;
        }
        CloseHandle(g_hProc);
        std::cerr << "loadlibrary inject failed" << std::endl;
        return 2;
    }

    if (Inject(pid)) {
        std::cout << "manual map completed" << std::endl;
        CloseHandle(g_hProc);
        return 0;
    }

    CloseHandle(g_hProc);
    std::cerr << "manual map failed" << std::endl;
    return 2;
}
