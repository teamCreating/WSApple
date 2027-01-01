using System.Diagnostics;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using static Launcher.Runtime;

namespace Launcher;

public sealed partial class MainWindow
{
    StackPanel? iosPage;
    WsmBridge? wsm;
    bool refreshAfterWsm;
    static string WsmConfig => Path.Combine(State, "wsm-launcher.txt");
    string MacText(string key) => resources.GetString(key);

    async void PlatformChanged(SelectorBar sender, SelectorBarSelectionChangedEventArgs args)
    {
        if (!profileReady || busy) return;
        bool mac = sender.SelectedItem == MacTab;
        MacPage.Visibility = mac ? Visibility.Visible : Visibility.Collapsed;
        StorageItem.Visibility = Capabilities.Visibility = DeveloperItem.Visibility =
            mac ? Visibility.Collapsed : Visibility.Visible;
        if (!mac)
        {
            ShowPage(iosPage ?? Setup);
            ShowDeveloperStatus();
            return;
        }
        Setup.Visibility = Modes.Visibility = Apps.Visibility = Visibility.Collapsed;
        DeveloperBadge.Visibility = Settings.Visibility = Back.Visibility = Visibility.Collapsed;
        Heading.Text = "macOS";
        Summary.Text = MacText("MacSummary");
        Scroller.ChangeView(null, 0, null, true);
        await MacWork(LoadMac);
    }

    Task MacWork(Func<Task> action) => Work(async () => {
        try { await action(); }
        catch (WsmBridge.StoreError ex)
        {
            var key = ex.Message switch {
                "invalid_name" => "MacInvalidName",
                "invalid_instance" or "invalid_data" => "MacInvalidInstance",
                "runtime_changed" or "invalid_runtime" or "runtime_unavailable" => "MacInvalidRuntime",
                _ => "MacStoreError"
            };
            Message(MacText(key) + " (" + ex.Message + ")", InfoBarSeverity.Error);
        }
        catch (TimeoutException) { Message(MacText("MacTimeout"), InfoBarSeverity.Error); }
        catch (Exception ex) when (ex is IOException or System.Text.Json.JsonException or
            System.ComponentModel.Win32Exception or UnauthorizedAccessException or InvalidDataException)
        {
            Message(MacText("MacFailure") + " " + ex.Message, InfoBarSeverity.Error);
        }
    });

    async Task LoadMac()
    {
        refreshAfterWsm = false;
        wsm = null;
        MacRows.Children.Clear();
        MacOpen.IsEnabled = false;
        MacEmpty.Visibility = MacLibrary.Visibility = Visibility.Collapsed;
        MacStatus.Text = MacText("MacMissing");
        MacLocation.Text = "";
        bool saved = File.Exists(WsmConfig);
        MacDisconnect.Visibility = saved ? Visibility.Visible : Visibility.Collapsed;
        var folder = saved ? File.ReadAllText(WsmConfig).Trim() :
            new[] { Path.Combine(Runtime.Root, "build", "WSM"), Path.Combine(Runtime.Root, "wsm", "target", "launcher") }
                .FirstOrDefault(p => File.Exists(Path.Combine(p, WsmBridge.LauncherFile)));
        if (folder == null) return;
        MacLocation.Text = folder;
        wsm = new WsmBridge(folder);
        MacOpen.IsEnabled = true;
        MacLibrary.Visibility = Visibility.Visible;
        MacStatus.Text = MacText("MacReady");
        ShowProgress("MacReading");
        var instances = await wsm.List();
        MacEmpty.Visibility = instances.Length == 0 ? Visibility.Visible : Visibility.Collapsed;
        foreach (var item in instances)
        {
            var row = new StackPanel { Spacing = 8 };
            row.Children.Add(new TextBlock { Text = item.Name, TextWrapping = TextWrapping.Wrap,
                Style = (Style)Application.Current.Resources["BodyStrongTextBlockStyle"] });
            row.Children.Add(new TextBlock { Text = $"macOS {item.Version} · {item.Build}",
                Style = (Style)Application.Current.Resources["Detail"] });
            var actions = new StackPanel { Spacing = 8, Orientation = Orientation.Horizontal };
            foreach (bool edit in new[] { false, true })
            {
                var button = new Button { Content = MacText(edit ? "MacEdit" : "MacShow") };
                Microsoft.UI.Xaml.Automation.AutomationProperties.SetAutomationId(button,
                    (edit ? "MacEdit-" : "MacShow-") + item.Id);
                button.Click += async (_, _) => await MacWork(() => StartWsm(item.Id, edit));
                actions.Children.Add(button);
            }
            row.Children.Add(actions);
            MacRows.Children.Add(new Border { Style = (Style)Application.Current.Resources["Card"], Child = row });
        }
    }

    async void RefreshMac(object sender, RoutedEventArgs args) => await MacWork(LoadMac);
    async void RefreshAfterWsm(object sender, WindowActivatedEventArgs args)
    {
        if (refreshAfterWsm && args.WindowActivationState != WindowActivationState.Deactivated &&
            !busy && Platforms.SelectedItem == MacTab)
            await MacWork(LoadMac);
    }
    async void OpenWsm(object sender, RoutedEventArgs args) => await MacWork(() => StartWsm());

    Task StartWsm(string? id = null, bool edit = false)
    {
        if (wsm != null)
        {
            using var process = Process.Start(wsm.OpenCommand(id, edit)) ?? throw new IOException();
            refreshAfterWsm = true;
            Record("Opened WSM");
        }
        return Task.CompletedTask;
    }

    async void ConnectWsm(object sender, RoutedEventArgs args) => await MacWork(async () => {
        if (await Pick(".exe") is not string file) return;
        if (!string.Equals(Path.GetFileName(file), WsmBridge.LauncherFile, StringComparison.OrdinalIgnoreCase))
        {
            Message(MacText("MacMissing"), InfoBarSeverity.Warning);
            return;
        }
        var bridge = new WsmBridge(Path.GetDirectoryName(file)!);
        if (await new ContentDialog {
            XamlRoot = Root.XamlRoot, Title = MacText("MacTrustTitle"),
            Content = MacText("MacTrust") + "\n\n" + bridge.Folder,
            PrimaryButtonText = MacText("MacAllow"), CloseButtonText = MacText("CancelExport"),
            DefaultButton = ContentDialogButton.Close
        }.ShowAsync() != ContentDialogResult.Primary) return;
        Directory.CreateDirectory(State);
        File.WriteAllText(WsmConfig, bridge.Folder);
        await LoadMac();
    });

    async void DisconnectWsm(object sender, RoutedEventArgs args) => await MacWork(async () => {
        File.Delete(WsmConfig);
        await LoadMac();
    });

    async void ImportMac(object sender, RoutedEventArgs args) => await MacWork(async () => {
        if (wsm == null || await Folder() is not string path) return;
        ShowProgress("MacImporting");
        await wsm.Import(path);
        await LoadMac();
        Message(MacText("MacImported"), InfoBarSeverity.Success);
    });

    async void CreateMac(object sender, RoutedEventArgs args) => await MacWork(async () => {
        if (wsm == null) return;
        ShowProgress("MacCatalog");
        var systems = await wsm.Catalog();
        elapsedTimer.Stop();
        ProgressPanel.Visibility = Visibility.Collapsed;
        if (systems.Length == 0)
        {
            Message(MacText("MacNoFirmware"), InfoBarSeverity.Informational);
            return;
        }
        var name = new TextBox { Header = MacText("MacName"), MaxLength = 128 };
        var choices = new ComboBox { Header = MacText("MacFirmware"), HorizontalAlignment = HorizontalAlignment.Stretch };
        foreach (var system in systems)
            choices.Items.Add($"macOS {system.Version} · {system.Build} · {system.Board}");
        choices.SelectedIndex = 0;
        var path = new TextBlock { Text = systems[0].Runtime, Style = (Style)Application.Current.Resources["Detail"] };
        choices.SelectionChanged += (_, _) => {
            if (choices.SelectedIndex >= 0) path.Text = systems[choices.SelectedIndex].Runtime;
        };
        var dialog = new ContentDialog {
            XamlRoot = Root.XamlRoot, Title = MacText("MacNew"),
            Content = new StackPanel { Spacing = 10, Children = { name, choices, path } },
            PrimaryButtonText = MacText("MacNew"), IsPrimaryButtonEnabled = false,
            CloseButtonText = MacText("CancelExport")
        };
        name.TextChanged += (_, _) => dialog.IsPrimaryButtonEnabled = !string.IsNullOrWhiteSpace(name.Text);
        if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
        ShowProgress("MacCreating");
        await wsm.Create(name.Text, systems[choices.SelectedIndex]);
        await LoadMac();
        Message(MacText("MacCreated"), InfoBarSeverity.Success);
    });
}
