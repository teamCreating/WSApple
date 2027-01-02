// One WinUI dispatcher per session. The renderer stays on its own UI thread
// so its existing DirectComposition, text input and drag targets share an HWND.
struct GuestWindow {
    Window window;
    TitleBar bar;
    MenuFlyout menu;
    DispatcherTimer watch;
    winrt::handle owner;
    DWORD pid{};
    HWND frame{}, surface{};
    int width{}, height{};
    bool minimized{};
    unsigned selected{mirror::focus};
    ULONGLONG deadline{};

    int header() const { return MulDiv(48, GetDpiForWindow(frame), 96); }
    bool attached() const {
        DWORD actual{};
        return surface && GetWindowThreadProcessId(surface, &actual) && actual == pid &&
               GetParent(surface) == frame;
    }
    void send(unsigned action) {
        if (attached()) PostMessageW(surface, mirror::command, action, 0);
    }
    void arrange() {
        if (!attached()) return;
        RECT client{};
        GetClientRect(frame, &client);
        int top = header();
        bool iconic = IsIconic(frame) != FALSE;
        if (!iconic)
            SetWindowPos(surface, HWND_TOP, 0, top, client.right, std::max(1L, client.bottom - top),
                         SWP_NOACTIVATE | SWP_ASYNCWINDOWPOS);
        if (minimized != iconic) {
            minimized = iconic;
            PostMessageW(surface, WM_SIZE, iconic ? SIZE_MINIMIZED : SIZE_RESTORED, 0);
        }
        PostMessageW(surface, WM_MOVE, 0, 0);
    }
    void resize(unsigned action) {
        if (IsZoomed(frame)) ShowWindow(frame, SW_RESTORE);
        MONITORINFO monitor{sizeof(MONITORINFO)};
        if (!GetMonitorInfoW(MonitorFromWindow(frame, MONITOR_DEFAULTTONEAREST), &monitor)) return;
        RECT outer{}, client{};
        GetWindowRect(frame, &outer);
        GetClientRect(frame, &client);
        auto work = monitor.rcWork;
        auto dw = outer.right - outer.left - client.right;
        auto dh = outer.bottom - outer.top - client.bottom + header();
        int w = width, h = height;
        if (surface && (client.right > client.bottom - header()) != (w > h)) std::swap(w, h);
        double scale = 1;
        if (action == mirror::larger || action == mirror::smaller)
            scale = double(client.right) / w * (action == mirror::larger ? 1.15 : 1 / 1.15);
        if (action == mirror::reset) scale = GetDpiForWindow(frame) / 96.;
        scale = std::min({std::max(scale, 260. / w), double(work.right - work.left - dw) / w,
                          double(work.bottom - work.top - dh) / h});
        LONG cx = LONG(w * scale) + dw, cy = LONG(h * scale) + dh;
        LONG x = surface ? (outer.left + outer.right - cx) / 2 : (work.left + work.right - cx) / 2;
        LONG y = surface ? (outer.top + outer.bottom - cy) / 2 : (work.top + work.bottom - cy) / 2;
        SetWindowPos(frame, nullptr, std::clamp(x, work.left, work.right - cx),
                     std::clamp(y, work.top, work.bottom - cy), cx, cy, SWP_NOACTIVATE | SWP_NOZORDER);
    }
    static LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
        auto self = reinterpret_cast<GuestWindow *>(data);
        if (msg == mirror::command && w >= mirror::smaller && w <= mirror::standard) {
            if (GetForegroundWindow() == hwnd) self->resize(unsigned(w));
            return 0;
        }
        if (msg == WM_CLOSE && self->attached()) {
            PostMessageW(self->surface, WM_CLOSE, 0, 0);
            return 0;
        }
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, proc, id);
        auto result = DefSubclassProc(hwnd, msg, w, l);
        if (msg == WM_SIZE || msg == WM_MOVE || msg == WM_DPICHANGED) self->arrange();
        if (msg == WM_ACTIVATE && LOWORD(w) != WA_INACTIVE) self->send(mirror::focus);
        return result;
    }
    void tick() {
        if (!surface) {
            surface = FindWindowExW(frame, nullptr, L"iUWP.Desktop", nullptr);
            if (attached()) {
                arrange();
                send(mirror::focus);
            }
        }
        if (WaitForSingleObject(owner.get(), 0) != WAIT_TIMEOUT ||
            (!attached() && (surface || GetTickCount64() >= deadline))) {
            watch.Stop();
            window.Close();
            return;
        }
        wchar_t name[512]{};
        if (attached() && GetWindowTextW(surface, name, 512) && window.Title() != name) {
            window.Title(name);
            bar.Title(name);
        }
    }
    void start(DWORD process, bool system, int w, int h) {
        pid = process;
        width = w;
        height = h;
        owner.attach(OpenProcess(SYNCHRONIZE, FALSE, pid));
        if (!owner) {
            Application::Current().Exit();
            return;
        }
        check_hresult(window.as<IWindowNative>()->get_WindowHandle(&frame));
        window.Title(L"iOS");
        window.SystemBackdrop(Media::MicaBackdrop());
        window.ExtendsContentIntoTitleBar(true);
        bar.Title(L"iOS");
        bar.Height(48);
        bar.MinHeight(0);
        bar.VerticalAlignment(VerticalAlignment::Top);
        DropDownButton button;
        FontIcon glyph;
        glyph.Glyph(L"\uE712");
        button.Content(glyph);
        AutomationProperties::SetAutomationId(button, L"GuestActions");
        AutomationProperties::SetName(button, tr(L"GuestActions"));
        ToolTipService::SetToolTip(button, box_value(tr(L"GuestActions")));
        menu.ShouldConstrainToRootBounds(false);
        auto item = [this](const wchar_t *key, const wchar_t *shortcut, unsigned action) {
            MenuFlyoutItem entry;
            entry.Text(tr(key));
            entry.KeyboardAcceleratorTextOverride(shortcut);
            AutomationProperties::SetAutomationId(entry, key);
            entry.Click([this, action](auto &&, auto &&) {
                selected = action;
            });
            menu.Items().Append(entry);
        };
        if (system) {
            item(L"GuestHome", L"Ctrl+1", mirror::home);
            item(L"GuestSwitcher", L"Ctrl+2", mirror::switcher);
            item(L"GuestSearch", L"Ctrl+3", mirror::spotlight);
            item(L"GuestControl", L"Ctrl+4", mirror::controlCenter);
            item(L"GuestSwipe", L"F8", mirror::home);
            item(L"GuestPower", L"F9", mirror::power);
            menu.Items().Append(MenuFlyoutSeparator());
        }
        item(L"GuestLarger", L"Ctrl++", mirror::larger);
        item(L"GuestSmaller", L"Ctrl+-", mirror::smaller);
        item(L"GuestReset", L"Ctrl+0", mirror::reset);
        item(L"GuestStandard", L"Ctrl+9", mirror::standard);
        menu.Items().Append(MenuFlyoutSeparator());
        item(L"GuestHud", L"F7", mirror::hud);
        // Wait for the flyout to return focus before scheduling guest input.
        menu.Closed([this](auto &&, auto &&) {
            auto action = std::exchange(selected, unsigned(mirror::focus));
            if (action >= mirror::smaller) {
                resize(action);
                send(mirror::focus);
            } else send(action);
        });
        button.Flyout(menu);
        bar.RightHeader(button);
        Grid root;
        root.Children().Append(bar);
        window.Content(root);
        window.SetTitleBar(bar);
        check_bool(SetWindowSubclass(frame, proc, 1, reinterpret_cast<DWORD_PTR>(this)));
        window.Closed([this](auto &&, auto &&) {
            RemovePropW(frame, mirror::marker);
            watch.Stop();
        });
        resize(mirror::reset);
        window.Activate();
        check_bool(SetPropW(frame, mirror::marker, reinterpret_cast<HANDLE>(INT_PTR(header()))));
        deadline = GetTickCount64() + 15000;
        watch.Interval(150ms);
        watch.Tick([this](auto &&, auto &&) { tick(); });
        watch.Start();
    }
};
