#pragma once
#include "guest_commands.hpp"
#include <windows.h>
#include <string>
#include <stdexcept>

namespace mirror {
// Start only for sessions requested by the native launcher. The frame advertises
// readiness after its WinUI title bar and client bounds have been initialized.
struct Frame {
    HWND handle{};
    DWORD pid{};
    HANDLE process{};
    ~Frame() {
        if (process) {
            if (handle && WaitForSingleObject(process, 0) == WAIT_TIMEOUT)
                PostMessageW(handle, WM_CLOSE, 0, 0);
            CloseHandle(process);
        }
    }
    HWND open(bool system, int width, int height) {
        wchar_t path[32768];
        auto n = GetEnvironmentVariableW(L"WSUAP_WINDOW_HOST", path, 32768);
        if (!n) return nullptr;
        if (n >= 32768 || !std::wstring_view(path).ends_with(L"\\WSUAP.Launcher.exe"))
            throw std::runtime_error("Invalid WinUI window host");
        auto args = L"\"" + std::wstring(path) + L"\" --ios-window " + std::to_wstring(GetCurrentProcessId()) +
                    (system ? L" system " : L" app ") + std::to_wstring(width) + L" " + std::to_wstring(height);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(path, args.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
            throw std::runtime_error("Cannot start WinUI window host");
        CloseHandle(pi.hThread);
        process = pi.hProcess;
        pid = pi.dwProcessId;
        AllowSetForegroundWindow(pid);
        auto deadline = GetTickCount64() + 15000;
        while (GetTickCount64() < deadline && WaitForSingleObject(process, 20) == WAIT_TIMEOUT) {
            HWND candidate{};
            while ((candidate = FindWindowExW(nullptr, candidate, nullptr, nullptr))) {
                DWORD owner{};
                GetWindowThreadProcessId(candidate, &owner);
                if (owner == pid && GetPropW(candidate, marker)) return handle = candidate;
            }
        }
        throw std::runtime_error("WinUI window host did not become ready");
    }
};
}
