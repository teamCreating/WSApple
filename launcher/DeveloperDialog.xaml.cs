using System.Globalization;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.Windows.ApplicationModel.Resources;

namespace Launcher;

public sealed partial class DeveloperDialog : ContentDialog
{
    readonly ResourceLoader strings = new();
    internal DeveloperSettings Settings { get; private set; }

    internal DeveloperDialog(DeveloperSettings settings)
    {
        Settings = settings;
        InitializeComponent();
        Processes.Maximum = DeveloperSettings.MaxProcesses;
        Clock.Maximum = DeveloperSettings.MaxDivisor;
        void Choices(ComboBox box, string[] values, string prefix = "Dev_")
        {
            foreach (var key in values)
            {
                var item = new ComboBoxItem { Tag = key, Content = char.IsDigit(key[0]) ? key : strings.GetString(prefix + key) };
                Microsoft.UI.Xaml.Automation.AutomationProperties.SetAutomationId(item, prefix + key);
                box.Items.Add(item);
            }
        }
        Choices(Profile, DeveloperSettings.Profiles, "Profile_");
        Choices(OutputMode, DeveloperSettings.Outputs, "Output_");
        Choices(Gpu, DeveloperSettings.GpuModes);
        Choices(SystemNetwork, DeveloperSettings.Networks);
        Choices(Pasteboard, DeveloperSettings.Pasteboards, "Board_");
        Choices(Notifications, DeveloperSettings.Notifications, "Notify_");
        Choices(AppNetwork, DeveloperSettings.Networks);
        SystemDisplay.ItemsSource = DeveloperSettings.Displays;
        Choices(AppDisplay, DeveloperSettings.AppDisplays);
        Populate(settings);
    }

    void Populate(DeveloperSettings s)
    {
        EnableDeveloper.IsOn = s.Enabled;
        Gpu.SelectedIndex = Array.IndexOf(DeveloperSettings.GpuModes, s.GpuMode);
        SystemNetwork.SelectedIndex = Array.IndexOf(DeveloperSettings.Networks, s.SystemNetwork);
        AppNetwork.SelectedIndex = Array.IndexOf(DeveloperSettings.Networks, s.AppNetwork);
        SystemDisplay.SelectedIndex = Array.IndexOf(DeveloperSettings.Displays, s.SystemDisplay);
        SystemDisplay.Text = s.SystemDisplay;
        AppDisplay.SelectedIndex = Array.IndexOf(DeveloperSettings.AppDisplays, s.AppDisplay);
        Processes.Value = s.ProcessLimit;
        Clock.Value = s.ClockDivisor;
        SystemNpu.IsChecked = s.SystemNpu;
        AppNpu.IsChecked = s.AppNpu;
        Policy.Text = s.PolicyFile;
        Profile.SelectedIndex = Array.IndexOf(DeveloperSettings.Profiles, s.ServiceProfile);
        manualIdle = s.IdleExit;
        UpdateIdle();
        OutputMode.SelectedIndex = Array.IndexOf(DeveloperSettings.Outputs, s.Output);
        Timeout.Text = s.TimeoutMs == 0 ? "" : s.TimeoutMs.ToString(CultureInfo.InvariantCulture);
        Instructions.Text = s.InstructionLimit == 0 ? "" : s.InstructionLimit.ToString(CultureInfo.InvariantCulture);
        SystemEnv.Text = s.SystemEnv;
        GuestEnv.Text = s.GuestEnv;
        CpuCompositor.IsChecked = s.CpuCompositor;
        CpuHeadroom.IsChecked = s.CpuHeadroom;
        IpcReserve.IsChecked = s.IpcReserve;
        NativeBodies.IsChecked = s.NativeBodies;
        NativeProducers.IsChecked = s.NativeProducers;
        IpcTrace.IsChecked = s.IpcTrace;
        Metal.IsChecked = s.Metal;
        ForceUIKit.IsChecked = s.ForceUIKit;
        ReuseWindow.IsChecked = s.ReuseWindow;
        AutoGroup.IsChecked = s.AutoGroup;
        Notifications.SelectedIndex = Array.IndexOf(DeveloperSettings.Notifications, s.NotificationMode);
        Pasteboard.SelectedIndex = Array.IndexOf(DeveloperSettings.Pasteboards, s.PasteboardMode);
        BootMetrics.IsChecked = s.BootMetrics;
        ServiceTrace.IsChecked = s.ServiceTrace;
        Trace.IsChecked = s.Trace;
        SaveLogs.IsChecked = s.SaveLogs;
        Validation.Visibility = Visibility.Collapsed;
        UpdateVisibility();
    }

    void Refresh(object sender, RoutedEventArgs e) => UpdateVisibility();

    void UpdateVisibility()
    {
        Editor.Visibility = EnableDeveloper.IsOn ? Visibility.Visible : Visibility.Collapsed;
    }

    void SwitchSection(SelectorBar sender, SelectorBarSelectionChangedEventArgs args)
    {
        if (Viewport == null) return;
        SystemSection.Visibility = sender.SelectedItem == SystemTab ? Visibility.Visible : Visibility.Collapsed;
        AppSection.Visibility = sender.SelectedItem == AppTab ? Visibility.Visible : Visibility.Collapsed;
        TraceSection.Visibility = sender.SelectedItem == TraceTab ? Visibility.Visible : Visibility.Collapsed;
        Viewport.ChangeView(null, 0, null, true);
    }

    static string Selected(ComboBox box) => (string)((ComboBoxItem)box.SelectedItem).Tag;

    bool manualIdle;
    void ProfileChanged(object sender, SelectionChangedEventArgs args)
    {
        if (Profile.SelectedItem == null) return;
        if (Idle.IsEnabled) manualIdle = Idle.IsChecked == true;
        UpdateIdle();
    }

    void UpdateIdle()
    {
        var profile = Selected(Profile);
        Policy.Visibility = profile == "custom" ? Visibility.Visible : Visibility.Collapsed;
        ProfileHint.Text = strings.GetString("ProfileHint_" + profile);
        Idle.IsEnabled = profile != "idroid";
        Idle.IsChecked = !Idle.IsEnabled || manualIdle;
    }

    void OutputChanged(object sender, SelectionChangedEventArgs args)
    {
        if (OutputMode.SelectedItem == null) return;
        string mode = Selected(OutputMode);
        SystemDisplay.IsEnabled = mode != "noDisplay";
        OutputHint.Text = strings.GetString(mode is "window" or "windowFrame" ? "BootWindowHint" : "BootLimitHint");
    }

    void BodiesChanged(object sender, RoutedEventArgs args)
    {
        if (NativeProducers != null) NativeProducers.IsEnabled = NativeBodies.IsChecked != false;
    }

    void BoardChanged(object sender, SelectionChangedEventArgs args)
    {
        if (Pasteboard.SelectedItem != null)
            ForceUIKit.IsEnabled = Selected(Pasteboard) is not ("local" or "isolated");
    }

    void NetworkChanged(object sender, SelectionChangedEventArgs args)
    {
        if (SystemNetwork.SelectedItem == null) return;
        Clock.IsEnabled = Selected(SystemNetwork) == "off";
        ClockHint.Text = strings.GetString(Clock.IsEnabled ? "DevClockHint" : "DevRealtime");
    }

    bool reset;
    void Reset(ContentDialog sender, ContentDialogButtonClickEventArgs args)
    {
        args.Cancel = true;
        reset = true;
        Populate(new());
        Sections.SelectedItem = SystemTab;
    }

    void Apply(ContentDialog sender, ContentDialogButtonClickEventArgs args)
    {
        void Reject(string key)
        {
            Sections.SelectedItem = SystemTab;
            Validation.Text = strings.GetString(key);
            Validation.Visibility = Visibility.Visible;
            args.Cancel = true;
        }
        if (!EnableDeveloper.IsOn)
        {
            Settings = reset ? new() : Settings with { Enabled = false };
            return;
        }
        if (!double.IsInteger(Processes.Value) || !double.IsInteger(Clock.Value))
        {
            Reject("BootInvalidNumbers");
            return;
        }
        uint timeout = 0;
        ulong instructions = 0;
        if ((Timeout.Text.Length > 0 && (!uint.TryParse(Timeout.Text, NumberStyles.None, CultureInfo.InvariantCulture, out timeout) || timeout == 0)) ||
            (Instructions.Text.Length > 0 && (!ulong.TryParse(Instructions.Text, NumberStyles.None, CultureInfo.InvariantCulture, out instructions) || instructions == 0)))
        { Reject("BootInvalidNumbers"); return; }
        if (Selected(Profile) == "custom" && (!Path.IsPathFullyQualified(Policy.Text) || !File.Exists(Policy.Text)))
        { Reject("BootInvalidPolicy"); return; }
        if (!DeveloperSettings.ValidEnvironment(GuestEnv.Text, false) || !DeveloperSettings.ValidEnvironment(SystemEnv.Text, true))
        { Reject("BootInvalidEnv"); return; }
        var next = new DeveloperSettings {
            Enabled = EnableDeveloper.IsOn, GpuMode = Selected(Gpu),
            SystemNetwork = Selected(SystemNetwork), AppNetwork = Selected(AppNetwork),
            SystemDisplay = SystemDisplay.Text.Trim(), AppDisplay = Selected(AppDisplay),
            ProcessLimit = (int)Processes.Value, ClockDivisor = (int)Clock.Value,
            SystemNpu = SystemNpu.IsChecked == true, AppNpu = AppNpu.IsChecked == true,
            ServiceProfile = Selected(Profile), PolicyFile = Policy.Text,
            IdleExit = Idle.IsEnabled ? Idle.IsChecked == true : manualIdle,
            Output = Selected(OutputMode), TimeoutMs = timeout, InstructionLimit = instructions,
            GuestEnv = GuestEnv.Text, SystemEnv = SystemEnv.Text,
            CpuCompositor = CpuCompositor.IsChecked == true, CpuHeadroom = CpuHeadroom.IsChecked == true,
            IpcReserve = IpcReserve.IsChecked, NativeBodies = NativeBodies.IsChecked,
            NativeProducers = NativeProducers.IsChecked, IpcTrace = IpcTrace.IsChecked == true,
            Metal = Metal.IsChecked == true,
            ForceUIKit = ForceUIKit.IsChecked == true, ReuseWindow = ReuseWindow.IsChecked == true,
            AutoGroup = AutoGroup.IsChecked == true, PasteboardMode = Selected(Pasteboard),
            NotificationMode = Selected(Notifications), SaveLogs = SaveLogs.IsChecked == true,
            BootMetrics = BootMetrics.IsChecked == true, ServiceTrace = ServiceTrace.IsChecked == true,
            Trace = Trace.IsChecked == true
        };
        if (next.Output == "touch" && next.SystemNetwork != "off") { Reject("BootTouchOffline"); return; }
        if (!next.Windowed && timeout == 0 && instructions == 0) { Reject("BootLimitHint"); return; }
        if (!next.Valid) { Reject("BootInvalidDisplay"); return; }
        Settings = next;
    }
}
