// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the private window handlers without opening a visible application.
#include "../src/windows/desktop.cpp"

#define CHECK(expr) do { if (!(expr)) { std::fprintf(stderr, "desktop input line %d\n", __LINE__); return 1; } } while (false)

int main() {
    iuwp::Desktop desktop;
    desktop.window = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 320, 240,
                                   nullptr, nullptr, desktop.instance, nullptr);
    CHECK(desktop.window);
    desktop.usesUIKit = true;
    desktop.image.width = 320;
    desktop.image.height = 180;
    auto& hud = desktop.hud;
    CHECK(!hud.popup);
    hud.toggle(desktop.window);
    CHECK(hud.popup && GetWindow(hud.popup, GW_OWNER) == desktop.window);
    CHECK(SendMessageW(hud.popup, WM_NCHITTEST, 0, 0) == HTTRANSPARENT);
    hud.frames = 60;
    hud.since = GetTickCount64() - 1000;
    hud.sample(desktop.composition, desktop.image);
    wchar_t label[128]{};
    CHECK(GetWindowTextW(hud.popup, label, 128));
    CHECK(!hud.frames && wcsstr(label, L"FPS") && wcsstr(label, L"VRAM --") && wcsstr(label, L"320 × 180"));
    hud.toggle(desktop.window);
    CHECK(!hud.popup);
    // A resident drawable has no CPU pixels. No handler should dereference its handle.
    desktop.image.sharedTexture = std::make_shared<int>(0);
    desktop.image.metalDrawable = true;
    desktop.mouse(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(160, 10));
    CHECK(desktop.pointers.empty());
    desktop.mouse(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(160, 120));
    desktop.mouse(WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(180, 120));
    desktop.mouse(WM_LBUTTONUP, 0, MAKELPARAM(180, 120));
    for (auto phase : {IUWP_POINTER_DOWN, IUWP_POINTER_MOVE, IUWP_POINTER_UP}) {
        auto event = desktop.pointers.poll();
        CHECK(event && event->phase == phase);
        CHECK(std::abs(event->y - .5f) < .01f);
    }
    desktop.character(WM_CHAR, L'a', 1);
    auto text = desktop.pointers.pollInput();
    CHECK(text && text->key == IUWP_KEY_TEXT && text->length == 1 && text->text[0] == 'a');
    desktop.closing = true;
    desktop.mouse(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(160, 120));
    desktop.character(WM_CHAR, L'b', 1);
    CHECK(desktop.pointers.empty());
    return 0;
}
