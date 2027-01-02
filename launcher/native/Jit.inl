W jit = L"unicorn";

bool jitAvailable(W const &id) const {
    std::error_code ec;
    if (id == L"unicorn")
        return fs::is_regular_file(paths.host, ec);
    USHORT process{}, native{};
    auto dir = paths.host.parent_path();
    return IsWow64Process2(GetCurrentProcess(), &process, &native) && native == IMAGE_FILE_MACHINE_AMD64 &&
           fs::is_regular_file(dir / (L"iuwp-" + id + L".exe"), ec) &&
           (id != L"dynarmic" || fs::is_regular_file(dir / L"iuwp_wsm.dll", ec));
}
void describeJit() {
    find<TextBlock>(L"JitDescription").Text(jitAvailable(jit) ? tr(L"JitHint_" + jit)
                                                           : tr(L"JitMissing", {tr(L"Jit_" + jit)}));
}
void setupJit() {
    auto file = paths.state / L"jit.txt";
    auto box = find<ComboBox>(L"JitBackend");
    W saved;
    try {
        if (fs::exists(file))
            saved = wide(read(file));
    } catch (...) {
        notice(message(), Severity::Warning);
    }
    for (W id : {L"unicorn", L"dynarmic", L"x1"}) {
        ComboBoxItem item;
        item.Tag(box_value(id));
        item.Content(box_value(tr(L"Jit_" + id)));
        item.IsEnabled(jitAvailable(id));
        AutomationProperties::SetAutomationId(item, L"Jit_" + id);
        box.Items().Append(item);
        if (saved == id || !box.SelectedItem()) {
            jit = id;
            box.SelectedItem(item);
        }
    }
    if (!saved.empty() && saved != jit)
        notice(tr(L"JitInvalid"), Severity::Warning);
    describeJit();
    box.SelectionChanged([this, file](Windows::Foundation::IInspectable const &sender, auto &&) {
        ComboBox picker = sender.as<ComboBox>();
        if (!picker.SelectedItem())
            return;
        W id{unbox_value<hstring>(picker.SelectedItem().as<ComboBoxItem>().Tag())};
        if (jit == id)
            return;
        try {
            save(file, utf(id));
            jit = id;
            describeJit();
        } catch (...) {
            notice(message(), Severity::Error);
            for (auto const &entry : picker.Items())
                if (unbox_value<hstring>(entry.as<ComboBoxItem>().Tag()) == jit)
                    picker.SelectedItem(entry);
        }
    });
}
