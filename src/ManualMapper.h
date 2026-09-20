#pragma once
#include <windows.h>
#include <cstddef>

namespace ManualMapper {
    bool MapDll(DWORD pid, const void* dllBytes, size_t dllSize);
}