#include "ManualMapper.h"

#include <cstring>
#include <cstdarg>
#include <cwchar>
#include <cstdio>

#pragma comment(lib, "advapi32.lib")

namespace ManualMapper {

    namespace {
        void Log(const wchar_t* fmt, ...) {
            wchar_t buf[512];
            va_list ap;
            va_start(ap, fmt);
            vswprintf_s(buf, fmt, ap);
            va_end(ap);
            OutputDebugStringW(L"[MCHooks] ");
            OutputDebugStringW(buf);
            OutputDebugStringW(L"\n");
        }
    } // namespace

    namespace {

        bool EnableDebugPrivilege() {
            HANDLE token = nullptr;
            if (!OpenProcessToken(GetCurrentProcess(),
                TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
                return false;

            TOKEN_PRIVILEGES tp{};
            tp.PrivilegeCount = 1;
            tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;

            if (!LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &tp.Privileges[0].Luid)) {
                CloseHandle(token);
                return false;
            }

            BOOL ok = AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr);
            DWORD err = GetLastError();
            CloseHandle(token);
            return ok && err == ERROR_SUCCESS;
        }

        DWORD SectionCharToProt(DWORD ch) {
            const bool r = (ch & IMAGE_SCN_MEM_READ) != 0;
            const bool w = (ch & IMAGE_SCN_MEM_WRITE) != 0;
            const bool x = (ch & IMAGE_SCN_MEM_EXECUTE) != 0;

            if (x && w) return PAGE_EXECUTE_READWRITE;
            if (x && r) return PAGE_EXECUTE_READ;
            if (x)      return PAGE_EXECUTE;
            if (w)      return PAGE_READWRITE;
            if (r)      return PAGE_READONLY;
            return PAGE_NOACCESS;
        }

        bool WriteRemote(HANDLE proc, DWORD64 addr, const void* data, size_t n) {
            SIZE_T written = 0;
            return WriteProcessMemory(proc, (LPVOID)addr, data, n, &written)
                && written == n;
        }

        bool ReadRemote(HANDLE proc, DWORD64 addr, void* data, size_t n) {
            SIZE_T read = 0;
            return ReadProcessMemory(proc, (LPCVOID)addr, data, n, &read)
                && read == n;
        }

        bool RunRemoteFunc(HANDLE proc, DWORD64 funcAddr,
            DWORD64 a1, DWORD64 a2, DWORD64 a3,
            DWORD64* outResult) {
            BYTE stub[] = {
                0x48, 0x83, 0xEC, 0x28,
                0x48, 0xB9, 0,0,0,0,0,0,0,0,
                0x48, 0xBA, 0,0,0,0,0,0,0,0,
                0x49, 0xB8, 0,0,0,0,0,0,0,0,
                0x48, 0xB8, 0,0,0,0,0,0,0,0,
                0xFF, 0xD0,
                0x48, 0x83, 0xC4, 0x28,
                0xC3
            };
            memcpy(&stub[6], &a1, 8);
            memcpy(&stub[16], &a2, 8);
            memcpy(&stub[26], &a3, 8);
            memcpy(&stub[36], &funcAddr, 8);

            LPVOID remote = VirtualAllocEx(proc, nullptr, sizeof(stub),
                MEM_COMMIT | MEM_RESERVE,
                PAGE_EXECUTE_READWRITE);
            if (!remote) return false;

            if (!WriteRemote(proc, (DWORD64)remote, stub, sizeof(stub))) {
                VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
                return false;
            }

            HANDLE thread = CreateRemoteThread(proc, nullptr, 0,
                (LPTHREAD_START_ROUTINE)remote, nullptr, 0, nullptr);

            bool ok = false;
            if (thread) {
                WaitForSingleObject(thread, 8000);
                DWORD exitCode = 0;
                if (GetExitCodeThread(thread, &exitCode)) {
                    ok = true;
                    if (outResult) *outResult = exitCode;
                }
                CloseHandle(thread);
            }

            VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
            return ok;
        }

        bool ResolveImports(HANDLE proc, DWORD64 base,
            const void* img, const IMAGE_NT_HEADERS64* nt) {
            const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
            if (dir.VirtualAddress == 0 || dir.Size == 0) return true;

            auto desc = (const IMAGE_IMPORT_DESCRIPTOR*)
                ((const BYTE*)img + dir.VirtualAddress);

            while (desc->Name != 0) {
                const char* modName = (const char*)img + desc->Name;
                HMODULE hLocal = LoadLibraryA(modName);
                if (!hLocal) {
                    Log(L"LoadLibrary(%S) failed", modName);
                    return false;
                }

                DWORD64 thunkRVA = desc->OriginalFirstThunk != 0
                    ? desc->OriginalFirstThunk
                    : desc->FirstThunk;

                auto thunk = (const IMAGE_THUNK_DATA64*)((const BYTE*)img + thunkRVA);

                int idx = 0;
                while (thunk->u1.AddressOfData != 0) {
                    DWORD64 fnAddr = 0;

                    if (thunk->u1.Ordinal & IMAGE_ORDINAL_FLAG64) {
                        WORD ord = (WORD)(thunk->u1.Ordinal & 0xFFFF);
                        FARPROC p = GetProcAddress(hLocal, (LPCSTR)(ULONG_PTR)ord);
                        if (!p) return false;
                        fnAddr = (DWORD64)p;
                    }
                    else {
                        auto ibn = (const IMAGE_IMPORT_BY_NAME*)
                            ((const BYTE*)img + thunk->u1.AddressOfData);
                        FARPROC p = GetProcAddress(hLocal, (LPCSTR)ibn->Name);
                        if (!p) {
                            Log(L"GetProcAddress(%S!%S) failed", modName, ibn->Name);
                            return false;
                        }
                        fnAddr = (DWORD64)p;
                    }

                    DWORD64 iat = base + desc->FirstThunk + (idx * 8);
                    if (!WriteRemote(proc, iat, &fnAddr, 8)) return false;

                    ++thunk;
                    ++idx;
                }
                ++desc;
            }
            return true;
        }

        bool FixRelocations(HANDLE proc, DWORD64 base, DWORD64 preferred,
            const void* img, const IMAGE_NT_HEADERS64* nt) {
            const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
            if (dir.VirtualAddress == 0 || dir.Size == 0)
                return base == preferred;

            const DWORD64 delta = base - preferred;
            if (delta == 0) return true;

            auto reloc = (const IMAGE_BASE_RELOCATION*)
                ((const BYTE*)img + dir.VirtualAddress);

            DWORD64 processed = 0;
            while (reloc->VirtualAddress != 0 && processed < dir.Size) {
                if (reloc->SizeOfBlock < sizeof(IMAGE_BASE_RELOCATION)) break;

                const DWORD count = (reloc->SizeOfBlock
                    - sizeof(IMAGE_BASE_RELOCATION)) / 2;
                const WORD* entries = (const WORD*)
                    ((const BYTE*)reloc + sizeof(IMAGE_BASE_RELOCATION));

                for (DWORD i = 0; i < count; ++i) {
                    const WORD type = entries[i] >> 12;
                    const WORD offset = entries[i] & 0x0FFF;

                    if (type == IMAGE_REL_BASED_DIR64) {
                        DWORD64 addr = base + reloc->VirtualAddress + offset;
                        DWORD64 val = 0;
                        if (!ReadRemote(proc, addr, &val, 8)) return false;
                        val += delta;
                        if (!WriteRemote(proc, addr, &val, 8)) return false;
                    }
                }
                processed += reloc->SizeOfBlock;
                reloc = (const IMAGE_BASE_RELOCATION*)
                    ((const BYTE*)reloc + reloc->SizeOfBlock);
            }
            return true;
        }

        void RegisterExceptionTable(HANDLE proc, DWORD64 base,
            const IMAGE_NT_HEADERS64* nt) {
            const auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
            if (dir.VirtualAddress == 0 || dir.Size == 0) return;

            HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
            if (!ntdll) return;

            DWORD64 pAdd = (DWORD64)GetProcAddress(ntdll, "RtlAddFunctionTable");
            if (!pAdd) return;

            DWORD64 tableVA = base + dir.VirtualAddress;
            DWORD   count = dir.Size / sizeof(RUNTIME_FUNCTION);

            RunRemoteFunc(proc, pAdd, tableVA, count, base, nullptr);
            Log(L"Registered %u exception entries", count);
        }

    } // namespace

    bool MapDll(DWORD pid, const void* dllBytes, size_t dllSize) {
        if (!dllBytes || dllSize < sizeof(IMAGE_DOS_HEADER)) return false;

        auto dos = (const IMAGE_DOS_HEADER*)dllBytes;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
            Log(L"Not PE");
            return false;
        }
        if (dos->e_lfanew <= 0 ||
            (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > dllSize)
            return false;

        auto nt = (const IMAGE_NT_HEADERS64*)((const BYTE*)dllBytes + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
        if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) {
            Log(L"Not x64");
            return false;
        }
        if (!(nt->FileHeader.Characteristics & IMAGE_FILE_DLL)) {
            Log(L"Not DLL");
            return false;
        }

        const DWORD64 preferred = nt->OptionalHeader.ImageBase;
        const DWORD   imgSize = nt->OptionalHeader.SizeOfImage;
        const DWORD   hdrSize = nt->OptionalHeader.SizeOfHeaders;
        if (!imgSize || !hdrSize) return false;

        EnableDebugPrivilege();

        HANDLE proc = OpenProcess(
            PROCESS_CREATE_THREAD | PROCESS_VM_OPERATION |
            PROCESS_VM_WRITE | PROCESS_VM_READ |
            PROCESS_QUERY_LIMITED_INFORMATION,
            FALSE, pid);

        if (!proc) {
            proc = OpenProcess(
                PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION |
                PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ,
                FALSE, pid);
        }
        if (!proc) {
            Log(L"OpenProcess failed (%lu)", GetLastError());
            return false;
        }

        DWORD64 base = (DWORD64)VirtualAllocEx(proc, (LPVOID)preferred, imgSize,
            MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);

        if (!base) {
            base = (DWORD64)VirtualAllocEx(proc, nullptr, imgSize,
                MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        }
        if (!base) {
            Log(L"VirtualAllocEx failed");
            CloseHandle(proc);
            return false;
        }
        Log(L"Mapped at 0x%llX", (unsigned long long)base);

        if (!WriteRemote(proc, base, dllBytes, hdrSize)) {
            Log(L"Write headers failed");
            goto fail;
        }

        {
            auto sec = IMAGE_FIRST_SECTION(nt);
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
                if (sec[i].SizeOfRawData == 0) continue;
                if ((DWORD64)sec[i].PointerToRawData + sec[i].SizeOfRawData > dllSize)
                    continue;

                if (!WriteRemote(proc, base + sec[i].VirtualAddress,
                    (const BYTE*)dllBytes + sec[i].PointerToRawData,
                    sec[i].SizeOfRawData)) {
                    Log(L"Write section %d failed", i);
                    goto fail;
                }
            }
        }

        if (!FixRelocations(proc, base, preferred, dllBytes, nt)) {
            Log(L"Relocations failed");
            goto fail;
        }

        if (!ResolveImports(proc, base, dllBytes, nt)) {
            Log(L"Imports failed");
            goto fail;
        }

        {
            auto sec = IMAGE_FIRST_SECTION(nt);
            for (WORD i = 0; i < nt->FileHeader.NumberOfSections; ++i) {
                DWORD old = 0;
                VirtualProtectEx(proc,
                    (LPVOID)(base + sec[i].VirtualAddress),
                    sec[i].Misc.VirtualSize,
                    SectionCharToProt(sec[i].Characteristics), &old);
            }
            DWORD old = 0;
            VirtualProtectEx(proc, (LPVOID)base, hdrSize, PAGE_READONLY, &old);
        }

        RegisterExceptionTable(proc, base, nt);

        {
            const DWORD64 entry = base + nt->OptionalHeader.AddressOfEntryPoint;
            if (entry != base) {
                DWORD64 result = 0;
                const bool called = RunRemoteFunc(proc, entry,
                    base, 1, 0, &result);

                if (!called) {
                    Log(L"DllMain thread failed");
                    goto fail;
                }

                const DWORD exitCode = (DWORD)result;
                if (exitCode == 0) {
                    Log(L"DllMain returned FALSE");
                    goto fail;
                }
                if (exitCode >= 0xC0000000) {
                    Log(L"DllMain crashed (0x%08X)", exitCode);
                    goto fail;
                }
                Log(L"DllMain OK");
            }
        }

        {
            DWORD exitCode = 0;
            if (GetExitCodeProcess(proc, &exitCode) && exitCode != STILL_ACTIVE) {
                Log(L"Target died");
                CloseHandle(proc);
                return false;
            }
        }

        CloseHandle(proc);
        Log(L"Manual map SUCCESS");
        return true;

    fail:
        VirtualFreeEx(proc, (LPVOID)base, 0, MEM_RELEASE);
        CloseHandle(proc);
        return false;
    }

} // namespace ManualMapper