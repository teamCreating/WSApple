Paths paths;
J dev = defaults();
Release release;
W local = version(paths.bin / L"WSUAP.Launcher.exe");
Path image;
std::atomic_bool cancel{}, closed{};
bool canBoot{}, scanning{}, checking{}, pending{}, restart{};
int active{};
uint64_t epoch{}, started{}, extracted{};
DispatcherTimer timer;
std::deque<W> events;
using Severity = InfoBarSeverity;
void record(W text) {
    if (events.size() >= 1000)
        events.pop_front();
    events.push_back(stamp() + L" " + text);
}
void notice(W value = L"", Severity severity = Severity::Informational) {
    auto bar = find<InfoBar>(L"Notice");
    bar.Severity(severity);
    bar.Message(value);
    bar.IsOpen(!value.empty());
    if (!value.empty())
        record(value);
}
void text(W key, W value) {
    find<TextBlock>(key).Text(value);
}
void display(W key, bool on) {
    visible(find<UIElement>(key), on);
}
HWND hwnd() {
    HWND h{};
    check_hresult(window.as<IWindowNative>()->get_WindowHandle(&h));
    return h;
}
void progress(W key, uint64_t n = 0, uint64_t total = 0) {
    if (key == L"ImageServices")
        n = extracted += n;
    W detail;
    if (key == L"ImageServices" && n)
        detail = tr(L"Extracted", {std::to_wstring(n)});
    else if (total && key != L"UpdateDownload")
        detail = key == L"ImageDownload" || key == L"ImageHash" || key == L"IpaHash"
                     ? std::format(L"  ·  {:.1f} / {:.1f} MiB", n / 1048576., total / 1048576.)
                     : std::format(L"  ·  {} / {}", n, total);
    text(L"ProgressLabel", tr(key) + detail);
    auto bar = find<ProgressBar>(L"Progress");
    bar.IsIndeterminate(!total);
    bar.Value(total ? std::min(100., 100. * n / total) : 0);
    text(L"ProgressValue", total ? std::format(L"{:.1f}%", bar.Value()) : L"");
    display(L"ProgressPanel", true);
    if (!timer.IsEnabled()) {
        started = GetTickCount64();
        text(L"Elapsed", L"00:00");
        timer.Start();
    }
}
Report reporter() {
    return [weak = weak_from_this(), queue = window.DispatcherQueue(), id = epoch](S key, uint64_t n,
                                                                                   uint64_t total) {
        queue.TryEnqueue([weak, key, n, total, id] {
            if (auto self = weak.lock(); self && !self->closed && self->busy && id == self->epoch)
                self->progress(wide(key), n, total);
        });
    };
}
void configure() {
    auto settings = dev["Enabled"] ? dev : defaults();
    text(L"BootSummary", tr(L"Profile_" + wide(settings["ServiceProfile"])));
    text(L"BootDetails", dev["Enabled"] ? tr(L"BootSummaryFormat", {tr(L"Output_" + wide(dev["Output"])),
                                                                    tr(L"Dev_" + wide(dev["GpuMode"])),
                                                                    wide(dev["ProcessLimit"].dump())})
                                        : tr(L"BootDefaultHint"));
    text(L"DeveloperNetwork",
         tr(L"DevAccess", {tr(L"Dev_" + wide(dev["SystemNetwork"])), tr(L"Dev_" + wide(dev["AppNetwork"]))}));
    display(L"DeveloperBadge", dev["Enabled"]);
    display(L"CompatibilityClock", !dev["Enabled"]);
}
void refreshState() {
    bool installed = !paths.system.empty();
    state(busy, installed, booting);
    text(L"HomeCreate", tr(installed ? L"HomeSystem" : L"HomePick"));
    text(L"HomeImport", tr(installed ? L"HomeApps" : L"HomeFolder"));
    find<FontIcon>(L"PrimaryIcon").Glyph(installed ? L"\uE768" : L"\uE8E5");
    find<FontIcon>(L"SecondaryIcon").Glyph(installed ? L"\uECAA" : L"\uE8B7");
    text(L"SystemPath", paths.system);
    text(L"LibraryPath", paths.library);
    text(L"Target", paths.storage);
    bool runtime = fs::exists(paths.host) && fs::exists(paths.python) &&
                   fs::exists(paths.root / L"iNT/build/Runtime/iUWPUIKit.dylib") &&
                   fs::exists(paths.root / L"iNT/tools/ipa.py");
    text(L"ModeDetails", tr(!runtime     ? L"DeviceRuntime"
                            : !installed ? L"DeviceSetup"
                            : canBoot    ? L"DeviceModes"
                                         : L"DeviceApps"));
    auto boot = find<Button>(L"Boot");
    boot.IsEnabled(canBoot && !booting && !busy);
    boot.Content(box_value(booting ? L"系统运行中" : L"启动系统"));
    find<CheckBox>(L"CompatibilityClock").IsEnabled(!booting);
    find<Button>(L"InstallUpdate").IsEnabled(!busy);
    find<StackPanel>(L"Body").IsHitTestVisible(!busy);
    display(L"BootState", !canBoot);
    text(L"BootState", L"此目录缺少启动资源。请从固件库安装完整固件，或使用应用模式。");
}
void applyLogo(W id, W name) {
    find<Image>(L"Brand").Source(logo(paths, id));
    window.AppWindow().SetIcon((paths.bin / L"Assets" / (id + L".ico")).wstring());
    AutomationProperties::SetName(find<Image>(L"Brand"), L"WSUAP · " + name);
}
void logos() {
    auto file = paths.state / L"logo.txt";
    W currentLogo;
    try {
        if (fs::exists(file))
            currentLogo = wide(read(file));
    } catch (...) {
    }
    int index = 0;
    for (auto [id, name] : std::vector<std::pair<W, W>>{{L"wsuap-logo", L"笑脸窗口"},
                                                        {L"wsuap-logo-retro", L"复古电脑"},
                                                        {L"wsuap-logo-phone", L"活力手机"},
                                                        {L"wsuap-logo-cube", L"蓝绿立方"}}) {
        if (!index || id == currentLogo)
            applyLogo(id, name);
        Button b;
        StackPanel panel;
        Image art;
        art.Source(logo(paths, id));
        art.Width(80);
        art.Height(80);
        panel.Children().Append(art);
        panel.Children().Append(label(name));
        b.Content(panel);
        AutomationProperties::SetName(b, name);
        Grid::SetColumn(b, index % 2);
        Grid::SetRow(b, index / 2);
        ++index;
        b.Click([this, id, name, file](auto &&, auto &&) {
            try {
                save(file, utf(id));
                applyLogo(id, name);
                find<Flyout>(L"LogoMenu").Hide();
            } catch (...) {
                notice(message(), Severity::Error);
            }
        });
        find<Grid>(L"LogoChoices").Children().Append(b);
    }
}
ContentDialog dialog(W title, W action, W close = L"取消") {
    ContentDialog d;
    d.XamlRoot(root.XamlRoot());
    d.Title(box_value(title));
    d.PrimaryButtonText(action);
    d.CloseButtonText(close);
    d.DefaultButton(ContentDialogButton::Close);
    return d;
}
IAsyncOperation<bool> confirm(W title, W content, W action, W close = L"取消") {
    auto d = dialog(title, action, close);
    d.Content(box_value(content));
    co_return (co_await d.ShowAsync()) == ContentDialogResult::Primary;
}
IAsyncOperation<hstring> pick(W kind) {
    if (kind == L"folder") {
        FolderPicker p;
        p.FileTypeFilter().Append(L"*");
        check_hresult(p.as<IInitializeWithWindow>()->Initialize(hwnd()));
        auto folder = co_await p.PickSingleFolderAsync();
        if (folder)
            co_return folder.Path();
    } else if (kind == L".zip") {
        FileSavePicker p;
        check_hresult(p.as<IInitializeWithWindow>()->Initialize(hwnd()));
        p.SuggestedFileName(L"WSUAP-" + stamp());
        auto types = single_threaded_vector<hstring>();
        types.Append(L".zip");
        p.FileTypeChoices().Insert(L"ZIP", types);
        auto file = co_await p.PickSaveFileAsync();
        if (file)
            co_return file.Path();
    } else {
        FileOpenPicker p;
        p.FileTypeFilter().Append(kind);
        check_hresult(p.as<IInitializeWithWindow>()->Initialize(hwnd()));
        auto file = co_await p.PickSingleFileAsync();
        if (file)
            co_return file.Path();
    }
    co_return hstring{};
}
IAsyncAction use(Path path, bool initial = false) {
    progress(L"ImageVerify");
    co_await background([&] {
        if (!path.is_absolute() || !fs::is_directory(path))
            throw std::runtime_error("找不到系统目录，请重新选择。");
        if (!fs::exists(paths.python) || !fs::exists(paths.host) ||
            !fs::exists(paths.root / L"iNT/build/Runtime/iUWPUIKit.dylib"))
            throw std::runtime_error("运行组件不完整，请运行 ./build.ps1 -Launcher。");
        run(paths, paths.host, {L"--check-system", path});
        save(paths.state / L"system.txt", utf(path));
    });
    paths.system = path;
    canBoot = true;
    for (auto item : {L"StaticTrustCache", L"sbin/launchd", L"System/Library/xpc/launchd.plist",
                      L"System/Library/CoreServices/SpringBoard.app/SpringBoard"})
        if (!fs::exists(path / item))
            canBoot = false;
    if (!initial)
        show(L"Modes");
}
void chooseImage(Path file) {
    image = file;
    text(L"ImageState", image.empty() ? tr(L"SpaceNoImage") : L"已选择固件");
    text(L"ImagePath", image.empty() ? tr(L"SpaceSelectImage") : file.wstring());
    find<Button>(L"Install").IsEnabled(!image.empty());
    find<Button>(L"Fetch").ClearValue(FrameworkElement::StyleProperty());
}
IAsyncAction location() {
    auto path = co_await pick(L"folder");
    if (path.empty())
        co_return;
    auto dir = Path(path.c_str()) / L"WSUAP";
    fs::create_directories(dir);
    save(paths.state / L"storage.txt", utf(dir));
    paths.storage = dir;
    text(L"Target", dir);
}
#include "Jit.inl"
#include "Library.inl"
#include "Support.inl"
#include "Space.inl"
IAsyncAction perform(W key, W id, W name) {
    if (key == L"Ready") {
        configure();
        paths.load();
        setupJit();
        try {
            if (fs::exists(paths.state / L"developer.json")) {
                dev = loadSettings(J::parse(read(paths.state / L"developer.json")));
                configure();
            }
        } catch (...) {
            notice(tr(L"DevLoadError"), Severity::Warning);
        }
        Path initial = paths.system;
        paths.system.clear();
        if (!initial.empty())
            try {
                co_await use(initial, true);
            } catch (...) {
                show(L"Setup");
                throw;
            }
        if (auto folder = env(L"WSUAP_UPDATE_FAILED"); !folder.empty()) {
            SetEnvironmentVariableW(L"WSUAP_UPDATE_FAILED", nullptr);
            notice(tr(L"Rollback") + L" " + folder, Severity::Error);
        }
    } else if (key == L"PickSystem") {
        auto folder = co_await pick(L"folder");
        if (!folder.empty())
            co_await use(Path(folder.c_str()));
    } else if (key == L"PickStorage")
        co_await location();
    else if (key == L"PickImage") {
        auto path = co_await pick(L".ipsw");
        if (!path.empty())
            chooseImage(path.c_str());
    } else if (key == L"Fetch") {
        progress(L"Connecting");
        display(L"Cancel", true);
        auto report = reporter();
        Path file;
        co_await background([&] { file = firmware(paths.storage, report, cancel); });
        chooseImage(file);
        notice(L"校验通过，可以开始安装。", Severity::Success);
    } else if (key == L"Install") {
        auto dest = paths.destination();
        if (fs::exists(dest)) {
            dest += L"-" + svc::guid().substr(0, 8);
            if (!co_await confirm(L"另行安装", L"保留原有系统并安装到 " + dest.wstring() + L"？", L"安装"))
                co_return;
        }
        progress(L"ImageCheck");
        auto report = reporter();
        co_await background([&] {
            run(paths, paths.shell(),
                {L"-NoProfile", L"-NonInteractive", L"-File", paths.root / L"launcher/install.ps1", L"-Ipsw",
                 image, L"-Destination", dest},
                {}, report);
        });
        co_await use(dest);
        notice(L"系统已验证，请选择启动模式。", Severity::Success);
    } else if (key == L"Developer") {
        Editor editor(dev);
        editor.dialog.XamlRoot(root.XamlRoot());
        if ((co_await editor.dialog.ShowAsync()) == ContentDialogResult::Primary) {
            auto saved = editor.settings;
            saved.erase("GuestEnv");
            saved.erase("SystemEnv");
            save(paths.state / L"developer.json", saved.dump(2));
            dev = editor.settings;
            configure();
            notice(tr(L"DevSaved"), Severity::Success);
        }
    } else if (key == L"Apps" || key == L"OpenApps" || key == L"RefreshApps")
        co_await library();
    else if (key == L"AddApp" || key == L"Remove")
        co_await changeApp(key, id, name);
    else if (key == L"Storage")
        co_await storage();
    else if (key == L"Export")
        co_await exportFile();
    else if (key == L"Update")
        co_await offer();
}
fire_and_forget work(W key, W id = {}, W name = {}) {
    auto hold = shared_from_this();
    if (busy || closed)
        co_return;
    busy = true;
    cancel = false;
    ++epoch;
    extracted = 0;
    record(key);
    notice();
    refreshState();
    try {
        co_await perform(key, id, name);
    } catch (...) {
        notice(cancel ? tr(L"Cancelled") : message(), cancel ? Severity::Informational : Severity::Error);
    }
    busy = false;
    display(L"ProgressPanel", false);
    display(L"Cancel", false);
    timer.Stop();
    find<Button>(L"Cancel").Content(box_value(L"暂停下载"));
    refreshState();
    if (restart)
        window.Close();
    else if (pending) {
        pending = false;
        work(L"Update");
    }
}
void command(W key) {
    if (key == L"Welcome" || key == L"Modes" || key == L"Setup" || key == L"Preferences") {
        notice();
        return;
    }
    if (key == L"Check") {
        checkUpdates(true);
        return;
    }
    if (key == L"Release") {
        open(W(site) + L"/releases/latest");
        return;
    }
    if (key == L"Issue") {
        issue();
        return;
    }
    if (key == L"Boot") {
        session();
        return;
    }
    if (key == L"Rescan") {
        probe();
        return;
    }
    if (key == L"Cancel") {
        cancel = true;
        return;
    }
    work(key);
}
void bind() {
    timer.Interval(1s);
    timer.Tick([this](auto &&, auto &&) {
        auto s = (GetTickCount64() - started) / 1000;
        text(L"Elapsed", std::format(L"{:02}:{:02}:{:02}", s / 3600, s / 60 % 60, s % 60));
    });
    window.AppWindow().Closing([this](auto &&, auto &&args) {
        if (busy) {
            args.Cancel(true);
            notice(L"请等待当前操作完成，下载可以暂停。");
        }
    });
    window.Closed([this](auto &&, auto &&) {
        closed = true;
        timer.Stop();
    });
    for (auto [id, action] : std::map<W, W>{{L"CheckItem", L"Check"},
                                            {L"ReleasesMenu", L"Release"},
                                            {L"StorageMenu", L"Storage"},
                                            {L"DeveloperItem", L"Developer"},
                                            {L"ExportMenu", L"Export"},
                                            {L"IssueMenu", L"Issue"}})
        find<MenuFlyoutItem>(id).Click([this, action](auto &&, auto &&) { command(action); });
    std::map<W, W> actions{{L"DeveloperSettings", L"Developer"}, {L"DeveloperBadge", L"Developer"},
                           {L"StorageSettings", L"Storage"},     {L"ManageStorage", L"Storage"},
                           {L"CheckSettings", L"Check"},         {L"ReleaseLink", L"Release"},
                           {L"InstallUpdate", L"Update"}};
    for (W key : {L"PickSystem", L"PickStorage", L"PickImage", L"Fetch", L"Install", L"Boot", L"OpenApps",
                  L"RefreshApps", L"AddApp", L"Rescan", L"Cancel"})
        actions[key] = key;
    for (auto [id, action] : actions)
        find<Primitives::ButtonBase>(id).Click([this, action](auto &&, auto &&) { command(action); });
    find<TextBox>(L"Search").TextChanged([this](auto &&, auto &&) { filter(); });
    logos();
    root.Loaded([this](auto &&, auto &&) {
        if (epoch)
            return;
        busy = false;
        work(L"Ready");
        probe();
        checkUpdates(false);
    });
}
