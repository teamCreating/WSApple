#requires -Version 7.4
# Exercise the same option translation and profile storage as the launcher without booting a guest.
$ErrorActionPreference = 'Stop'
$temp = [IO.Directory]::CreateTempSubdirectory('wsuap-options-')
try {
    Add-Type -TypeDefinition @"
#nullable enable
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
$(Get-Content "$PSScriptRoot/DeveloperSettings.cs" -Raw)

public static class DeveloperChecks
{
    public static void Run(string file)
    {
        var defaults = DeveloperSettings.Load(file);
        string[] normalBoot = ["ios", "--boot", "--sysroot", "root", "--system-data", "volume",
            "--boot-process-limit", "192", "--window", "--network", "off", "--boot-clock-divisor", "3",
            "--display", "390x844@3"];
        string[] normalApp = ["run", "--window", "--reuse-window", "--auto-uikit", "--sysroot", "root",
            "--auto-group", "--display", "auto", "--", "app"];
        if (defaults.Enabled || !defaults.SystemPlan("root", "volume", false).Arguments.SequenceEqual(normalBoot)
            || !defaults.AppPlan("root", "app").Arguments.SequenceEqual(normalApp))
            throw new Exception("Default behavior changed");

        var custom = new DeveloperSettings {
            Enabled = true, SystemNetwork = "loopback", AppNetwork = "client", ClockDivisor = 7,
            GpuMode = "services", SystemNpu = false, AppNpu = false, Metal = false, FullServices = true,
            ForceUIKit = true, AutoGroup = false, ReuseWindow = false, Notifications = false,
            Pasteboard = false, Trace = true, ServiceTrace = true, BootMetrics = true, ProcessLimit = 100
        };
        custom.Save(file);
        if (DeveloperSettings.Load(file) != custom) throw new Exception("Settings round-trip failed");
        var boot = custom.SystemPlan("root", "volume", true);
        var ipa = custom.AppPlan("root", "app");
        string Value(LaunchPlan p, string option) => p.Arguments[Array.IndexOf(p.Arguments, option) + 1];
        if (Value(boot, "--boot-clock-divisor") != "1" || Value(boot, "--network") != "loopback" ||
            Value(boot, "--boot-process-limit") != "100" || Value(boot, "--system-data") == "volume" ||
            Value(boot, "--service-profile") != "full" || Value(boot, "--gpu-mode") != "services" ||
            !boot.Arguments.Contains("--trace") || boot.Environment["IUWP_COREML_NPU"] != "0" ||
            boot.Environment["IUWP_BOOT_METRICS"] != "1" || boot.LogKind != "system")
            throw new Exception("System launch settings");
        var offline = custom with { SystemNetwork = "off" };
        if (Value(offline.SystemPlan("root", "volume", true), "--boot-clock-divisor") != "7")
            throw new Exception("Offline divisor");
        if (Value(ipa, "--network") != "client" || ipa.Environment["IUWP_METAL"] != "0" ||
            ipa.Environment["IUWP_COREML_NPU"] != "0" || ipa.LogKind != "app" ||
            ipa.Arguments.Intersect(new[] {"--reuse-window", "--auto-group", "--auto-uikit"}).Any() ||
            new[] {"--uikit", "--no-pasteboard", "--no-notifyd", "--trace", "--trace-services"}.Except(ipa.Arguments).Any())
            throw new Exception("Application launch settings");
        var off = custom with { Enabled = false };
        if (!off.AppPlan("root", "app").Arguments.SequenceEqual(normalApp)
            || !off.SystemPlan("root", "volume", false).Arguments.SequenceEqual(normalBoot)
            || off.AppPlan("root", "app").Environment.Count != 0
            || Value(off.SystemPlan("root", "volume", true), "--boot-clock-divisor") != "6")
            throw new Exception("Disabled overrides leaked");
        foreach (var invalid in new[] { custom with { GpuMode = "unknown" }, custom with { ProcessLimit = 225 },
                     custom with { ClockDivisor = 0 }, custom with { AppNetwork = "--trace" } })
        {
            File.WriteAllText(file, JsonSerializer.Serialize(invalid));
            try { DeveloperSettings.Load(file); throw new Exception("Accepted invalid settings"); }
            catch (InvalidDataException) { }
        }
    }
}
"@
    [Launcher.DeveloperChecks]::Run((Join-Path $temp.FullName 'developer.json'))
    Write-Output 'Developer defaults, launch plans, isolation, validation and persistence OK'
} finally {
    $temp.Delete($true)
}
