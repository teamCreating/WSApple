using System.Globalization;
using System.Text.Json;
using System.Text.Json.Serialization;
using System.Security.Cryptography;
using System.Text;

namespace Launcher;

internal sealed record LaunchPlan(string[] Arguments, Dictionary<string, string> Environment, string? LogKind);

internal sealed record DeveloperSettings
{
    internal static readonly string[] Networks = ["off", "loopback", "client"];
    internal static readonly string[] GpuModes = ["full", "apps", "services"];
    internal static readonly string[] Displays = ["390x844@3", "390x844@2", "390x844@1", "844x390@2", "393x852@3"];
    internal static readonly string[] AppDisplays = ["auto", .. Displays];
    internal const int MaxProcesses = 224, MaxDivisor = 64;

    public bool Enabled { get; init; }
    public string SystemNetwork { get; init; } = "off";
    public string AppNetwork { get; init; } = "off";
    public string GpuMode { get; init; } = "full";
    public string SystemDisplay { get; init; } = Displays[0];
    public string AppDisplay { get; init; } = "auto";
    public int ProcessLimit { get; init; } = 192;
    public int ClockDivisor { get; init; } = 3;
    internal static readonly string[] Profiles = ["idroid", "full", "custom"];
    internal static readonly string[] Outputs = ["window", "windowFrame", "frame", "touch", "headless", "noDisplay"];
    public string ServiceProfile { get; init; } = Profiles[0];
    public string PolicyFile { get; init; } = "";
    public string Output { get; init; } = Outputs[0];
    public bool IdleExit { get; init; }
    public bool CpuCompositor { get; init; }
    public bool CpuHeadroom { get; init; }
    public bool? IpcReserve { get; init; }
    public bool? NativeBodies { get; init; }
    public bool? NativeProducers { get; init; }
    public bool IpcTrace { get; init; }
    public uint TimeoutMs { get; init; }
    public ulong InstructionLimit { get; init; }
    [JsonIgnore] public string GuestEnv { get; init; } = "";
    [JsonIgnore] public string SystemEnv { get; init; } = "";

    internal bool Windowed => Output is "window" or "windowFrame";
    internal string EffectiveProfile => Enabled ? ServiceProfile : Profiles[0];
    public bool SystemNpu { get; init; } = true;
    public bool AppNpu { get; init; } = true;
    public bool Metal { get; init; } = true;
    public bool ForceUIKit { get; init; }
    public bool ReuseWindow { get; init; } = true;
    public bool AutoGroup { get; init; } = true;
    internal static readonly string[] Pasteboards = ["auto", "local", "isolated", "off"];
    internal static readonly string[] Notifications = ["auto", "original", "off"];
    public string PasteboardMode { get; init; } = "auto";
    public string NotificationMode { get; init; } = "auto";
    public bool BootMetrics { get; init; }
    public bool ServiceTrace { get; init; }
    public bool Trace { get; init; }
    public bool SaveLogs { get; init; }

    internal bool Valid => Networks.Contains(SystemNetwork) && Networks.Contains(AppNetwork)
        && Pasteboards.Contains(PasteboardMode) && Notifications.Contains(NotificationMode)
        && Profiles.Contains(ServiceProfile) && Outputs.Contains(Output)
        && PolicyFile != null && (ServiceProfile != "custom" || Path.IsPathFullyQualified(PolicyFile))
        && (Windowed || TimeoutMs > 0 || InstructionLimit > 0)
        && (Output != "touch" || SystemNetwork == "off")
        && ValidEnvironment(GuestEnv, false) && ValidEnvironment(SystemEnv, true)
        && GpuModes.Contains(GpuMode) && ValidDisplay(SystemDisplay) && AppDisplays.Contains(AppDisplay)
        && ProcessLimit is >= 2 and <= MaxProcesses && ClockDivisor is >= 1 and <= MaxDivisor;

    static bool ValidDisplay(string text)
    {
        if (string.IsNullOrEmpty(text)) return false;
        var parts = text.Split('@');
        var size = parts[0].Split('x');
        static float Number(string value) =>
            float.TryParse(value, NumberStyles.AllowDecimalPoint, CultureInfo.InvariantCulture, out var f) ? f : 0;
        float scale = parts.Length == 1 ? 1 : parts.Length == 2 ? Number(parts[1]) : 0;
        return size.Length == 2 && scale > 0 && size.All(v => Number(v) > 0 && float.IsFinite(Number(v) * scale));
    }

    static IEnumerable<string> Entries(string text) => text.Split(['\r', '\n'], StringSplitOptions.RemoveEmptyEntries);

    internal static bool ValidEnvironment(string text, bool system)
    {
        HashSet<string> names = new(StringComparer.Ordinal);
        foreach (string entry in Entries(text))
        {
            int split = entry.IndexOf('=');
            if (split <= 0 || entry.Contains('\0')) return false;
            var key = entry[..split];
            if (key != key.Trim() || !names.Add(key) ||
                key is "HOME" or "CFFIXED_USER_HOME" or "TMPDIR" or "FEATUREFLAGS_ENABLED" or
                    "FEATUREFLAGS_DISABLED" or "IUWP_TRACE" or "IUWP_INTERACTIVE" ||
                key.StartsWith("DYLD_", StringComparison.Ordinal) ||
                system && (key.StartsWith("LD_", StringComparison.Ordinal) || key.StartsWith("__XPC", StringComparison.Ordinal)))
                return false;
        }
        return true;
    }

    internal static DeveloperSettings Load(string path)
    {
        if (!File.Exists(path)) return new();
        using var json = JsonDocument.Parse(File.ReadAllText(path));
        var settings = json.Deserialize<DeveloperSettings>() ?? throw new InvalidDataException();
        bool Legacy(string property, string previous, JsonValueKind value) =>
            !json.RootElement.TryGetProperty(property, out _) &&
            json.RootElement.TryGetProperty(previous, out var old) && old.ValueKind == value;
        if (Legacy(nameof(ServiceProfile), "FullServices", JsonValueKind.True))
            settings = settings with { ServiceProfile = "full" };
        if (Legacy(nameof(PasteboardMode), "Pasteboard", JsonValueKind.False))
            settings = settings with { PasteboardMode = "off" };
        if (Legacy(nameof(NotificationMode), "Notifications", JsonValueKind.False))
            settings = settings with { NotificationMode = "off" };
        return settings.Valid ? settings : throw new InvalidDataException();
    }

    internal void Save(string path)
    {
        if (!Valid) throw new InvalidDataException();
        var temp = Path.Combine(Path.GetDirectoryName(path)!, Path.GetRandomFileName());
        try
        {
            File.WriteAllText(temp, JsonSerializer.Serialize(this, new JsonSerializerOptions { WriteIndented = true }));
            File.Move(temp, path, true);
        }
        finally { File.Delete(temp); }
    }

    internal LaunchPlan SystemPlan(string root, string volume, bool compatibilityClock)
    {
        if (!Valid) throw new InvalidDataException();
        var s = Enabled ? this : new DeveloperSettings();
        int divisor = Enabled ? (s.SystemNetwork == "off" ? s.ClockDivisor : 1) : (compatibilityClock ? 6 : 3);
        string data = s.ServiceProfile switch {
            "full" => volume + "-full",
            "custom" => volume + "-policy-" + Convert.ToHexString(SHA256.HashData(
                Encoding.UTF8.GetBytes(Path.GetFullPath(s.PolicyFile).ToUpperInvariant())))[..16],
            _ => volume
        };
        List<string> args = ["ios", "--boot", "--sysroot", root, "--system-data", data,
            "--boot-process-limit", s.ProcessLimit.ToString(CultureInfo.InvariantCulture)];
        if (s.Windowed) args.Add("--window");
        args.AddRange(["--network", s.SystemNetwork, "--boot-clock-divisor", divisor.ToString(CultureInfo.InvariantCulture)]);
        if (s.Output != "noDisplay") args.AddRange(["--display", s.SystemDisplay]);
        if (s.ServiceProfile == "custom") args.AddRange(["--service-policy", s.PolicyFile]);
        else args.AddRange(["--service-profile", s.ServiceProfile]);
        if (s.ServiceProfile == "idroid" || s.IdleExit) args.Add("--idle-exit");
        if (s.Output is "windowFrame" or "frame" or "touch")
        {
            var prefix = Path.Combine(Path.GetDirectoryName(volume)!, "capture-" + Guid.NewGuid().ToString("N"));
            if (s.Output == "touch") args.AddRange(["--boot-touch-test", prefix]);
            else args.AddRange(["--frame", prefix + ".bmp"]);
        }
        if (s.TimeoutMs > 0) args.AddRange(["--timeout-ms", s.TimeoutMs.ToString(CultureInfo.InvariantCulture)]);
        if (s.InstructionLimit > 0) args.AddRange(["--instruction-limit", s.InstructionLimit.ToString(CultureInfo.InvariantCulture)]);
        foreach (var value in Entries(s.GuestEnv)) args.AddRange(["--guest-env", value]);
        foreach (var value in Entries(s.SystemEnv)) args.AddRange(["--system-env", value]);
        if (s.GpuMode != "full") args.AddRange(["--gpu-mode", s.GpuMode]);
        if (s.Trace || s.IpcTrace) args.Add("--trace");
        var env = new Dictionary<string, string>();
        if (!s.SystemNpu) env["IUWP_COREML_NPU"] = "0";
        if (s.BootMetrics) env["IUWP_BOOT_METRICS"] = env["IUWP_PROFILE_TRANSLATION"] = "1";
        if (s.CpuCompositor) env["IUWP_BOOT_CPU_COMPOSITOR"] = "1";
        if (s.CpuHeadroom) env["IUWP_BOOT_CPU_HEADROOM"] = "1";
        if (s.IpcTrace) args.Add("--trace-boot-ipc");
        if (s.IpcReserve is bool reserve) env["IUWP_BOOT_IPC_RESERVE"] = reserve ? "1" : "0";
        if (s.NativeBodies is bool bodies) env["IUWP_BOOT_NATIVE_BODIES"] = bodies ? "1" : "0";
        if (s.NativeProducers is bool peers && s.NativeBodies != false) env["IUWP_BOOT_NATIVE_PRODUCERS"] = peers ? "1" : "0";
        bool log = s.SaveLogs || s.Trace || s.IpcTrace || s.BootMetrics || !s.Windowed ||
            Environment.GetEnvironmentVariable("INT_LAUNCHER_SESSION_LOG") == "1";
        return new(args.ToArray(), env, log ? "system" : null);
    }

    internal LaunchPlan AppPlan(string root, string identifier)
    {
        var s = Enabled ? this : new DeveloperSettings();
        List<string> args = ["run", "--window"];
        if (s.ReuseWindow) args.Add("--reuse-window");
        bool privateBoard = s.PasteboardMode is "local" or "isolated";
        args.AddRange([s.ForceUIKit || privateBoard ? "--uikit" : "--auto-uikit", "--sysroot", root]);
        if (s.AutoGroup) args.Add("--auto-group");
        if (s.PasteboardMode == "off") args.Add("--no-pasteboard");
        else if (privateBoard) args.Add($"--{s.PasteboardMode}-pasteboard");
        if (s.NotificationMode == "off") args.Add("--no-notifyd");
        else if (s.NotificationMode == "original") args.Add("--original-notifyd");
        if (s.AppNetwork != "off") args.AddRange(["--network", s.AppNetwork]);
        if (s.ServiceTrace) args.Add("--trace-services");
        if (s.Trace) args.Add("--trace");
        args.AddRange(["--display", s.AppDisplay, "--", identifier]);
        var env = new Dictionary<string, string>();
        if (!s.AppNpu) env["IUWP_COREML_NPU"] = "0";
        if (!s.Metal) env["IUWP_METAL"] = "0";
        return new(args.ToArray(), env, s.SaveLogs || s.Trace || s.ServiceTrace ? "app" : null);
    }
}
