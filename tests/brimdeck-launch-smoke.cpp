#include <windows.h>
#include <cstdio>
#include <filesystem>
#include <string>

#include "../features/BrimDeckLauncher.h"

int wmain(int argc, wchar_t** argv)
{
    wchar_t path[32768] = {};
    const DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (length == 0 || length >= ARRAYSIZE(path)) return 1;
    const auto directory = std::filesystem::path(path).parent_path();
    const auto marker = directory / L"launch-ok.txt";
    if (argc == 2 && std::wstring(argv[1]) == L"--fpsoverlay-companion") {
        HANDLE file = CreateFileW(marker.c_str(), GENERIC_WRITE, 0, nullptr,
                                  CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return 2;
        const char payload[] = "shell launch succeeded";
        DWORD written = 0;
        const bool ok = WriteFile(file, payload, sizeof(payload) - 1, &written, nullptr) &&
                        written == sizeof(payload) - 1;
        CloseHandle(file);
        return ok ? 0 : 3;
    }
    if (std::filesystem::exists(marker)) return 4;
    const HRESULT missing = BrimDeckLauncher::Open(directory / L"missing.exe");
    if (missing != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) return 5;
    const HRESULT result = BrimDeckLauncher::Open(path);
    if (FAILED(result)) {
        std::printf("Shell launch failed: 0x%08lX\n", static_cast<unsigned long>(result));
        return 6;
    }
    for (int i = 0; i < 100; ++i) {
        if (std::filesystem::exists(marker)) {
            std::puts("Shell launch and Unicode path passed");
            return 0;
        }
        Sleep(100);
    }
    std::puts("Shell accepted request but fixture did not start");
    return 7;
}
