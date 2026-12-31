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
        void Choices(ComboBox box, string[] values)
        {
            foreach (var key in values)
                box.Items.Add(new ComboBoxItem { Tag = key, Content = char.IsDigit(key[0]) ? key : strings.GetString("Dev_" + key) });
        }
        Choices(Gpu, DeveloperSettings.GpuModes);
        Choices(SystemNetwork, DeveloperSettings.Networks);
        Choices(AppNetwork, DeveloperSettings.Networks);
        Choices(SystemDisplay, DeveloperSettings.Displays);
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
        AppDisplay.SelectedIndex = Array.IndexOf(DeveloperSettings.AppDisplays, s.AppDisplay);
        Processes.Value = s.ProcessLimit;
        Clock.Value = s.ClockDivisor;
        SystemNpu.IsChecked = s.SystemNpu;
        AppNpu.IsChecked = s.AppNpu;
        FullServices.IsChecked = s.FullServices;
        Metal.IsChecked = s.Metal;
        ForceUIKit.IsChecked = s.ForceUIKit;
        ReuseWindow.IsChecked = s.ReuseWindow;
        AutoGroup.IsChecked = s.AutoGroup;
        Notifications.IsChecked = s.Notifications;
        Pasteboard.IsChecked = s.Pasteboard;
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

    void NetworkChanged(object sender, SelectionChangedEventArgs args)
    {
        if (SystemNetwork.SelectedItem == null) return;
        Clock.IsEnabled = Selected(SystemNetwork) == "off";
        ClockHint.Text = strings.GetString(Clock.IsEnabled ? "DevClockHint" : "DevRealtime");
    }

    void Reset(ContentDialog sender, ContentDialogButtonClickEventArgs args)
    {
        args.Cancel = true;
        Populate(new());
        Sections.SelectedItem = SystemTab;
    }

    void Apply(ContentDialog sender, ContentDialogButtonClickEventArgs args)
    {
        if (!double.IsInteger(Processes.Value) || !double.IsInteger(Clock.Value))
        {
            if (!EnableDeveloper.IsOn) { Settings = Settings with { Enabled = false }; return; }
            Sections.SelectedItem = SystemTab;
            Validation.Visibility = Visibility.Visible;
            args.Cancel = true;
            return;
        }
        Settings = new() {
            Enabled = EnableDeveloper.IsOn, GpuMode = Selected(Gpu),
            SystemNetwork = Selected(SystemNetwork), AppNetwork = Selected(AppNetwork),
            SystemDisplay = Selected(SystemDisplay), AppDisplay = Selected(AppDisplay),
            ProcessLimit = (int)Processes.Value, ClockDivisor = (int)Clock.Value,
            SystemNpu = SystemNpu.IsChecked == true, AppNpu = AppNpu.IsChecked == true,
            FullServices = FullServices.IsChecked == true, Metal = Metal.IsChecked == true,
            ForceUIKit = ForceUIKit.IsChecked == true, ReuseWindow = ReuseWindow.IsChecked == true,
            AutoGroup = AutoGroup.IsChecked == true, Pasteboard = Pasteboard.IsChecked == true,
            Notifications = Notifications.IsChecked == true, SaveLogs = SaveLogs.IsChecked == true,
            BootMetrics = BootMetrics.IsChecked == true, ServiceTrace = ServiceTrace.IsChecked == true,
            Trace = Trace.IsChecked == true
        };
    }
}
