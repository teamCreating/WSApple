struct Sha {
    BCRYPT_ALG_HANDLE alg{};
    BCRYPT_HASH_HANDLE ctx{};
    Sha() {
        require(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0, "SHA-256");
        require(BCryptCreateHash(alg, &ctx, nullptr, 0, nullptr, 0, 0) >= 0, "SHA-256");
    }
    ~Sha() {
        BCryptDestroyHash(ctx);
        BCryptCloseAlgorithmProvider(alg, 0);
    }
    void add(char *p, size_t n) {
        require(BCryptHashData(ctx, reinterpret_cast<PUCHAR>(p), ULONG(n), 0) >= 0, "SHA-256");
    }
    S finish() {
        BYTE digest[32];
        require(BCryptFinishHash(ctx, digest, sizeof(digest), 0) >= 0, "SHA-256");
        S result;
        for (auto c : digest)
            result += std::format("{:02X}", c);
        return result;
    }
};
S hash(Path const &path) {
    auto p = fs::absolute(path).lexically_normal().wstring();
    W upper(p.size(), 0);
    require(LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, p.data(), int(p.size()), upper.data(),
                          int(upper.size()), nullptr, nullptr, 0),
            "Path");
    auto s = utf(upper);
    Sha sha;
    sha.add(s.data(), s.size());
    return sha.finish().substr(0, 16);
}
W version(Path const &exe) {
    DWORD dummy{};
    std::vector<char> data(GetFileVersionInfoSizeW(exe.c_str(), &dummy));
    VS_FIXEDFILEINFO *info{};
    UINT n{};
    require(!data.empty() && GetFileVersionInfoW(exe.c_str(), 0, DWORD(data.size()), data.data()) &&
                VerQueryValueW(data.data(), L"\\", reinterpret_cast<void **>(&info), &n) &&
                n >= sizeof(*info),
            "Missing file version");
    auto a = info->dwFileVersionMS, b = info->dwFileVersionLS;
    auto v = std::format(L"{}.{}.{}", HIWORD(a), LOWORD(a), HIWORD(b));
    if (LOWORD(b))
        v += L"." + std::to_wstring(LOWORD(b));
    return v;
}
struct Internet {
    HINTERNET h;
    Internet(HINTERNET handle) : h(handle) {
        require(h != nullptr, "HTTP " + std::to_string(GetLastError()));
    }
    ~Internet() { WinHttpCloseHandle(h); }
};
template <class F> void fetch(W url, uint64_t offset, F consume) {
    require(url.starts_with(L"https://"), "HTTPS required");
    auto cut = url.find(L'/', 8);
    W host = url.substr(8, cut - 8);
    Internet session(
        WinHttpOpen(L"WSUAP-Launcher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0));
    WinHttpSetTimeouts(session.h, 10000, 10000, 15000, 30000);
    Internet connection(WinHttpConnect(session.h, host.c_str(), 443, 0));
    Internet req(WinHttpOpenRequest(connection.h, L"GET", url.c_str() + cut, nullptr, nullptr, nullptr,
                                    WINHTTP_FLAG_SECURE));
    W headers = offset ? L"Range: bytes=" + std::to_wstring(offset) + L"-\r\n" : L"";
    require(WinHttpSendRequest(req.h, headers.c_str(), DWORD(headers.size()), nullptr, 0, 0, 0) &&
                WinHttpReceiveResponse(req.h, nullptr),
            "HTTP " + std::to_string(GetLastError()));
    DWORD status{}, n = sizeof(status);
    WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &n,
                        nullptr);
    require(status == 200 || status == 206, "HTTP " + std::to_string(status));
    if (status == 206) {
        wchar_t range[160];
        n = sizeof(range);
        require(WinHttpQueryHeaders(req.h, WINHTTP_QUERY_CONTENT_RANGE, nullptr, range, &n, nullptr) &&
                    W(range).starts_with(L"bytes " + std::to_wstring(offset) + L"-"),
                "Content-Range");
    }
    std::vector<char> buffer(262144);
    bool reset = offset && status == 200;
    for (;;) {
        require(WinHttpReadData(req.h, buffer.data(), DWORD(buffer.size()), &n), "HTTP read");
        if (!n)
            break;
        consume(buffer.data(), n, reset);
        reset = false;
    }
}
struct Stream {
    FILE *f;
    Stream(Path const &p, wchar_t const *mode) : f(_wfopen(p.c_str(), mode)) {
        require(f != nullptr, utf(p));
    }
    ~Stream() { fclose(f); }
};
void download(W url, Path path, S digest, uint64_t size, Report report, std::atomic_bool &cancel,
              bool image) {
    Path part = image ? Path(path.wstring() + L".part") : path;
    bool cached = image && fs::exists(path);
    auto source = cached ? path : part;
    auto last = GetTickCount64();
    auto progress = [&](S key, uint64_t done) {
        require(!cancel, "Cancelled");
        if (!done || done == size || GetTickCount64() - last >= 180) {
            report(key, done, size);
            last = GetTickCount64();
        }
    };
    if (!cached) {
        uint64_t done = fs::exists(part) ? fs::file_size(part) : 0;
        if (done < size) {
            require(fs::space(part.parent_path()).available >= size - done + (image ? 11ull << 30 : 0),
                    "Insufficient disk space");
            Stream out(part, L"ab");
            fetch(url, done, [&](char *data, DWORD n, bool reset) {
                if (reset) {
                    require(_chsize_s(_fileno(out.f), 0) == 0, "Truncate");
                    done = 0;
                }
                require(done + n <= size && fwrite(data, 1, n, out.f) == n, "Download size");
                done += n;
                progress(image ? "ImageDownload" : "UpdateDownload", done);
            });
            require(fflush(out.f) == 0 && done == size, "Download incomplete");
        }
    }
    S actual;
    {
        Stream in(source, L"rb");
        Sha sha;
        std::vector<char> data(1 << 20);
        uint64_t read = 0;
        if (image)
            progress("ImageHash", 0);
        while (auto n = fread(data.data(), 1, data.size(), in.f)) {
            sha.add(data.data(), n);
            read += n;
            if (image)
                progress("ImageHash", read);
            require(!cancel, "Cancelled");
        }
        if (read == size)
            actual = sha.finish();
    }
    if (_stricmp(actual.c_str(), digest.c_str())) {
        if (!cached)
            fs::remove(part);
        throw std::runtime_error("SHA-256 mismatch: " + utf(source));
    }
    if (!cached && image)
        require(MoveFileW(part.c_str(), path.c_str()), "IPSW rename");
}
Path firmware(Path storage, Report report, std::atomic_bool &cancel) {
    auto file = storage / ipsw;
    download(W(L"https://updates.cdn-apple.com/2026FallFCS/316d9049-de2d-4748-8abe-9554b3ec0dbf/") + ipsw,
             file, "a847a17a4acb3d44819581c376b27cbcdd4f6af8f6bb6d3eac3166145c08c048", 11638570565ull, report,
             cancel, true);
    return file;
}
Release parseRelease(J const &j, W const &local) {
    W tag = wide(j.at("tag_name"));
    std::wsmatch m;
    require(
        std::regex_match(
            tag, m,
            std::wregex(LR"((?:v?([0-9]+\.[0-9]+\.[0-9]+)|snapshot-([0-9]+\.[0-9]+\.[0-9]+\.[1-9][0-9]*)))")),
        "Unexpected release tag");
    auto number = [](W text) {
        std::array<unsigned long, 4> parts{};
        std::wistringstream in(text);
        W value;
        for (auto &p : parts) {
            if (!std::getline(in, value, L'.'))
                break;
            p = std::stoul(value);
            require(p <= 65535, "Version range");
        }
        return parts;
    };
    Release r;
    r.tag = m[1].matched ? m[1].str() : m[2].str();
    r.newer = number(r.tag) > number(local);
    for (auto &asset : j.at("assets")) {
        W file = wide(asset.at("name"));
        bool launcher = file == L"WSUAP-Launcher-windows-x64.zip";
        if (!launcher && file != L"WSUAP-" + tag + L"-windows-x64.zip" && file != L"WSUAP-windows-x64.zip")
            continue;
        if (!asset.contains("digest") || !asset.at("digest").is_string())
            continue;
        S digest = asset.at("digest");
        auto size = asset.value("size", 0ll);
        if (!std::regex_match(digest, std::regex("sha256:[0-9a-fA-F]{64}")) || size <= 0 ||
            size > (2ll << 30))
            continue;
        r.launcher = launcher;
        r.size = size;
        r.digest = digest.substr(7);
        r.url = W(site) + L"/releases/download/" + tag + L"/" + file;
        if (!launcher)
            break;
    }
    return r;
}
Release latest(W const &local) {
    S text;
    fetch(L"https://api.github.com/repos/teamCreating/WSUAP/releases/latest", 0, [&](char *p, DWORD n, bool) {
        require(text.size() + n <= 1048576, "Release metadata");
        text.append(p, n);
    });
    return parseRelease(J::parse(text), local);
}
struct Zip {
    mz_zip_archive z{};
    ~Zip() { mz_zip_end(&z); }
};
void exportLogs(Path path, Path folder, S events) {
    Stream file(path, L"wb");
    Zip zip;
    auto z = &zip.z;
    require(mz_zip_writer_init_cfile(z, file.f, 0) &&
                mz_zip_writer_add_mem(z, "launcher.log", events.data(), events.size(), 1),
            "ZIP");
    for (W prefix : {L"app-", L"system-"}) {
        Path last;
        if (plain(folder))
            for (auto &f : fs::directory_iterator(folder)) {
                if (f.path().filename().wstring().starts_with(prefix) && isLog(f.path()) && plain(f.path()) &&
                    f.is_regular_file() && (last.empty() || fs::last_write_time(last) < f.last_write_time()))
                    last = f.path();
            }
        if (!last.empty()) {
            Stream in(last, L"rb");
            require(mz_zip_writer_add_cfile(z, utf(last.filename()).c_str(), in.f, fs::file_size(last),
                                            nullptr, nullptr, 0, 1, nullptr, 0, nullptr, 0),
                    "ZIP log");
        }
    }
    require(mz_zip_writer_finalize_archive(z), "ZIP finalize");
}
void stage(Path const &dir, Release const &release, Report report, std::atomic_bool &cancel) {
    Path package = dir / L"package.zip", payload = dir / L"payload";
    download(release.url, package, release.digest, release.size, report, cancel, false);
    Stream file(package, L"rb");
    Zip zip;
    auto z = &zip.z;
    require(mz_zip_reader_init_cfile(z, file.f, 0, 0), "Invalid ZIP");
    uint64_t left = 4ull << 30;
    for (unsigned i = 0; i < mz_zip_reader_get_num_files(z); ++i) {
        require(!cancel, "Cancelled");
        mz_zip_archive_file_stat st{};
        require(mz_zip_reader_file_stat(z, i, &st) && st.m_uncomp_size <= left, "Invalid ZIP entry");
        left -= st.m_uncomp_size;
        S name(st.m_filename);
        require(name.starts_with("WSUAP/") && name.find_first_of(":\\") == S::npos &&
                    name.size() + 1 == mz_zip_reader_get_filename(z, i, nullptr, 0),
                "Unexpected ZIP layout");
        if (st.m_is_directory)
            continue;
        Path relative = wide(name.substr(6));
        require(!relative.empty() && !relative.has_root_path(), "Package path");
        for (auto &part : relative)
            require(!part.empty() && part.native().find_last_of(L" .") != part.native().size() - 1,
                    "Package path");
        auto path = payload / relative;
        fs::create_directories(path.parent_path());
        require(plain(path.parent_path()), "Linked directory");
        Stream out(path, L"wbx");
        require(mz_zip_reader_extract_to_cfile(z, i, out.f, 0) && fflush(out.f) == 0, "ZIP extraction");
    }
    auto bin = payload / L"build/Launcher";
    for (auto item : {L"WSUAP.Launcher.exe", L"App.xbf", L"WSUAP.Launcher.pri", L"Microsoft.UI.Xaml.dll"})
        require(fs::is_regular_file(bin / item), "Missing " + utf(item));
    if (!release.launcher)
        for (auto item : {L"wsapple.ps1", L"iNT/build/iuwp.exe", L"launcher/install.ps1"})
            require(fs::is_regular_file(payload / item), "Missing " + utf(item));
    require(version(bin / L"WSUAP.Launcher.exe") == release.tag, "Launcher version mismatch");
}
void update(Paths const &paths, Release const &release, bool full, Report report, std::atomic_bool &cancel) {
    require(fs::equivalent(paths.bin, paths.root / L"build/Launcher"), "Unexpected launcher location");
    auto dir = paths.root / (L".update-" + guid());
    require(fs::create_directory(dir), "Stage");
    try {
        stage(dir, release, report, cancel);
        auto script = dir / L"update.ps1";
        fs::copy_file(paths.bin / L"update.ps1", script);
        Pipe output;
        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdOutput = output.output.h;
        PROCESS_INFORMATION pi{};
        W cmd = L"pwsh.exe -NoProfile -NonInteractive -File " + quote(script) + L" -ParentId " +
                std::to_wstring(GetCurrentProcessId()) + (full ? L" -Full" : L"");
        require(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                               paths.root.c_str(), &si, &pi),
                "Update helper");
        Handle proc{pi.hProcess};
        CloseHandle(pi.hThread);
        output.output.close();
        auto start = GetTickCount64();
        S line;
        while (GetTickCount64() - start < 15000 && !cancel) {
            DWORD available{};
            if (!PeekNamedPipe(output.input.h, nullptr, 0, nullptr, &available, nullptr))
                break;
            if (available) {
                char c;
                DWORD count;
                if (!ReadFile(output.input.h, &c, 1, &count, nullptr))
                    break;
                line += c;
                if (line == "Ready\r\n" || line == "Ready\n")
                    return;
            } else
                Sleep(50);
        }
        TerminateProcess(proc.h, 1);
        throw std::runtime_error("Update helper failed");
    } catch (...) {
        std::error_code ec;
        fs::remove_all(dir, ec);
        throw;
    }
}
