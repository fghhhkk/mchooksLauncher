#include "Injector.h"
#include "Resource.h"
#include "ManualMapper.h"

#include <TlHelp32.h>
#include <aclapi.h>
#include <sddl.h>
#include <vector>

#pragma comment(lib, "advapi32.lib")

// =============================================================
namespace {
    void LogMsg(const wchar_t* fmt, ...) {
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

// =============================================================
namespace ResourceUtil {

    bool ReadBinary(int resId, void*& pData, DWORD& pSize) {
        pData = nullptr;
        pSize = 0;

        HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(resId), RT_RCDATA);
        if (!res) return false;

        HGLOBAL hRes = LoadResource(nullptr, res);
        if (!hRes) return false;

        pSize = SizeofResource(nullptr, res);
        pData = LockResource(hRes);
        return pData != nullptr && pSize > 0;
    }

} // namespace ResourceUtil

// =============================================================
namespace {

    bool IsManualMapSafe(const void* dllBytes, size_t dllSize) {
        if (!dllBytes || dllSize < sizeof(IMAGE_DOS_HEADER)) return false;

        auto dos = (const IMAGE_DOS_HEADER*)dllBytes;
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
        if (dos->e_lfanew <= 0 ||
            (size_t)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) > dllSize)
            return false;

        auto nt = (const IMAGE_NT_HEADERS64*)((const BYTE*)dllBytes + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) return false;
        if (nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) return false;

        const auto& tlsDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_TLS];
        if (tlsDir.VirtualAddress != 0 && tlsDir.Size != 0) {
            LogMsg(L"Skip manual map: has TLS");
            return false;
        }

        const auto& excDir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION];
        if (excDir.VirtualAddress != 0 && excDir.Size != 0) {
            DWORD count = excDir.Size / sizeof(RUNTIME_FUNCTION);
            if (count > 500) {
                LogMsg(L"Skip manual map: %u exceptions", count);
                return false;
            }
        }

        return true;
    }

    bool GrantUwpAccess(const std::wstring& path) {
        PSID sid = nullptr;
        if (!ConvertStringSidToSidW(L"S-1-15-2-1", &sid))
            return false;

        EXPLICIT_ACCESSW ea{};
        ea.grfAccessPermissions = GENERIC_READ | GENERIC_EXECUTE;
        ea.grfAccessMode = GRANT_ACCESS;
        ea.grfInheritance = NO_INHERITANCE;
        ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(sid);

        PACL oldDacl = nullptr;
        PACL newDacl = nullptr;
        PSECURITY_DESCRIPTOR sd = nullptr;

        DWORD rc = GetNamedSecurityInfoW(
            const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT,
            DACL_SECURITY_INFORMATION, nullptr, nullptr, &oldDacl, nullptr, &sd);

        if (rc == ERROR_SUCCESS) {
            rc = SetEntriesInAclW(1, &ea, oldDacl, &newDacl);
            if (rc == ERROR_SUCCESS) {
                rc = SetNamedSecurityInfoW(
                    const_cast<LPWSTR>(path.c_str()), SE_FILE_OBJECT,
                    DACL_SECURITY_INFORMATION, nullptr, nullptr, newDacl, nullptr);
            }
        }

        if (newDacl) LocalFree(newDacl);
        if (sd)      LocalFree(sd);
        LocalFree(sid);
        return rc == ERROR_SUCCESS;
    }

    void HideFile(const std::wstring& path) {
        DWORD attrs = GetFileAttributesW(path.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) return;
        SetFileAttributesW(path.c_str(),
            attrs | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM);
    }

    void CleanupOldPayloads() {
        wchar_t tempDir[MAX_PATH] = {};
        if (GetTempPathW(MAX_PATH, tempDir) == 0) return;

        WIN32_FIND_DATAW fd{};
        const std::wstring pattern = std::wstring(tempDir) + L"MCHooks_*.dll";

        HANDLE hFind = FindFirstFileW(pattern.c_str(), &fd);
        if (hFind == INVALID_HANDLE_VALUE) return;

        int count = 0;
        do {
            const std::wstring full = std::wstring(tempDir) + fd.cFileName;
            SetFileAttributesW(full.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (DeleteFileW(full.c_str())) ++count;
        } while (FindNextFileW(hFind, &fd));

        FindClose(hFind);
        if (count > 0) LogMsg(L"Cleaned %d old payloads", count);
    }

    void SpawnCleanupWatchdog(DWORD pid, const std::wstring& dllPath) {
        wchar_t exePath[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);

        wchar_t cmdLine[2048];
        swprintf_s(cmdLine, L"\"%s\" --cleanup %lu \"%s\"",
            exePath, pid, dllPath.c_str());

        STARTUPINFOW si = {};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi = {};

        BOOL ok = CreateProcessW(
            nullptr, cmdLine,
            nullptr, nullptr,
            FALSE,
            CREATE_NO_WINDOW | DETACHED_PROCESS,
            nullptr, nullptr,
            &si, &pi);

        if (ok) {
            LogMsg(L"Spawned cleanup watchdog");
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
    }

    bool InjectViaLoadLibrary(DWORD pid, const void* dllBytes, DWORD dllSize) {
        wchar_t tempDir[MAX_PATH] = {};
        if (GetTempPathW(MAX_PATH, tempDir) == 0) return false;

        wchar_t fileName[96];
        swprintf_s(fileName, L"MCHooks_%lu_%llu.dll",
            GetCurrentProcessId(),
            (unsigned long long)GetTickCount64());

        const std::wstring fullPath = std::wstring(tempDir) + fileName;

        LogMsg(L"[Fallback] Writing DLL...");

        {
            HANDLE hFile = CreateFileW(
                fullPath.c_str(), GENERIC_WRITE, 0, nullptr,
                CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);

            if (hFile == INVALID_HANDLE_VALUE) {
                LogMsg(L"CreateFileW failed (%lu)", GetLastError());
                return false;
            }

            DWORD written = 0;
            if (!WriteFile(hFile, dllBytes, dllSize, &written, nullptr)
                || written != dllSize) {
                CloseHandle(hFile);
                DeleteFileW(fullPath.c_str());
                return false;
            }

            FlushFileBuffers(hFile);
            CloseHandle(hFile);
        }

        LogMsg(L"Written %lu bytes", dllSize);

        GrantUwpAccess(fullPath);
        HideFile(fullPath);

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
            LogMsg(L"OpenProcess failed (%lu)", GetLastError());
            return false;
        }

        const SIZE_T pathBytes = (fullPath.size() + 1) * sizeof(wchar_t);
        LPVOID remote = VirtualAllocEx(proc, nullptr, pathBytes,
            MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        if (!remote) {
            CloseHandle(proc);
            return false;
        }

        if (!WriteProcessMemory(proc, remote, fullPath.c_str(),
            pathBytes, nullptr)) {
            VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
            CloseHandle(proc);
            return false;
        }

        HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
        auto loadLib = reinterpret_cast<LPTHREAD_START_ROUTINE>(
            GetProcAddress(k32, "LoadLibraryW"));

        LogMsg(L"Calling LoadLibraryW...");

        HANDLE thread = CreateRemoteThread(proc, nullptr, 0,
            loadLib, remote, 0, nullptr);
        bool ok = false;
        if (thread) {
            WaitForSingleObject(thread, 5000);
            DWORD exitCode = 0;
            GetExitCodeThread(thread, &exitCode);
            LogMsg(L"LoadLibraryW returned 0x%llX", (unsigned long long)exitCode);
            ok = (exitCode != 0);
            CloseHandle(thread);
        }

        VirtualFreeEx(proc, remote, 0, MEM_RELEASE);
        CloseHandle(proc);

        if (ok) {
            SpawnCleanupWatchdog(pid, fullPath);
            LogMsg(L"Injection OK");
        }
        else {
            SetFileAttributesW(fullPath.c_str(), FILE_ATTRIBUTE_NORMAL);
            DeleteFileW(fullPath.c_str());
            LogMsg(L"Injection FAILED");
        }

        return ok;
    }

} // namespace

// =============================================================
namespace Injector {

    DWORD FindProcess(const std::wstring& exeName) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) return 0;

        PROCESSENTRY32W pe{};
        pe.dwSize = sizeof(pe);

        DWORD foundPid = 0;
        if (Process32FirstW(snap, &pe)) {
            do {
                if (_wcsicmp(pe.szExeFile, exeName.c_str()) == 0) {
                    foundPid = pe.th32ProcessID;
                    break;
                }
            } while (Process32NextW(snap, &pe));
        }
        CloseHandle(snap);
        return foundPid;
    }

    bool InjectFromResource(DWORD pid, int resourceId) {
        CleanupOldPayloads();

        void* pData = nullptr;
        DWORD size = 0;
        if (!ResourceUtil::ReadBinary(resourceId, pData, size)) {
            LogMsg(L"ReadBinary failed");
            return false;
        }

        LogMsg(L"=== Injecting ===");

        if (IsManualMapSafe(pData, size)) {
            LogMsg(L"Trying manual map...");
            if (ManualMapper::MapDll(pid, pData, static_cast<size_t>(size))) {
                LogMsg(L"Manual map SUCCESS");
                return true;
            }
            LogMsg(L"Manual map failed");

            HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (proc) {
                DWORD exitCode = 0;
                GetExitCodeProcess(proc, &exitCode);
                CloseHandle(proc);

                if (exitCode != STILL_ACTIVE) {
                    LogMsg(L"MC died during manual map");
                    return false;
                }
            }
        }
        else {
            LogMsg(L"Skipping manual map");
        }

        return InjectViaLoadLibrary(pid, pData, size);
    }

} // namespace Injector