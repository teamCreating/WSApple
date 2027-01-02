bool plain(Path p) {
    if (!p.is_absolute())
        return false;
    for (;;) {
        auto attr = GetFileAttributesW(p.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
        if (p == p.root_path())
            return true;
        p = p.parent_path();
    }
}
bool isLog(Path const &file) {
    static std::wregex pattern(LR"((system|app)-[0-9]{8}-[0-9]{9}Z\.log)");
    return std::regex_match(file.filename().wstring(), pattern);
}
Inventory scan(Paths const &paths, std::atomic_bool &cancel) {
    Inventory result;
    auto visit = [&](Path const &path, auto callback) {
        if (!plain(path)) {
            ++result.skipped;
            return;
        }
        std::error_code ec;
        fs::directory_iterator it(path, ec);
        for (; !ec && it != fs::directory_iterator{}; it.increment(ec)) {
            require(!cancel, "Cancelled");
            File file{it->path()};
            if (!GetFileAttributesExW(file.path.c_str(), GetFileExInfoStandard, &file.info) ||
                (file.info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) {
                ++result.skipped;
                continue;
            }
            callback(file, (file.info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0);
        }
        if (ec)
            ++result.skipped;
    };
    auto folder = [&](W key, Path path) {
        if (!fs::is_directory(path))
            return;
        if (!plain(path)) {
            ++result.skipped;
            return;
        }
        Area area{key, path};
        visit(path, [&](File f, bool dir) {
            uint64_t count = dir ? 0 : f.bytes();
            std::vector<Path> pending;
            if (dir)
                pending.push_back(f.path);
            while (!pending.empty()) {
                auto sub = pending.back();
                pending.pop_back();
                visit(sub, [&](File g, bool child) {
                    if (child)
                        pending.push_back(g.path);
                    else
                        count += g.bytes();
                });
            }
            area.size += count;
            area.details.emplace_back(count, f.path);
        });
        std::sort(area.details.rbegin(), area.details.rend());
        result.areas.push_back(std::move(area));
    };
    for (auto path : {paths.state, paths.library, paths.storage, paths.system}) {
        ULARGE_INTEGER free{}, total{};
        if (!path.empty() && GetDiskFreeSpaceExW(path.c_str(), &free, &total, nullptr))
            result.disks[path] = {free.QuadPart, total.QuadPart};
    }
    Area logs{L"SpaceLogs", paths.state};
    visit(paths.state, [&](File f, bool dir) {
        if (!dir && isLog(f.path)) {
            logs.size += f.bytes();
            logs.files.push_back(f);
        }
    });
    if (logs.size)
        result.areas.push_back(logs);
    std::set<W, Less> systems;
    if (!paths.system.empty())
        systems.insert(paths.system);
    visit(paths.storage, [&](File f, bool dir) {
        W name = f.path.filename();
        if (dir && std::regex_match(name, std::wregex(L"24C69(-[0-9a-f]{8})?")))
            systems.insert(f.path);
        if (!dir && (name == ipsw || name == W(ipsw) + L".part"))
            result.areas.push_back(
                {name == ipsw ? L"SpaceImage" : L"SpacePart", paths.storage, f.bytes(), {f}});
    });
    for (auto &path : systems)
        folder(L"SpaceSystem", path);
    folder(L"SpaceData", paths.state / L"SystemData");
    if (fs::exists(paths.library))
        visit(paths.library, [&](File f, bool dir) {
            if (!dir)
                return;
            W name = f.path.filename();
            if (std::regex_match(name, std::wregex(L"[0-9a-f]{64}")))
                folder(L"SpaceApp", f.path);
            if (std::regex_match(name, std::wregex(LR"(\.removed-[0-9a-f]{64}-[0-9a-f]{32})")))
                folder(L"SpaceArchive", f.path);
        });
    return result;
}
bool erase(File const &f) {
    auto name = f.path.filename().wstring();
    if (!(name == ipsw || name == W(ipsw) + L".part" || isLog(f.path)) || !plain(f.path))
        return false;
    Handle h{CreateFileW(f.path.c_str(), DELETE | FILE_READ_ATTRIBUTES, 0, nullptr, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT, nullptr)};
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(h.h, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) ||
        info.nFileSizeLow != f.info.nFileSizeLow || info.nFileSizeHigh != f.info.nFileSizeHigh ||
        CompareFileTime(&info.ftLastWriteTime, &f.info.ftLastWriteTime) ||
        CompareFileTime(&info.ftCreationTime, &f.info.ftCreationTime))
        return false;
    FILE_DISPOSITION_INFO del{TRUE};
    return SetFileInformationByHandle(h.h, FileDispositionInfo, &del, sizeof(del));
}
