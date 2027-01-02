J device(W kind) {
    auto script = paths.bin / L"capabilities.py";
    try {
        if (!fs::exists(script) || !fs::exists(paths.python))
            return {{"status", "ProbeMissing"}};
        return J::parse(run(paths, paths.python, {L"-I", L"-B", L"-X", L"utf8", script, kind}, {}, {}, false,
                            12000, &closed));
    } catch (...) {
        return {{"status", "Failed"}};
    }
}
fire_and_forget probe() {
    auto hold = shared_from_this();
    if (scanning)
        co_return;
    scanning = true;
    find<Button>(L"Rescan").IsEnabled(false);
    text(L"DeviceSummary", tr(L"DeviceScan"));
    wchar_t cpu[256]{};
    DWORD n = sizeof(cpu);
    RegGetValueW(HKEY_LOCAL_MACHINE, LR"(HARDWARE\DESCRIPTION\System\CentralProcessor\0)",
                 L"ProcessorNameString", RRF_RT_REG_SZ, nullptr, cpu, &n);
    text(L"CpuName", W(L"CPU · ") + (*cpu ? cpu : L"x64"));
    try {
        J gpu, npu;
        co_await background([&] {
            auto other = std::async(std::launch::async, [this] { return device(L"gpu"); });
            npu = device(L"npu");
            gpu = other.get();
        });
        if (closed)
            co_return;
        auto displayDevice = [&](W prefix, J const &data) {
            auto status = wide(data.value("status", "Failed")), name = wide(data.value("name", ""));
            record(prefix + L": " + status);
            text(prefix + L"Name",
                 (prefix == L"Gpu" ? L"GPU · " : L"NPU · ") + (name.empty() ? tr(L"DeviceUnknown") : name));
            text(prefix + L"Details", tr(status == L"ProbeMissing" ? status : prefix + status));
            return tr(status == L"ProbeMissing" ? L"DeviceMissing" : L"Device" + status);
        };
        text(L"DeviceSummary", tr(L"DeviceStatus", {displayDevice(L"Gpu", gpu), displayDevice(L"Npu", npu)}));
    } catch (...) {
        if (!closed)
            notice(message(), Severity::Warning);
    }
    scanning = false;
    if (!closed)
        find<Button>(L"Rescan").IsEnabled(true);
}
W environmentInfo() {
    auto version = Windows::System::Profile::AnalyticsInfo::VersionInfo().DeviceFamilyVersion();
    auto v = std::stoull(W(version));
    return std::format(L"Launcher: {} (C++/WinRT)\nOS: Windows {}.{}.{}.{} x64", local, v >> 48,
                       (v >> 32) & 65535, (v >> 16) & 65535, v & 65535);
}
void issue() {
    W body = L"## Steps to reproduce\n1. \n\n## Expected behavior\n\n## Actual behavior\n\n## Environment\n" +
             environmentInfo();
    open(W(site) + L"/issues/new?title=%5BLauncher%5D%20&body=" + W(Uri::EscapeComponent(body)));
}
IAsyncAction exportFile() {
    if (!co_await confirm(tr(L"Export/Text"), tr(L"Privacy"), tr(L"Save"), tr(L"CancelExport")))
        co_return;
    auto chosen = co_await pick(L".zip");
    if (chosen.empty())
        co_return;
    Path path = chosen.c_str();
    progress(L"Exporting");
    W log = environmentInfo() + L"\n";
    for (auto &line : events)
        log += line + L"\n";
    co_await background([&] { exportLogs(path, paths.state, utf(log)); });
    notice(tr(L"Saved", {path}), Severity::Success);
}
fire_and_forget checkUpdates(bool manual) {
    if (checking)
        co_return;
    auto hold = shared_from_this();
    checking = true;
    auto item = find<MenuFlyoutItem>(L"CheckItem");
    item.IsEnabled(false);
    try {
        Release next;
        co_await background([&] { next = latest(local); });
        if (closed)
            co_return;
        release = next;
        auto bar = find<InfoBar>(L"UpdateNotice");
        display(L"InstallUpdate", next.newer && !next.url.empty() && !paths.packaged);
        bar.Message(next.newer ? tr(L"Available", {next.tag, local}) : tr(L"Current", {local}));
        bar.Severity(Severity::Informational);
        bar.IsOpen(manual || next.newer);
        if (manual)
            find<ScrollViewer>(L"Scroller").ScrollToVerticalOffset(0);
        if (next.newer) {
            if (busy)
                pending = true;
            else
                work(L"Update");
        }
    } catch (...) {
        if (closed)
            co_return;
        record(message());
        if (manual)
            notice(tr(L"Failed"), Severity::Warning);
    }
    checking = false;
    item.IsEnabled(true);
}
IAsyncAction offer() {
    auto currentRelease = release;
    auto info = tr(L"Available", {release.tag, local});
    if (release.url.empty() || paths.packaged) {
        if (co_await confirm(tr(L"NewVersion"), info, tr(L"ReleaseLink/Content"), tr(L"Later")))
            command(L"Release");
        co_return;
    }
    if (active || booting) {
        notice(tr(L"EndSessions"), Severity::Warning);
        co_return;
    }
    bool full = !release.launcher && fs::exists(paths.root / L"SHA256SUMS.txt") &&
                !fs::exists(paths.root / L".git") && !fs::exists(paths.root / L"Cargo.toml");
    auto prompt = tr(full ? L"FullUpdate" : L"LauncherUpdate",
                     {release.tag, std::format(L"{:.1f}", release.size / 1048576.)});
    if (!co_await confirm(tr(L"NewVersion"), info + L"\n\n" + prompt, tr(L"Update/Content"), tr(L"Later")))
        co_return;
    progress(L"UpdateDownload", 0, 100);
    find<Button>(L"Cancel").Content(box_value(tr(L"CancelExport")));
    display(L"Cancel", true);
    auto report = reporter();
    co_await background([&] { update(paths, currentRelease, full, report, cancel); });
    restart = true;
}
