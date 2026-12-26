#include "WinConsole.h"

#include <windows.h>

#include <cstdio>

namespace fv::app {

namespace {
bool redirected(DWORD stream) {
    const HANDLE handle = GetStdHandle(stream);
    return handle != nullptr && handle != INVALID_HANDLE_VALUE && GetFileType(handle) != FILE_TYPE_UNKNOWN;
}
} // namespace

void attachParentConsole() {
    // Looked at first: attaching sets the handles that are missing.
    const bool out = redirected(STD_OUTPUT_HANDLE);
    const bool err = redirected(STD_ERROR_HANDLE);
    if ((out && err) || !AttachConsole(ATTACH_PARENT_PROCESS)) return;
    std::FILE* file = nullptr;
    if (!out) freopen_s(&file, "CONOUT$", "w", stdout);
    if (!err) freopen_s(&file, "CONOUT$", "w", stderr);
}

} // namespace fv::app
