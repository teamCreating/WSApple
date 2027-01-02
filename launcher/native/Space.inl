IAsyncAction storage() {
    W result;
    bool change = false;
    for (;;) {
        if (change) {
            change = false;
            co_await location();
        }
        Inventory inventory;
        progress(L"SpaceScanning");
        display(L"Cancel", true);
        find<Button>(L"Cancel").Content(box_value(tr(L"CancelExport")));
        co_await background([&] { inventory = scan(paths, cancel); });
        display(L"Cancel", false);
        display(L"ProgressPanel", false);
        timer.Stop();
        auto d = dialog(tr(L"SpaceTitle"), tr(L"SpaceClean"), tr(L"SpaceClose"));
        d.SecondaryButtonText(tr(L"SpaceRefresh"));
        d.IsPrimaryButtonEnabled(false);
        StackPanel panel;
        panel.Spacing(8);
        ScrollViewer scroll;
        scroll.MaxHeight(420);
        scroll.Content(panel);
        d.Content(scroll);
        auto add = [&](W s) { panel.Children().Append(label(s)); };
        auto link = [&](Path path) {
            HyperlinkButton b;
            b.Content(label(path));
            b.HorizontalAlignment(HorizontalAlignment::Stretch);
            b.Click([path](auto &&, auto &&) { open(path); });
            panel.Children().Append(b);
        };
        if (!result.empty())
            add(result);
        add(tr(L"SpaceLocation"));
        link(paths.storage);
        auto choose = button(tr(L"SpaceChange"));
        choose.Click([&](auto &&, auto &&) {
            change = true;
            d.Hide();
        });
        panel.Children().Append(choose);
        add(tr(L"SpaceFuture"));
        for (auto &[path, size] : inventory.disks) {
            if (path != paths.storage)
                link(path);
            add(tr(L"SpaceCapacity", {capacity(size.first), capacity(size.second)}));
            ProgressBar bar;
            bar.Value(size.second ? 100. * (size.second - size.first) / size.second : 0);
            panel.Children().Append(bar);
        }
        if (inventory.skipped)
            add(tr(L"SpaceSkipped", {std::to_wstring(inventory.skipped)}));
        bool locked = active || booting;
        add(tr(locked ? L"SpaceBusy" : L"SpaceHint"));
        std::vector<std::pair<CheckBox, Area const *>> choices;
        auto summary = label(L"");
        uint64_t available = 0, total = 0;
        std::vector<File> files;
        auto selection = [&] {
            total = 0;
            files.clear();
            for (auto &[box, item] : choices)
                if (checked(box)) {
                    files.insert(files.end(), item->files.begin(), item->files.end());
                    total += item->size;
                }
            d.IsPrimaryButtonEnabled(!locked && !files.empty());
            summary.Text(tr(L"SpaceSelection", {capacity(total), capacity(available)}));
        };
        for (auto &area : inventory.areas)
            if (!area.files.empty()) {
                CheckBox box;
                box.Content(label(tr(L"SpaceChoice", {tr(area.key), std::to_wstring(area.files.size()),
                                                      capacity(area.size)})));
                AutomationProperties::SetAutomationId(box, area.key);
                box.IsEnabled(!locked);
                choices.emplace_back(box, &area);
                available += area.size;
                box.Click([&](auto &&, auto &&) { selection(); });
                panel.Children().Append(box);
            }
        selection();
        panel.Children().Append(summary);
        add(tr(L"SpaceProtected"));
        add(tr(L"SpaceLogical"));
        for (auto &area : inventory.areas)
            if (area.files.empty()) {
                Expander group;
                StackPanel details;
                details.Spacing(4);
                W name = area.path.filename();
                try {
                    auto meta = area.path / L"current.json";
                    if (plain(meta) && fs::file_size(meta) <= 1048576)
                        name = wide(J::parse(read(meta)).value("identifier", utf(name)));
                } catch (...) {
                }
                group.Header(label(tr(area.key) + L" · " + name + L" · " + capacity(area.size)));
                group.HorizontalAlignment(HorizontalAlignment::Stretch);
                HyperlinkButton b;
                b.Content(label(area.path));
                b.Click([path = area.path](auto &&, auto &&) { open(path); });
                details.Children().Append(b);
                for (auto &[size, path] : area.details)
                    details.Children().Append(label(capacity(size) + L"  " + path.filename().wstring()));
                group.Content(details);
                panel.Children().Append(group);
            }
        auto action = co_await d.ShowAsync();
        if (change || action == ContentDialogResult::Secondary)
            continue;
        if (action != ContentDialogResult::Primary || files.empty() || locked)
            co_return;
        auto confirm = dialog(tr(L"SpaceConfirm"), tr(L"SpaceDelete"), tr(L"CancelExport"));
        StackPanel list;
        list.Spacing(6);
        list.Children().Append(label(tr(L"SpaceWarning", {std::to_wstring(files.size()), capacity(total)})));
        for (auto &f : files) {
            list.Children().Append(label(f.path.filename()));
            list.Children().Append(label(f.path));
        }
        ScrollViewer review;
        review.MaxHeight(400);
        review.Content(list);
        confirm.Content(review);
        if ((co_await confirm.ShowAsync()) != ContentDialogResult::Primary)
            continue;
        progress(L"SpaceCleaning");
        uint64_t freed = 0, count = 0;
        co_await background([&] {
            for (auto &file : files)
                if (erase(file)) {
                    ++count;
                    freed += file.bytes();
                }
        });
        if (!image.empty() && !fs::exists(image))
            chooseImage({});
        result = tr(L"SpaceResult",
                    {std::to_wstring(count), capacity(freed), std::to_wstring(files.size() - count)});
    }
}
