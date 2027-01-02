// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "composition_layers.hpp"
#include <cwchar>

namespace iuwp {
// An owned window stays above DirectComposition without touching guest textures.
struct PerformanceHud {
    static constexpr UINT_PTR timer = 5;
    HWND popup = nullptr;
    ULONGLONG since = 0;
    unsigned frames = 0;
    bool pending = false;
    const wchar_t* backend = L"--";

    static LRESULT CALLBACK procedure(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
        if (msg == WM_NCHITTEST) return HTTRANSPARENT;
        if (msg != WM_PAINT) return DefWindowProcW(hwnd, msg, w, l);
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        RECT bounds{};
        GetClientRect(hwnd, &bounds);
        SetDCBrushColor(dc, RGB(15, 20, 28));
        FillRect(dc, &bounds, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(174, 250, 216));
        int unit = MulDiv(14, GetDpiForWindow(hwnd), 96);
        HFONT font = CreateFontW(-unit, 0, 0, 0, FW_MEDIUM, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 0, 0, ANTIALIASED_QUALITY, FIXED_PITCH, L"Consolas");
        auto old = SelectObject(dc, font);
        wchar_t text[128]{};
        GetWindowTextW(hwnd, text, 128);
        bounds.left += unit * 3 / 4;
        bounds.top += unit / 2;
        DrawTextW(dc, text, -1, &bounds, DT_LEFT | DT_NOPREFIX);
        SelectObject(dc, old);
        DeleteObject(font);
        EndPaint(hwnd, &ps);
        return 0;
    }

    void place(HWND owner) const {
        if (!popup || IsIconic(GetAncestor(owner, GA_ROOT)) || !IsWindowVisible(owner)) return;
        POINT origin{};
        ClientToScreen(owner, &origin);
        int dpi = GetDpiForWindow(owner);
        int inset = MulDiv(10, dpi, 96);
        SetWindowPos(popup, nullptr, origin.x + inset, origin.y + inset,
                     MulDiv(232, dpi, 96), MulDiv(52, dpi, 96),
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
    }

    void toggle(HWND owner) {
        if (popup) {
            KillTimer(owner, timer);
            DestroyWindow(popup);
            *this = {};
            return;
        }
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"iUWP.PerformanceHud";
        wc.lpfnWndProc = procedure;
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return;
        popup = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW,
            wc.lpszClassName, L"FPS --      VRAM --", WS_POPUP, 0, 0, 0, 0, owner, nullptr, wc.hInstance, nullptr);
        if (!popup) return;
        since = GetTickCount64();
        if (!SetLayeredWindowAttributes(popup, 0, 225, LWA_ALPHA) || !SetTimer(owner, timer, 1000, nullptr)) {
            toggle(owner);
            return;
        }
        place(owner);
    }

    void sample(const CompositionLayers& composition, const Frame& image) {
        auto now = GetTickCount64();
        if (!popup || now <= since) return;
        wchar_t memory[32] = L"--";
        if (auto bytes = composition.localMemoryUsage())
            std::swprintf(memory, 32, L"%llu MiB", static_cast<unsigned long long>(*bytes >> 20));
        wchar_t text[128]{};
        std::swprintf(text, 128, L"%.1f FPS    VRAM %ls\n%ls     %u × %u",
                      frames * 1000.0 / (now - since), memory, backend, image.width, image.height);
        frames = 0;
        since = now;
        SetWindowTextW(popup, text);
        InvalidateRect(popup, nullptr, FALSE);
    }
};
}
