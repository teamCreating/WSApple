using System.Globalization;
using System.Text.Json;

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
    public bool FullServices { get; init; }
    public bool SystemNpu { get; init; } = true;
    public bool AppNpu { get; init; } = true;
    public bool Metal { get; init; } = true;
    public bool ForceUIKit { get; init; }
    public bool ReuseWindow { get; init; } = true;
    public bool AutoGroup { get; init; } = true;
    public bool Pasteboard { get; init; } = true;
    public bool Notifications { get; init; } = true;
    public bool BootMetrics { get; init; }
    public bool ServiceTrace { get; init; }
    public bool Trace { get; init; }
    public bool SaveLogs { get; init; }

    internal bool Valid => Networks.Contains(SystemNetwork) && Networks.Contains(AppNetwork)
        && GpuModes.Contains(GpuMode) && Displays.Contains(SystemDisplay) && AppDisplays.Contains(AppDisplay)
        && ProcessLimit is >= 2 and <= MaxProcesses && ClockDivisor is >= 1 and <= MaxDivisor;

    internal static DeveloperSettings Load(string path)
    {
        if (!File.Exists(path)) return new();
        return JsonSerializer.Deserialize<DeveloperSettings>(File.ReadAllText(path)) is { Valid: true } settings
            ? settings : throw new InvalidDataException();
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
        var s = Enabled ? this : new DeveloperSettings();
        int divisor = Enabled ? (s.SystemNetwork == "off" ? s.ClockDivisor : 1) : (compatibilityClock ? 6 : 3);
        List<string> args = ["ios", "--boot", "--sysroot", root, "--system-data",
            s.FullServices ? volume + "-full" : volume, "--boot-process-limit",
            s.ProcessLimit.ToString(CultureInfo.InvariantCulture), "--window", "--network", s.SystemNetwork,
            "--boot-clock-divisor", divisor.ToString(CultureInfo.InvariantCulture), "--display", s.SystemDisplay];
        if (s.FullServices) args.AddRange(["--service-profile", "full"]);
        if (s.GpuMode != "full") args.AddRange(["--gpu-mode", s.GpuMode]);
        if (s.Trace) args.Add("--trace");
        var env = new Dictionary<string, string>();
        if (!s.SystemNpu) env["IUWP_COREML_NPU"] = "0";
        if (s.BootMetrics) env["IUWP_BOOT_METRICS"] = "1";
        bool log = s.SaveLogs || s.Trace || s.BootMetrics || Environment.GetEnvironmentVariable("INT_LAUNCHER_SESSION_LOG") == "1";
        return new(args.ToArray(), env, log ? "system" : null);
    }

    internal LaunchPlan AppPlan(string root, string identifier)
    {
        var s = Enabled ? this : new DeveloperSettings();
        List<string> args = ["run", "--window"];
        if (s.ReuseWindow) args.Add("--reuse-window");
        args.AddRange([s.ForceUIKit ? "--uikit" : "--auto-uikit", "--sysroot", root]);
        if (s.AutoGroup) args.Add("--auto-group");
        if (!s.Pasteboard) args.Add("--no-pasteboard");
        if (!s.Notifications) args.Add("--no-notifyd");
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
