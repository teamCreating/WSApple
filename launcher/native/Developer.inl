struct Editor {
    ContentDialog dialog = layout(L"Developer").as<ContentDialog>();
    J settings;
    bool idle{}, loading{}, reset{};
    template <class T> T get(W const &key) { return dialog.FindName(key).as<T>(); }
    ComboBox combo(W name) { return get<ComboBox>(name); }
    CheckBox check(W name) { return get<CheckBox>(name); }
    W selected(W name) {
        auto item = combo(name).SelectedItem();
        return item ? W(unbox_value<hstring>(item.as<ComboBoxItem>().Tag())) : L"";
    }
    void section() {
        auto tab = get<SelectorBar>(L"Sections").SelectedItem();
        for (W prefix : {L"System", L"App", L"Trace"})
            visible(get<StackPanel>(prefix + L"Section"), tab == get<SelectorBarItem>(prefix + L"Tab"));
        get<ScrollViewer>(L"Viewport").ScrollToVerticalOffset(0);
    }
    void refresh() {
        if (loading)
            return;
        visible(get<StackPanel>(L"Editor"), get<ToggleSwitch>(L"EnableDeveloper").IsOn());
        auto profile = selected(L"Profile");
        visible(get<TextBox>(L"Policy"), profile == L"custom");
        get<TextBlock>(L"ProfileHint").Text(tr(L"ProfileHint_" + profile));
        auto exit = check(L"Idle");
        if (exit.IsEnabled())
            idle = checked(exit);
        exit.IsEnabled(profile != L"idroid");
        exit.IsChecked(!exit.IsEnabled() || idle);
        auto mode = selected(L"OutputMode");
        combo(L"SystemDisplay").IsEnabled(mode != L"noDisplay");
        get<TextBlock>(L"OutputHint")
            .Text(tr(mode == L"window" || mode == L"windowFrame" ? L"BootWindowHint" : L"BootLimitHint"));
        auto board = selected(L"Pasteboard");
        check(L"ForceUIKit").IsEnabled(board != L"local" && board != L"isolated");
        bool offline = selected(L"SystemNetwork") == L"off";
        get<NumberBox>(L"Clock").IsEnabled(offline);
        get<TextBlock>(L"ClockHint").Text(tr(offline ? L"DevClockHint" : L"DevRealtime"));
        auto bodies = check(L"NativeBodies").IsChecked();
        check(L"NativeProducers").IsEnabled(!bodies || bodies.Value());
    }
    void populate(J j) {
        loading = true;
        get<ToggleSwitch>(L"EnableDeveloper").IsOn(j["Enabled"]);
        for (auto &c : choices) {
            auto index = std::find(c.values.begin(), c.values.end(), j[c.key].get<S>()) - c.values.begin();
            combo(wide(c.control)).SelectedIndex(int(index));
        }
        auto display = combo(L"SystemDisplay");
        display.SelectedIndex(-1);
        display.Text(wide(j["SystemDisplay"]));
        get<NumberBox>(L"Processes").Value(j["ProcessLimit"]);
        get<NumberBox>(L"Clock").Value(j["ClockDivisor"]);
        get<TextBox>(L"Policy").Text(wide(j["PolicyFile"]));
        get<TextBox>(L"Timeout").Text(j["TimeoutMs"] == 0 ? L"" : wide(j["TimeoutMs"].dump()));
        get<TextBox>(L"Instructions")
            .Text(j["InstructionLimit"] == 0 ? L"" : wide(j["InstructionLimit"].dump()));
        for (S key : {"GuestEnv", "SystemEnv"})
            get<TextBox>(wide(key)).Text(wide(j[key]));
        auto base = defaults();
        for (auto &[key, v] : base.items()) {
            if (key == "Enabled" || key == "IdleExit" || (!v.is_boolean() && !v.is_null()))
                continue;
            auto box = check(wide(key));
            if (j[key].is_null())
                box.IsChecked(nullptr);
            else
                box.IsChecked(j[key].get<bool>());
        }
        idle = j["IdleExit"];
        check(L"Idle").IsEnabled(false);
        loading = false;
        refresh();
    }
    void apply() {
        if (!get<ToggleSwitch>(L"EnableDeveloper").IsOn()) {
            if (reset)
                settings = defaults();
            settings["Enabled"] = false;
            return;
        }
        J j = defaults();
        for (auto &[key, v] : j.items()) {
            if (key == "Enabled" || key == "IdleExit" || (!v.is_boolean() && !v.is_null()))
                continue;
            auto value = check(wide(key)).IsChecked();
            if (value)
                v = value.Value();
            else
                v = nullptr;
        }
        j["Enabled"] = true;
        j["IdleExit"] = check(L"Idle").IsEnabled() ? checked(check(L"Idle")) : idle;
        for (auto &c : choices)
            j[c.key] = utf(selected(wide(c.control)));
        j["SystemDisplay"] = to_string(combo(L"SystemDisplay").Text());
        auto field = [&](W id) { return to_string(get<TextBox>(id).Text()); };
        j["GuestEnv"] = field(L"GuestEnv");
        j["SystemEnv"] = field(L"SystemEnv");
        j["PolicyFile"] = field(L"Policy");
        if (j["ServiceProfile"] == "custom" && !fs::is_regular_file(wide(j["PolicyFile"])))
            throw std::runtime_error("BootInvalidPolicy");
        auto number = [&](W id) {
            auto x = get<NumberBox>(id).Value();
            if (!std::isfinite(x) || x != std::floor(x) || x < 1 || x > 224)
                throw std::runtime_error("BootInvalidNumbers");
            return int(x);
        };
        j["ClockDivisor"] = number(L"Clock");
        j["ProcessLimit"] = number(L"Processes");
        auto limit = [&](W id) {
            auto text = field(id);
            if (text.empty())
                return 0ull;
            if (text.find_first_not_of("0123456789") != S::npos)
                throw std::runtime_error("BootInvalidNumbers");
            return std::stoull(text);
        };
        j["TimeoutMs"] = limit(L"Timeout");
        j["InstructionLimit"] = limit(L"Instructions");
        validate(j);
        settings = j;
    }
    Editor(J const &initial) : settings(initial) {
        get<NumberBox>(L"Clock").Maximum(64);
        get<NumberBox>(L"Processes").Maximum(224);
        for (auto &c : choices) {
            auto box = combo(wide(c.control));
            for (auto &key : c.values) {
                ComboBoxItem item;
                W id = wide(c.prefix + key);
                item.Tag(box_value(wide(key)));
                item.Content(box_value(isdigit(key[0]) ? wide(key) : tr(id)));
                AutomationProperties::SetAutomationId(item, id);
                box.Items().Append(item);
                if (c.key == "AppDisplay" && key != "auto")
                    combo(L"SystemDisplay").Items().Append(box_value(wide(key)));
            }
            box.SelectionChanged([this](auto &&, auto &&) { refresh(); });
        }
        get<SelectorBar>(L"Sections").SelectionChanged([this](auto &&, auto &&) { section(); });
        get<ToggleSwitch>(L"EnableDeveloper").Toggled([this](auto &&, auto &&) { refresh(); });
        auto changed = [this](auto &&, auto &&) { refresh(); };
        auto bodies = check(L"NativeBodies");
        bodies.Checked(changed);
        bodies.Unchecked(changed);
        bodies.Indeterminate(changed);
        dialog.SecondaryButtonClick([this](auto &&, auto &&args) {
            args.Cancel(true);
            reset = true;
            populate(defaults());
            get<SelectorBar>(L"Sections").SelectedItem(get<SelectorBarItem>(L"SystemTab"));
        });
        dialog.PrimaryButtonClick([this](auto &&, auto &&args) {
            try {
                apply();
            } catch (...) {
                auto key = message();
                auto text = get<TextBlock>(L"Validation");
                text.Text(tr(key.starts_with(L"Boot") ? key : L"BootInvalidNumbers"));
                visible(text, true);
                get<SelectorBar>(L"Sections").SelectedItem(get<SelectorBarItem>(L"SystemTab"));
                args.Cancel(true);
            }
        });
        populate(initial);
    }
};
