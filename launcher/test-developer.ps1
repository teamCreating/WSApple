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
            "--display", "390x844@3", "--service-profile", "idroid", "--idle-exit"];
        string[] normalApp = ["run", "--window", "--reuse-window", "--auto-uikit", "--sysroot", "root",
            "--auto-group", "--display", "auto", "--", "app"];
        if (defaults.Enabled || !defaults.SystemPlan("root", "volume", false).Arguments.SequenceEqual(normalBoot)
            || !defaults.AppPlan("root", "app").Arguments.SequenceEqual(normalApp))
            throw new Exception("Default behavior changed");

        var custom = new DeveloperSettings {
            Enabled = true, SystemNetwork = "loopback", AppNetwork = "client", ClockDivisor = 7,
            GpuMode = "services", SystemNpu = false, AppNpu = false, Metal = false, ServiceProfile = "full",
            ForceUIKit = true, AutoGroup = false, ReuseWindow = false, NotificationMode = "off",
            PasteboardMode = "off", Trace = true, ServiceTrace = true, BootMetrics = true, ProcessLimit = 100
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
        if (boot.Arguments.Contains("--idle-exit") || off.EffectiveProfile != "idroid")
            throw new Exception("Profile defaults");
        File.WriteAllText(file, "{\"Enabled\":true,\"FullServices\":true}");
        if (DeveloperSettings.Load(file).EffectiveProfile != "full") throw new Exception("Full migration");
        File.WriteAllText(file, "{\"Pasteboard\":false,\"Notifications\":false}");
        var migrated = DeveloperSettings.Load(file);
        if (migrated.PasteboardMode != "off" || migrated.NotificationMode != "off") throw new Exception("App service migration");
        foreach (var mode in new[] { "local", "isolated" })
        {
            var app = (custom with { ForceUIKit = false, PasteboardMode = mode, NotificationMode = "original" }).AppPlan("root","app");
            if (!app.Arguments.Contains("--uikit") || !app.Arguments.Contains("--" + mode + "-pasteboard") ||
                !app.Arguments.Contains("--original-notifyd") || app.Arguments.Contains("--no-notifyd"))
                throw new Exception("Explicit app services");
        }
        var advanced = offline with {
            Output = "touch", TimeoutMs = 70000, InstructionLimit = ulong.MaxValue,
            GuestEnv = "LANG=en_US\r\nTEST=value with spaces", SystemEnv = "TEST=system",
            CpuCompositor = true, CpuHeadroom = true, IpcTrace = true, IpcReserve = false,
            NativeBodies = false, NativeProducers = true, IdleExit = true, SystemDisplay = "400x900@1.5"
        };
        var plan = advanced.SystemPlan("root", "volume", false);
        if (plan.Arguments.Contains("--window") || !plan.Arguments.Contains("--boot-touch-test") ||
            !plan.Arguments.Contains("--idle-exit") || !plan.Arguments.Contains("TEST=value with spaces") ||
            plan.Arguments.Count(x => x == "--guest-env") != 2 || Value(plan, "--system-env") != "TEST=system" ||
            Value(plan, "--instruction-limit") != "18446744073709551615" || Value(plan, "--timeout-ms") != "70000" ||
            plan.Environment["IUWP_BOOT_IPC_RESERVE"] != "0" || !plan.Arguments.Contains("--trace-boot-ipc") ||
            plan.Environment["IUWP_BOOT_NATIVE_BODIES"] != "0" || plan.Environment.ContainsKey("IUWP_BOOT_NATIVE_PRODUCERS") ||
            plan.Environment["IUWP_BOOT_CPU_HEADROOM"] != "1" || plan.Environment["IUWP_BOOT_CPU_COMPOSITOR"] != "1")
            throw new Exception("Boot feature translation");
        advanced.Save(file);
        if (File.ReadAllText(file).Contains("TEST=") || DeveloperSettings.Load(file).GuestEnv != "")
            throw new Exception("Session environment persisted");
        foreach (string mode in DeveloperSettings.Outputs)
        {
            var config = advanced with { Output = mode, ServiceProfile = "custom", PolicyFile = file };
            var run = config.SystemPlan("root", "volume", false);
            if (Value(run, "--service-policy") != file || run.Arguments.Contains("--service-profile") ||
                !Value(run, "--system-data").StartsWith("volume-policy-") ||
                run.Arguments.Contains("--window") != (mode is "window" or "windowFrame") ||
                run.Arguments.Contains("--frame") != (mode is "frame" or "windowFrame") ||
                run.Arguments.Contains("--display") != (mode != "noDisplay"))
                throw new Exception("Invalid output or policy: " + mode);
        }
        foreach (var bad in new[] {
            custom with { ServiceProfile = "lite" }, custom with { ServiceProfile = "custom" },
            custom with { Output = "headless" }, custom with { Output = "touch", TimeoutMs = 100 },
            custom with { GuestEnv = "A=1\nA=2" }, custom with { SystemEnv = "__XPC_TEST=1" },
            custom with { SystemDisplay = "NaNx10" }, custom with { SystemEnv = "HOME=bad" } })
            if (bad.Valid) throw new Exception("Invalid launch accepted");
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
