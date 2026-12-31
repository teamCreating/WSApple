using Microsoft.UI.Xaml;
using Microsoft.Win32;
using System.Runtime.InteropServices;
using System.Text.Json;

namespace Launcher;

public sealed partial class MainWindow
{
    sealed record Probe(string Status, string Name);
    bool canBoot;
    static string ProbeScript => Path.Combine(AppContext.BaseDirectory, "capabilities.py");

    void UpdateModeDetails()
    {
        bool installed = File.Exists(Runtime.Host) && File.Exists(Runtime.Python)
            && File.Exists(Path.Combine(Runtime.Root, "iNT/build/Runtime/iUWPUIKit.dylib"))
            && File.Exists(Path.Combine(Runtime.Root, "iNT/tools/ipa.py"));
        ModeDetails.Text = resources.GetString(!installed ? "DeviceRuntime" : system.Length == 0
            ? "DeviceSetup" : canBoot ? "DeviceModes" : "DeviceApps");
    }

    async Task<Probe> ProbeAsync(string kind)
    {
        if (kind == "npu" && RuntimeInformation.OSArchitecture != Architecture.X64)
            return new("Platform", "");
        if (!File.Exists(ProbeScript) || !File.Exists(Runtime.Python)) return new("ProbeMissing", "");
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(lifetime.Token);
        timeout.CancelAfter(TimeSpan.FromSeconds(12));
        try
        {
            var json = await Task.Run(() => Runtime.Run(Runtime.Python,
                ["-I", "-B", "-X", "utf8", ProbeScript, kind], capture: true, token: timeout.Token));
            return JsonSerializer.Deserialize<Probe>(json, JsonSerializerOptions.Web) ?? new("Failed", "");
        }
        catch (Exception ex) when (ex is IOException or JsonException or OperationCanceledException
            or System.ComponentModel.Win32Exception or InvalidOperationException)
        {
            if (!lifetime.IsCancellationRequested) Record($"{kind} probe: {ex.GetType().Name}");
            return new("Failed", "");
        }
    }

    async void RescanClick(object sender, RoutedEventArgs e) => await ScanCapabilities();

    async Task ScanCapabilities()
    {
        if (!Rescan.IsEnabled) return;
        Rescan.IsEnabled = false;
        DeviceSummary.Text = resources.GetString("DeviceScan");
        GpuName.Text = "GPU";
        NpuName.Text = "NPU";
        GpuDetails.Text = NpuDetails.Text = "";
        UpdateModeDetails();
        string state(Probe result) => resources.GetString(result.Status == "ProbeMissing"
            ? "DeviceMissing" : "Device" + result.Status);
        string details(string kind, Probe result) => resources.GetString(result.Status == "ProbeMissing"
            ? result.Status : kind + result.Status);
        string deviceName(Probe result) => string.IsNullOrWhiteSpace(result.Name)
            ? resources.GetString("DeviceUnknown") : result.Name;
        try
        {
            string? cpu = null;
            try
            {
                cpu = Registry.GetValue(@"HKEY_LOCAL_MACHINE\HARDWARE\DESCRIPTION\System\CentralProcessor\0",
                    "ProcessorNameString", null) as string;
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.Security.SecurityException) { }
            CpuName.Text = $"CPU · {cpu?.Trim() ?? RuntimeInformation.OSArchitecture.ToString()}";
            // Each driver runs in its own short-lived process, outside the UI thread.
            var results = await Task.WhenAll(ProbeAsync("gpu"), ProbeAsync("npu"));
            if (lifetime.IsCancellationRequested) return;
            var gpu = results[0];
            var npu = results[1];
            GpuName.Text = $"GPU · {deviceName(gpu)}";
            NpuName.Text = $"NPU · {deviceName(npu)}";
            GpuDetails.Text = details("Gpu", gpu);
            NpuDetails.Text = details("Npu", npu);
            DeviceSummary.Text = string.Format(resources.GetString("DeviceStatus"), state(gpu), state(npu));
            Record($"GPU: {gpu.Status}, NPU: {npu.Status}");
        }
        finally { if (!lifetime.IsCancellationRequested) Rescan.IsEnabled = true; }
    }
}
