using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.UI.Xaml.Media.Imaging;
using System.Text.Json;
using Windows.Storage.Pickers;
using static Launcher.Runtime;

namespace Launcher;

public sealed partial class MainWindow : Window
{
    string library = "", system = "", image = "";
    string storage = State;
    string Destination => Path.Combine(storage, "24C69");
    string StorageFile => Path.Combine(State, "storage.txt");
    CancellationTokenSource? download;
    bool busy, booting;
    int activeApps;

    public MainWindow()
    {
        InitializeComponent();
        Activated += RefreshAfterWsm;
        Closed += (_, _) => lifetime.Cancel();
        elapsedTimer.Tick += (_, _) => Elapsed.Text = elapsed.Elapsed.ToString(elapsed.Elapsed.TotalHours >= 1
            ? @"h\:mm\:ss" : @"mm\:ss");
        InitializeLogos();
        SystemBackdrop = new Microsoft.UI.Xaml.Media.MicaBackdrop();
        AppWindow.Closing += (_, e) => {
            if (!busy) return;
            e.Cancel = true;
            Message("请等待当前操作完成，下载可以暂停。");
        };
    }

    void ResizeLayout(object sender, SizeChangedEventArgs e)
    {
        var width = e.NewSize.Width;
        bool compact = width <= 640, wide = width >= 1008;
        double inset = compact ? 16 : 32;
        double side = Math.Max(inset, Math.Floor((width - 1024) / 2));
        Body.Padding = new Thickness(side, inset, side, inset);
        Brand.Width = Brand.Height = compact ? 64 : 96;
        DownloadActions.Orientation = width < 400 ? Orientation.Vertical : Orientation.Horizontal;
        MacActions.Orientation = MacCommands.Orientation = compact ? Orientation.Vertical : Orientation.Horizontal;
        foreach (var grid in new[] { Steps, ModeGrid, Tools })
        {
            bool across = grid == Tools ? !compact : wide;
            grid.ColumnSpacing = across ? 16 : 0;
            grid.RowSpacing = across ? 0 : 12;
            if (grid != Tools)
                grid.ColumnDefinitions[1].Width = across ? new GridLength(1, GridUnitType.Star) : new GridLength(0);
            var second = (FrameworkElement)grid.Children[1];
            Grid.SetColumn(second, across ? 1 : 0);
            Grid.SetRow(second, across ? 0 : 1);
        }
    }

    void InitializeLogos()
    {
        var file = Path.Combine(State, "logo.txt");
        var selected = "wsuap-logo";
        try { if (File.Exists(file)) selected = File.ReadAllText(file).Trim(); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }

        foreach (var (id, name) in new[] {
            ("wsuap-logo", "笑脸窗口"), ("wsuap-logo-retro", "复古电脑"),
            ("wsuap-logo-phone", "活力手机"), ("wsuap-logo-cube", "蓝绿立方")
        })
        {
            var assets = Path.Combine(AppContext.BaseDirectory, "Assets");
            var uri = new Uri(Path.Combine(assets, id + ".png"));
            var bitmap = new BitmapImage { DecodePixelWidth = 256, UriSource = uri };
            void ApplyLogo()
            {
                Brand.Source = bitmap;
                AppWindow.SetIcon(Path.Combine(assets, id + ".ico"));
                Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(Brand, "WSUAP · " + name);
            }
            if (Brand.Source == null || selected == id) ApplyLogo();

            var panel = new StackPanel { Spacing = 4 };
            panel.Children.Add(new Image { Source = bitmap, Width = 80, Height = 80 });
            panel.Children.Add(new TextBlock { Text = name, HorizontalAlignment = HorizontalAlignment.Center });
            var button = new Button { Content = panel, Padding = new Thickness(6) };
            Microsoft.UI.Xaml.Automation.AutomationProperties.SetName(button, name);
            button.Click += (_, _) => {
                try
                {
                    Directory.CreateDirectory(State);
                    File.WriteAllText(file, id);
                    ApplyLogo();
                    LogoMenu.Hide();
                }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
                { Message("无法保存 Logo 选择：" + ex.Message, InfoBarSeverity.Error); }
            };
            Grid.SetRow(button, LogoChoices.Children.Count / 2);
            Grid.SetColumn(button, LogoChoices.Children.Count % 2);
            LogoChoices.Children.Add(button);
        }
    }

    void Message(string text, InfoBarSeverity severity = InfoBarSeverity.Informational, bool record = true)
    {
        if (record && text.Length > 0) Record($"{severity}: {text}");
        Notice.Message = text;
        Notice.Severity = severity;
        Notice.IsOpen = text.Length > 0;
    }

    readonly DispatcherTimer elapsedTimer = new() { Interval = TimeSpan.FromSeconds(1) };
    readonly System.Diagnostics.Stopwatch elapsed = new();
    string? progressStage;
    int operationId;

    void ShowProgress(string stage, long done = 0, long total = 0)
    {
        if (!elapsedTimer.IsEnabled)
        {
            elapsed.Restart();
            Elapsed.Text = "00:00";
            elapsedTimer.Start();
        }
        if (progressStage != stage)
        {
            Record($"Stage: {stage}");
            progressStage = stage;
        }
        var label = resources.GetString(stage);
        var detail = stage switch {
            "ImageDownload" or "ImageHash" or "IpaHash" when total > 0 =>
                $"  ·  {done / 1048576d:N1} / {total / 1048576d:N1} MiB",
            "ImageServices" when done > 0 => string.Format(resources.GetString("Extracted"), done),
            "UpdateDownload" => "",
            _ when total > 0 => $"  ·  {done:N0} / {total:N0}",
            _ => ""
        };
        ProgressLabel.Text = label + detail;
        Progress.IsIndeterminate = total <= 0;
        Progress.Value = total > 0 ? 100d * Math.Clamp(done, 0, total) / total : 0;
        ProgressValue.Text = total > 0 ? $"{Progress.Value:F1}%" : "";
        ProgressPanel.Visibility = Visibility.Visible;
    }

    Action<string> InstallProgress()
    {
        int id = operationId;
        long extracted = 0;
        return line => {
            var fields = line.Split(' ');
            if (fields.Length != 4 || !long.TryParse(fields[2], out long done) ||
                !long.TryParse(fields[3], out long total) || done < 0 || total < 0) return;
            DispatcherQueue.TryEnqueue(() => {
                if (!busy || id != operationId) return;
                if (fields[1] == "ImageServices") done = extracted += done;
                ShowProgress(fields[1], done, total);
            });
        };
    }

    async Task Work(Func<Task> action,
        bool preserveNotice = false, [System.Runtime.CompilerServices.CallerMemberName] string operation = "")
    {
        if (busy) return;
        Record($"Starting {operation}");
        operationId++;
        busy = true;
        Platforms.IsEnabled = MacPage.IsHitTestVisible = InstallUpdate.IsEnabled = false;
        Setup.IsHitTestVisible = Modes.IsHitTestVisible = Apps.IsHitTestVisible = Settings.IsEnabled = false;
        if (!preserveNotice) Message("");
        try { await action(); }
        catch (OperationCanceledException) when (download?.IsCancellationRequested == true)
        { Message("下载已暂停。再次点击下载即可继续。"); }
        catch (Exception ex) { Message(ex.Message, InfoBarSeverity.Error); }
        finally
        {
            download?.Dispose();
            download = null;
            Cancel.Visibility = ProgressPanel.Visibility = Visibility.Collapsed;
            elapsedTimer.Stop();
            progressStage = null;
            Setup.IsHitTestVisible = Modes.IsHitTestVisible = Apps.IsHitTestVisible = true;
            Settings.IsEnabled = !booting;
            busy = false;
            Platforms.IsEnabled = profileReady;
            MacPage.IsHitTestVisible = InstallUpdate.IsEnabled = true;
            PromptWhenReady();
        }
    }

    void ShowPage(StackPanel page)
    {
        iosPage = page;
        Record($"Page: {page.Name}");
        Scroller.ChangeView(null, 0, null, true);
        foreach (var panel in new[] { Setup, Modes, Apps })
            panel.Visibility = panel == page ? Visibility.Visible : Visibility.Collapsed;
        Settings.Visibility = page == Setup ? Visibility.Collapsed : Visibility.Visible;
        Back.Visibility = system.Length == 0 || page == Modes ? Visibility.Collapsed : Visibility.Visible;
        Heading.Text = page == Apps ? "应用库" : page == Modes ? "选择启动模式"
            : system.Length == 0 ? "准备 iOS 运行环境" : "系统设置";
        Summary.Text = page == Apps ? "管理已安装的 iOS 应用。"
            : page == Modes ? "启动 iOS 系统，或直接运行单个应用。"
            : "首次使用请先安装固件。已有系统目录可以直接导入。";
        Message("");
    }

    void Ready(object sender, RoutedEventArgs e)
    {
        Root.Loaded -= Ready;
        Record("Launcher started");
        _ = CheckUpdates(false);
        _ = ScanCapabilities();
        DispatcherQueue.TryEnqueue(Microsoft.UI.Dispatching.DispatcherQueuePriority.Low, LoadProfile);
    }

    async void LoadProfile()
    {
        await LoadSettings();
        LoadDeveloperSettings();
        profileReady = Platforms.IsEnabled = true;
        PromptWhenReady();
        if (Environment.GetEnvironmentVariable("WSUAP_UPDATE_FAILED") is string folder)
        {
            Environment.SetEnvironmentVariable("WSUAP_UPDATE_FAILED", null);
            Message(resources.GetString("Rollback") + " " + folder, InfoBarSeverity.Error);
        }
    }

    Task LoadSettings() => Work(async () => {
        var folders = Load();
        if (File.Exists(StorageFile)) storage = File.ReadAllText(StorageFile);
        Target.Text = storage;
        library = folders.Library;
        LibraryPath.Text = library;
        var current = Directory.Exists(Destination) && !File.Exists(Runtime.Settings)
            ? Destination : folders.Sysroot;
        if (string.IsNullOrEmpty(current)) ShowPage(Setup);
        else
        {
            try { await Use(current); }
            catch { ShowPage(Setup); throw; }
        }
    });

    async Task Use(string path)
    {
        ShowProgress("ImageVerify");
        await Check(path);
        var tmp = Path.Combine(State, Path.GetRandomFileName());
        File.WriteAllText(tmp, path);
        File.Move(tmp, Runtime.Settings, true);
        system = path;
        SystemPath.Text = path;
        canBoot = new[] { "StaticTrustCache", "sbin/launchd", "System/Library/xpc/launchd.plist",
            "System/Library/CoreServices/SpringBoard.app/SpringBoard" }.All(p => File.Exists(Path.Combine(system, p)));
        UpdateModeDetails();
        Boot.IsEnabled = canBoot && !booting;
        BootState.Visibility = canBoot ? Visibility.Collapsed : Visibility.Visible;
        BootState.Text = "此目录缺少启动资源。请从系统设置安装完整固件，或使用应用模式。";
        ShowPage(Modes);
    }

    void Configure(object sender, RoutedEventArgs e)
    {
        if (!busy && !booting) ShowPage(Setup);
    }
    void Home(object sender, RoutedEventArgs e)
    {
        if (!busy) ShowPage(Modes);
    }

    async Task<string?> Pick(string extension)
    {
        var picker = new FileOpenPicker();
        picker.FileTypeFilter.Add(extension);
        WinRT.Interop.InitializeWithWindow.Initialize(picker, WinRT.Interop.WindowNative.GetWindowHandle(this));
        return (await picker.PickSingleFileAsync())?.Path;
    }

    async Task<string?> Folder()
    {
        var picker = new FolderPicker();
        picker.FileTypeFilter.Add("*");
        WinRT.Interop.InitializeWithWindow.Initialize(picker, WinRT.Interop.WindowNative.GetWindowHandle(this));
        return (await picker.PickSingleFolderAsync())?.Path;
    }

    async void PickStorage(object sender, RoutedEventArgs e) => await Work(ChangeStorage);

    async Task ChangeStorage()
    {
        if (await Folder() is not string folder) return;
        var selected = Path.Combine(folder, "WSUAP");
        Directory.CreateDirectory(selected);
        File.WriteAllText(StorageFile, selected);
        storage = selected;
        Target.Text = storage;
    }

    async void PickSystem(object sender, RoutedEventArgs e) => await Work(async () => {
        if (await Folder() is string path) await Use(path);
    });

    void SelectImage(string path)
    {
        ImagePath.Text = image = path;
        ImageState.Text = "已选择固件";
        Fetch.ClearValue(FrameworkElement.StyleProperty);
        Install.IsEnabled = true;
    }

    async void PickImage(object sender, RoutedEventArgs e) => await Work(async () => {
        if (await Pick(".ipsw") is string path) SelectImage(path);
    });

    void StopDownload(object sender, RoutedEventArgs e) => download?.Cancel();

    async void Download(object sender, RoutedEventArgs e) => await Work(async () => {
        download = new();
        Cancel.Visibility = Visibility.Visible;
        ShowProgress("Connecting");
        int id = operationId;
        var report = new Progress<(bool Checking, long Bytes, long Total)>(value => {
            if (busy && id == operationId)
                ShowProgress(value.Checking ? "ImageHash" : "ImageDownload", value.Bytes, value.Total);
        });
        SelectImage(await Firmware.Download(storage, report, download.Token));
        Message("校验通过，可以开始安装。", InfoBarSeverity.Success);
    });

    async void InstallImage(object sender, RoutedEventArgs e) => await Work(async () => {
        var target = Destination;
        if (Directory.Exists(target))
        {
            target += "-" + Guid.NewGuid().ToString("N")[..8];
            if (!await Confirm("另行安装", $"保留原有系统并安装到 {target}？", "安装")) return;
        }
        ShowProgress("ImageCheck");
        await Shell("launcher/install.ps1", ["-Ipsw", image, "-Destination", target], InstallProgress());
        await Use(target);
        Message("系统已验证，请选择启动模式。", InfoBarSeverity.Success);
    });

    DeveloperSettings developer = new();
    static string DeveloperFile => Path.Combine(State, "developer.json");

    void ShowDeveloperStatus()
    {
        var effective = developer.Enabled ? developer : new DeveloperSettings();
        BootSummary.Text = resources.GetString("Profile_" + effective.ServiceProfile);
        BootDetails.Text = developer.Enabled
            ? string.Format(resources.GetString("BootSummaryFormat"), resources.GetString("Output_" + effective.Output),
                resources.GetString("Dev_" + effective.GpuMode), effective.ProcessLimit)
            : resources.GetString("BootDefaultHint");
        DeveloperNetwork.Text = string.Format(resources.GetString("DevAccess"),
            resources.GetString("Dev_" + developer.SystemNetwork), resources.GetString("Dev_" + developer.AppNetwork));
        DeveloperBadge.Visibility = developer.Enabled && Platforms.SelectedItem != MacTab ? Visibility.Visible : Visibility.Collapsed;
        CompatibilityClock.Visibility = developer.Enabled ? Visibility.Collapsed : Visibility.Visible;
    }

    void LoadDeveloperSettings()
    {
        if (!Path.IsPathFullyQualified(State)) return;
        try { developer = DeveloperSettings.Load(DeveloperFile); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or JsonException or InvalidDataException)
        {
            developer = new();
            Message(resources.GetString("DevLoadError"), InfoBarSeverity.Warning);
        }
        ShowDeveloperStatus();
    }

    async void EditDeveloperSettings(object sender, RoutedEventArgs e) => await Work(async () => {
        var dialog = new DeveloperDialog(developer) { XamlRoot = Root.XamlRoot };
        if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
        if (!Path.IsPathFullyQualified(State)) throw new IOException(resources.GetString("DevLoadError"));
        Directory.CreateDirectory(State);
        dialog.Settings.Save(DeveloperFile);
        developer = dialog.Settings;
        ShowDeveloperStatus();
        Message(resources.GetString(developer.Enabled ? "DevSaved" : "DevOff"), InfoBarSeverity.Success);
    }, preserveNotice: true);

    async void StartSystem(object sender, RoutedEventArgs e)
    {
        if (booting || busy) return;
        Record($"Starting system: {developer.EffectiveProfile}");
        booting = true;
        Boot.IsEnabled = CompatibilityClock.IsEnabled = Settings.IsEnabled = false;
        Boot.Content = "系统运行中";
        try
        {
            var key = System.Security.Cryptography.SHA256.HashData(
                System.Text.Encoding.UTF8.GetBytes(Path.GetFullPath(system).ToUpperInvariant()));
            var volume = Path.Combine(State, "SystemData", Convert.ToHexString(key)[..16]);
            var plan = developer.SystemPlan(system, volume, CompatibilityClock.IsChecked == true);
            int capture = Array.FindIndex(plan.Arguments, arg => arg is "--frame" or "--boot-touch-test");
            if (capture >= 0) Directory.CreateDirectory(Path.GetDirectoryName(volume)!);
            await Shell("wsapple.ps1", plan.Arguments, plan: plan);
            Message(capture < 0 ? resources.GetString("BootEnded") :
                string.Format(resources.GetString("BootCapture"), plan.Arguments[capture + 1]));
        }
        catch (Exception ex) { Message(ex.Message, InfoBarSeverity.Error); }
        finally { booting = false; Boot.IsEnabled = CompatibilityClock.IsEnabled = true; Settings.IsEnabled = !busy; Boot.Content = "启动系统"; }
    }

    async Task<bool> Confirm(string title, string content, string action) =>
        await new ContentDialog { XamlRoot = Root.XamlRoot, Title = title, Content = content,
            PrimaryButtonText = action, CloseButtonText = "取消", DefaultButton = ContentDialogButton.Close }
            .ShowAsync() == ContentDialogResult.Primary;

    async void OpenApps(object sender, RoutedEventArgs e) => await Work(Refresh);

    void Filter(object sender, TextChangedEventArgs e) => ApplyFilter();

    void ApplyFilter()
    {
        if (Rows is null) return;
        var query = Search.Text.Trim();
        foreach (Border row in Rows.Children)
            row.Visibility = ((string)row.Tag).Contains(query, StringComparison.OrdinalIgnoreCase)
                ? Visibility.Visible : Visibility.Collapsed;
        Empty.Text = Rows.Children.Count == 0 ? "还没有应用。选择可信的 IPA 开始安装。" : "没有匹配的应用。";
        Empty.Visibility = Rows.Children.Any(row => row.Visibility == Visibility.Visible)
            ? Visibility.Collapsed : Visibility.Visible;
    }

    static async Task<FrameworkElement> Icon(Entry app)
    {
        if (app.Icon is null) return new FontIcon { Glyph = "\uECAA", Width = 48 };
        using var stream = new MemoryStream(Convert.FromBase64String(app.Icon)).AsRandomAccessStream();
        var bitmap = new BitmapImage { DecodePixelWidth = 96 };
        await bitmap.SetSourceAsync(stream);
        return new Border { Width = 48, Height = 48, CornerRadius = new CornerRadius(10),
            Child = new Image { Source = bitmap } };
    }

    async Task Refresh()
    {
        ShowPage(Apps);
        ShowProgress("LibraryRead");
        var json = await Ipa(library, ["list", "--locale", "zh-CN"]);
        var catalog = JsonSerializer.Deserialize<Catalog>(json, JsonSerializerOptions.Web)!;
        Rows.Children.Clear();
        foreach (var app in catalog.Apps)
        {
            var title = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            title.Children.Add(new TextBlock { Text = app.Name, FontSize = 17, TextTrimming = TextTrimming.CharacterEllipsis });
            title.Children.Add(new TextBlock { Text = $"{(app.Version.Length > 0 ? app.Version : app.Build)}  {app.Identifier}", Opacity = .7,
                TextWrapping = TextWrapping.Wrap });
            var run = new Button { Content = "启动", Style = (Style)Application.Current.Resources["AccentButtonStyle"] };
            run.Click += async (_, _) => {
                if (busy) return;
                activeApps++;
                run.IsEnabled = false;
                try
                {
                    var plan = developer.AppPlan(system, app.Identifier);
                    var session = Ipa(library, plan.Arguments, plan: plan);
                    await Task.WhenAny(session, Task.Delay(1500));
                    run.IsEnabled = true;
                    await session;
                }
                catch (Exception ex) { Message(ex.Message, InfoBarSeverity.Error); }
                finally { activeApps--; run.IsEnabled = true; }
            };
            var remove = new Button { Content = "卸载" };
            remove.Click += async (_, _) => await Work(async () => {
                if (!await Confirm("卸载 " + app.Name, app.Identifier + "\n安装目录和数据将归档到应用库。", "卸载")) return;
                ShowProgress("Archiving");
                var archive = await Ipa(library, ["uninstall", "--", app.Identifier]);
                await Refresh();
                Message("已归档到 " + JsonSerializer.Deserialize<string>(archive), InfoBarSeverity.Success);
            });
            var row = new Grid { ColumnSpacing = 10 };
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            Grid.SetColumn(title, 1);
            Grid.SetColumn(run, 2);
            Grid.SetColumn(remove, 3);
            row.Children.Add(await Icon(app));
            row.Children.Add(title);
            row.Children.Add(run);
            row.Children.Add(remove);
            Rows.Children.Add(new Border { Style = (Style)Application.Current.Resources["Card"], Child = row,
                Tag = app.Name + " " + app.Identifier });
            ShowProgress("LibraryIcons", Rows.Children.Count, catalog.Apps.Length);
        }
        ApplyFilter();
        if (catalog.Issues.Length > 0) Message(string.Join("\n", catalog.Issues), InfoBarSeverity.Warning);
    }

    async void AddApp(object sender, RoutedEventArgs e) => await Work(async () => {
        if (await Pick(".ipa") is not string file) return;
        ShowProgress("IpaCheck");
        var id = await Ipa(library, ["install", "--new-only", file], true, InstallProgress());
        if (id.Length > 0)
        {
            elapsedTimer.Stop();
            if (!await Confirm("更新已安装的应用", id + "\n使用所选 IPA 更新并保留数据？", "更新")) return;
            ShowProgress("IpaCheck");
            await Ipa(library, ["install", "--expected-id=" + id, file], status: InstallProgress());
        }
        Search.Text = "";
        await Refresh();
        if (!Notice.IsOpen) Message(resources.GetString("IpaInstalled"), InfoBarSeverity.Success);
    });
}
