// Persist the same field names used by previous launcher releases.
std::vector<Choice> const choices{
    {"Profile", "ServiceProfile", "Profile_", {"idroid", "full", "custom"}},
    {"OutputMode", "Output", "Output_", {"window", "windowFrame", "frame", "touch", "headless", "noDisplay"}},
    {"Gpu", "GpuMode", "Dev_", {"full", "apps", "services"}},
    {"SystemNetwork", "SystemNetwork", "Dev_", {"off", "loopback", "client"}},
    {"AppNetwork", "AppNetwork", "Dev_", {"off", "loopback", "client"}},
    {"Pasteboard", "PasteboardMode", "Board_", {"auto", "local", "isolated", "off"}},
    {"Notifications", "NotificationMode", "Notify_", {"auto", "original", "off"}},
    {"AppDisplay",
     "AppDisplay",
     "Dev_",
     {"auto", "390x844@3", "390x844@2", "390x844@1", "844x390@2", "393x852@3"}}};
J defaults() {
    J j = {{"Enabled", false}, {"ProcessLimit", 192},   {"ClockDivisor", 3}, {"SystemDisplay", "390x844@3"},
           {"TimeoutMs", 0},   {"InstructionLimit", 0}, {"PolicyFile", ""},  {"GuestEnv", ""},
           {"SystemEnv", ""}};
    for (auto &c : choices)
        j[c.key] = c.values.front();
    for (auto key : {"AppNpu", "SystemNpu", "Metal", "ReuseWindow", "AutoGroup"})
        j[key] = true;
    for (auto key : {"IdleExit", "CpuCompositor", "CpuHeadroom", "IpcTrace", "ForceUIKit", "BootMetrics",
                     "ServiceTrace", "Trace", "SaveLogs"})
        j[key] = false;
    for (auto key : {"IpcReserve", "NativeBodies", "NativeProducers"})
        j[key] = nullptr;
    return j;
}
static bool windowed(J const &j) {
    return j.at("Output") == "window" || j.at("Output") == "windowFrame";
}
static Args entries(S text, bool system) {
    Args args;
    std::set<S> names;
    std::replace(text.begin(), text.end(), '\r', '\n');
    std::istringstream lines(text);
    for (S entry; std::getline(lines, entry);) {
        if (entry.empty())
            continue;
        auto p = entry.find('=');
        auto key = entry.substr(0, p);
        static std::set<S> const reserved{
            "HOME",       "CFFIXED_USER_HOME", "TMPDIR", "FEATUREFLAGS_ENABLED", "FEATUREFLAGS_DISABLED",
            "IUWP_TRACE", "IUWP_INTERACTIVE"};
        require(p != S::npos && p && !isspace((unsigned char)key.front()) &&
                    !isspace((unsigned char)key.back()) && entry.find('\0') == S::npos &&
                    names.insert(key).second && !reserved.contains(key) && !key.starts_with("DYLD_") &&
                    !(system && (key.starts_with("LD_") || key.starts_with("__XPC"))),
                "BootInvalidEnv");
        args.push_back(wide(entry));
    }
    return args;
}
void validate(J const &j) {
    auto base = defaults();
    for (auto &[key, v] : base.items()) {
        auto &x = j.at(key);
        require(v.is_null()     ? x.is_boolean() || x.is_null()
                : v.is_number() ? x.is_number_unsigned() || (x.is_number_integer() && x.get<int64_t>() >= 0)
                                : x.type() == v.type(),
                "DevLoadError");
    }
    for (auto &c : choices)
        require(std::find(c.values.begin(), c.values.end(), j.at(c.key).get<S>()) != c.values.end(),
                "DevLoadError");
    require(j.at("ProcessLimit") >= 2 && j.at("ProcessLimit") <= 224 && j.at("ClockDivisor") >= 1 &&
                j.at("ClockDivisor") <= 64 && j.at("TimeoutMs") <= UINT32_MAX,
            "DevLoadError");
    require(j.at("ServiceProfile") != "custom" || Path(wide(j.at("PolicyFile"))).is_absolute(),
            "BootInvalidPolicy");
    require(windowed(j) || j.at("TimeoutMs") > 0 || j.at("InstructionLimit") > 0, "BootLimitHint");
    require(j.at("Output") != "touch" || j.at("SystemNetwork") == "off", "BootTouchOffline");
    auto display = j.at("SystemDisplay").get<S>();
    std::smatch m;
    require(std::regex_match(display, m,
                             std::regex(R"(([0-9]+\.?[0-9]*)x([0-9]+\.?[0-9]*)(?:@([0-9]+\.?[0-9]*))?)")),
            "BootInvalidDisplay");
    float scale = m[3].matched ? std::stof(m[3]) : 1;
    for (int i : {1, 2}) {
        auto f = std::stof(m[i]) * scale;
        require(f > 0 && std::isfinite(f), "BootInvalidDisplay");
    }
    entries(j.at("GuestEnv"), false);
    entries(j.at("SystemEnv"), true);
}
Plan systemPlan(J const &settings, Path root, Path volume, bool compatibility) {
    validate(settings);
    bool enabled = settings.at("Enabled");
    auto j = enabled ? settings : defaults();
    auto str = [&](S key) { return wide(j[key]); };
    int divisor =
        enabled ? (j["SystemNetwork"] == "off" ? j["ClockDivisor"].get<int>() : 1) : (compatibility ? 6 : 3);
    auto data = volume.wstring();
    if (j["ServiceProfile"] == "full")
        data += L"-full";
    if (j["ServiceProfile"] == "custom")
        data += L"-policy-" + wide(hash(str("PolicyFile")));
    Plan plan;
    auto &a = plan.args;
    auto &v = plan.vars;
    a = {L"ios",
         L"--boot",
         L"--sysroot",
         root,
         L"--system-data",
         data,
         L"--boot-process-limit",
         wide(j["ProcessLimit"].dump())};
    if (windowed(j))
        a.push_back(L"--window");
    a.insert(a.end(),
             {L"--network", str("SystemNetwork"), L"--boot-clock-divisor", std::to_wstring(divisor)});
    if (j["Output"] != "noDisplay")
        a.insert(a.end(), {L"--display", str("SystemDisplay")});
    if (j["ServiceProfile"] == "custom")
        a.insert(a.end(), {L"--service-policy", str("PolicyFile")});
    else
        a.insert(a.end(), {L"--service-profile", str("ServiceProfile")});
    if (j["ServiceProfile"] == "idroid" || j["IdleExit"])
        a.push_back(L"--idle-exit");
    if (j["Output"] == "windowFrame" || j["Output"] == "frame" || j["Output"] == "touch") {
        bool touch = j["Output"] == "touch";
        plan.capture = volume.parent_path() / (L"capture-" + guid() + (touch ? L"" : L".bmp"));
        a.insert(a.end(), {touch ? L"--boot-touch-test" : L"--frame", plan.capture});
    }
    if (j["TimeoutMs"] > 0)
        a.insert(a.end(), {L"--timeout-ms", wide(j["TimeoutMs"].dump())});
    if (j["InstructionLimit"] > 0)
        a.insert(a.end(), {L"--instruction-limit", wide(j["InstructionLimit"].dump())});
    for (auto &entry : entries(j["GuestEnv"], false))
        a.insert(a.end(), {L"--guest-env", entry});
    for (auto &entry : entries(j["SystemEnv"], true))
        a.insert(a.end(), {L"--system-env", entry});
    if (j["GpuMode"] != "full")
        a.insert(a.end(), {L"--gpu-mode", str("GpuMode")});
    if (j["Trace"] || j["IpcTrace"])
        a.push_back(L"--trace");
    if (j["IpcTrace"])
        a.push_back(L"--trace-boot-ipc");
    if (!j["SystemNpu"])
        v[L"IUWP_COREML_NPU"] = L"0";
    if (j["BootMetrics"])
        v[L"IUWP_BOOT_METRICS"] = v[L"IUWP_PROFILE_TRANSLATION"] = L"1";
    if (j["CpuCompositor"])
        v[L"IUWP_BOOT_CPU_COMPOSITOR"] = L"1";
    if (j["CpuHeadroom"])
        v[L"IUWP_BOOT_CPU_HEADROOM"] = L"1";
    auto flag = [&](S key, W name) {
        if (j[key].is_boolean())
            v[name] = j[key] ? L"1" : L"0";
    };
    flag("IpcReserve", L"IUWP_BOOT_IPC_RESERVE");
    flag("NativeBodies", L"IUWP_BOOT_NATIVE_BODIES");
    if (j["NativeBodies"] != false)
        flag("NativeProducers", L"IUWP_BOOT_NATIVE_PRODUCERS");
    if (j["SaveLogs"] || j["Trace"] || j["IpcTrace"] || j["BootMetrics"] || !windowed(j) ||
        env(L"INT_LAUNCHER_SESSION_LOG") == L"1")
        plan.log = L"system";
    return plan;
}
Plan appPlan(J const &settings, Path root, W id) {
    validate(settings);
    auto j = settings.at("Enabled") ? settings : defaults();
    Plan plan;
    auto &a = plan.args;
    a = {L"run", L"--window"};
    if (j["ReuseWindow"])
        a.push_back(L"--reuse-window");
    auto board = wide(j["PasteboardMode"]);
    bool local = board == L"isolated" || board == L"local";
    a.insert(a.end(), {j["ForceUIKit"] || local ? L"--uikit" : L"--auto-uikit", L"--sysroot", root});
    if (j["AutoGroup"])
        a.push_back(L"--auto-group");
    if (board == L"off")
        a.push_back(L"--no-pasteboard");
    if (local)
        a.push_back(L"--" + board + L"-pasteboard");
    if (j["NotificationMode"] == "off")
        a.push_back(L"--no-notifyd");
    if (j["NotificationMode"] == "original")
        a.push_back(L"--original-notifyd");
    if (j["AppNetwork"] != "off")
        a.insert(a.end(), {L"--network", wide(j["AppNetwork"])});
    if (j["ServiceTrace"])
        a.push_back(L"--trace-services");
    if (j["Trace"])
        a.push_back(L"--trace");
    a.insert(a.end(), {L"--display", wide(j["AppDisplay"]), L"--", id});
    if (!j["AppNpu"])
        plan.vars[L"IUWP_COREML_NPU"] = L"0";
    if (!j["Metal"])
        plan.vars[L"IUWP_METAL"] = L"0";
    if (j["SaveLogs"] || j["Trace"] || j["ServiceTrace"])
        plan.log = L"app";
    return plan;
}
J loadSettings(J const &saved) {
    require(saved.is_object(), "DevLoadError");
    auto next = defaults();
    for (auto &[k, v] : next.items())
        if (saved.contains(k) && k != "GuestEnv" && k != "SystemEnv")
            v = saved.at(k);
    if (!saved.contains("ServiceProfile") && saved.value("FullServices", false))
        next["ServiceProfile"] = "full";
    if (!saved.contains("PasteboardMode") && !saved.value("Pasteboard", true))
        next["PasteboardMode"] = "off";
    if (!saved.contains("NotificationMode") && !saved.value("Notifications", true))
        next["NotificationMode"] = "off";
    validate(next);
    return next;
}
