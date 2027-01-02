S ipa(Args args, Plan plan = {}, Report report = {}, bool duplicate = false) {
    Args cli{L"-B", L"-X", L"utf8", L"iNT/tools/ipa.py", L"--library", paths.library};
    cli.insert(cli.end(), args.begin(), args.end());
    return run(paths, paths.python, cli, plan, report, duplicate);
}
fire_and_forget session(W id = {}, Button runButton = nullptr) {
    auto hold = shared_from_this();
    bool system = id.empty();
    if (busy || (system && (!canBoot || booting)))
        co_return;
    if (!jitAvailable(jit)) {
        notice(tr(L"JitMissing", {tr(L"Jit_" + jit)}), Severity::Error);
        co_return;
    }
    if (system) {
        booting = true;
        refreshState();
    } else {
        ++active;
        runButton.IsEnabled(false);
    }
    try {
        auto rootPath = paths.system;
        auto settings = dev;
        record(L"JIT: " + jit);
        bool compat = checked(find<CheckBox>(L"CompatibilityClock"));
        Plan plan;
        if (system) {
            auto dir = paths.state / L"SystemData";
            fs::create_directories(dir);
            plan = systemPlan(settings, rootPath, dir / wide(hash(rootPath)), compat);
            plan.vars[L"WSUAP_JIT_BACKEND"] = jit;
            plan.vars[L"WSUAP_WINDOW_HOST"] = (paths.bin / L"WSUAP.Launcher.exe").wstring();
            record(L"Starting system: " +
                   wide(settings["Enabled"] ? settings["ServiceProfile"] : J("idroid")));
            co_await background([&] {
                run(paths, paths.shell(),
                    {L"-NoProfile", L"-NonInteractive", L"-File", paths.root / L"wsapple.ps1"}, plan);
            });
            if (!closed)
                notice(plan.capture.empty() ? tr(L"BootEnded") : tr(L"BootCapture", {plan.capture}));
        } else {
            plan = appPlan(settings, rootPath, id);
            plan.vars[L"WSUAP_JIT_BACKEND"] = jit;
            plan.vars[L"WSUAP_WINDOW_HOST"] = (paths.bin / L"WSUAP.Launcher.exe").wstring();
            apartment_context ui;
            auto task = background([&] { ipa({}, plan); });
            co_await resume_after(1500ms);
            co_await ui;
            if (!closed)
                runButton.IsEnabled(true);
            co_await task;
        }
    } catch (...) {
        if (!closed)
            notice(message(), Severity::Error);
    }
    if (system) {
        booting = false;
        if (!closed)
            refreshState();
    } else {
        --active;
        if (!closed)
            runButton.IsEnabled(true);
    }
}
void filter() {
    W query{find<TextBox>(L"Search").Text()};
    auto start = query.find_first_not_of(L" \t\r\n");
    query = start == W::npos ? L"" : query.substr(start, query.find_last_not_of(L" \t\r\n") - start + 1);
    bool empty = true;
    for (auto child : find<StackPanel>(L"Rows").Children()) {
        auto item = child.as<Border>();
        auto value = unbox_value<hstring>(item.Tag());
        bool match = query.empty() ||
                     FindNLSStringEx(LOCALE_NAME_INVARIANT, FIND_FROMSTART | NORM_IGNORECASE, value.c_str(),
                                     -1, query.c_str(), -1, nullptr, nullptr, nullptr, 0) >= 0;
        visible(item, match);
        empty &= !match;
    }
    text(L"Empty", !find<StackPanel>(L"Rows").Children().Size() ? L"还没有应用。选择可信的 IPA 开始安装。"
                                                                : L"没有匹配的应用。");
    display(L"Empty", empty);
}
IAsyncAction library() {
    show(L"Apps");
    progress(L"LibraryRead");
    J list;
    co_await background([&] { list = J::parse(ipa({L"list", L"--locale", L"zh-CN"})); });
    auto rows = find<StackPanel>(L"Rows");
    rows.Children().Clear();
    for (auto &entry : list.at("apps")) {
        W name = wide(entry.at("name")), id = wide(entry.at("identifier"));
        auto ver = entry.value("version", "");
        if (ver.empty())
            ver = entry.value("build", "");
        StackPanel title;
        title.VerticalAlignment(VerticalAlignment::Center);
        auto heading = label(name);
        heading.FontSize(17);
        title.Children().Append(heading);
        auto detail = label(wide(ver) + L"  " + id);
        detail.Opacity(.7);
        title.Children().Append(detail);
        FontIcon placeholder;
        placeholder.Glyph(L"\uECAA");
        placeholder.Width(48);
        FrameworkElement icon = placeholder;
        if (entry.contains("icon") && entry["icon"].is_string()) {
            try {
                auto bytes = Windows::Security::Cryptography::CryptographicBuffer::DecodeFromBase64String(
                    wide(entry["icon"]));
                Windows::Storage::Streams::InMemoryRandomAccessStream stream;
                co_await stream.WriteAsync(bytes);
                stream.Seek(0);
                BitmapImage bitmap;
                bitmap.DecodePixelWidth(96);
                co_await bitmap.SetSourceAsync(stream);
                Image image;
                image.Source(bitmap);
                image.Width(48);
                image.Height(48);
                icon = image;
            } catch (...) {
            }
        }
        auto start = button(L"启动");
        start.Style(style(L"AccentButtonStyle"));
        start.Click([this, id](auto &&sender, auto &&) { session(id, sender.template as<Button>()); });
        auto remove = button(L"卸载");
        remove.Click([this, id, name](auto &&, auto &&) { work(L"Remove", id, name); });
        Grid grid;
        grid.ColumnSpacing(10);
        int i = 0;
        for (FrameworkElement item : std::vector<FrameworkElement>{icon, title, start, remove}) {
            ColumnDefinition col;
            col.Width(i == 1 ? GridLength{1, GridUnitType::Star} : GridLength{1, GridUnitType::Auto});
            grid.ColumnDefinitions().Append(col);
            Grid::SetColumn(item, i++);
            grid.Children().Append(item);
        }
        Border row;
        row.Style(style(L"Card"));
        row.Child(grid);
        row.Tag(box_value(name + L" " + id));
        rows.Children().Append(row);
    }
    filter();
    W issues;
    for (auto &item : list["issues"])
        if (item.is_string())
            issues += wide(item) + L"\n";
    if (!issues.empty())
        notice(issues, Severity::Warning);
}
IAsyncAction changeApp(W key, W id, W name) {
    if (key == L"Remove") {
        if (!co_await confirm(L"卸载 " + name, id + L"\n安装目录和数据将归档到应用库。", L"卸载"))
            co_return;
        progress(L"Archiving");
        W archive;
        co_await background([&] { archive = wide(J::parse(ipa({L"uninstall", L"--", id}))); });
        co_await library();
        notice(L"已归档到 " + archive, Severity::Success);
    } else {
        auto path = co_await pick(L".ipa");
        if (path.empty())
            co_return;
        W file{path};
        progress(L"IpaCheck");
        auto report = reporter();
        co_await background([&] { id = wide(ipa({L"install", L"--new-only", file}, {}, report, true)); });
        if (!id.empty()) {
            if (!co_await confirm(L"更新已安装的应用", id + L"\n使用所选 IPA 更新并保留数据？", L"更新"))
                co_return;
            co_await background([&] { ipa({L"install", L"--expected-id=" + id, file}, {}, report); });
        }
        find<TextBox>(L"Search").Text(L"");
        co_await library();
        if (!find<InfoBar>(L"Notice").IsOpen())
            notice(tr(L"IpaInstalled"), Severity::Success);
    }
}
