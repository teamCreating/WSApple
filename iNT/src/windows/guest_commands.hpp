#pragma once

namespace mirror {
inline constexpr wchar_t marker[] = L"WSUAP.iOS.Frame.1";
inline constexpr unsigned command = 0x8000 + 0x531;
enum Action : unsigned { focus = 1, home, switcher, spotlight, controlCenter, power, hud,
                         smaller, larger, reset, standard };
}
