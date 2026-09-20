#pragma once
#include <string>
#include <windows.h>

namespace ResourceUtil {
    bool ReadBinary(int resId, void*& pData, DWORD& pSize);
}

namespace Injector {
    DWORD FindProcess(const std::wstring& exeName);
    bool InjectFromResource(DWORD pid, int resourceId);
}