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

    public MainWindow()
    {
        InitializeComponent();
        InitializeLogos();
        SystemBackdrop = new Microsoft.UI.Xaml.Media.MicaBackdrop();
        AppWindow.Closing += (_, e) => {
            if (!busy) return;
            e.Cancel = true;
            Message("请等待当前操作完成，下载可以暂停。");
        };
    }

    void ToggleLogos(object sender, RoutedEventArgs e) =>
        LogoChoices.Visibility = LogoChoices.Visibility == Visibility.Visible
            ? Visibility.Collapsed : Visibility.Visible;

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
            var uri = new Uri(Path.Combine(Runtime.Root, "docs", "images", id + ".png"));
            var bitmap = new BitmapImage { DecodePixelWidth = 256, UriSource = uri };
            void ApplyLogo()
            {
                Brand.Source = bitmap;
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
                    LogoChoices.Visibility = Visibility.Collapsed;
                }
                catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
                { Message("无法保存 Logo 选择：" + ex.Message, InfoBarSeverity.Error); }
            };
            LogoChoices.Children.Add(button);
        }
    }

    void Message(string text, InfoBarSeverity severity = InfoBarSeverity.Informational)
    {
        Notice.Message = text;
        Notice.Severity = severity;
        Notice.IsOpen = text.Length > 0;
    }

    async Task Work(Func<Task> action)
    {
        if (busy) return;
        busy = true;
        Setup.IsHitTestVisible = Modes.IsHitTestVisible = Apps.IsHitTestVisible = Settings.IsEnabled = false;
        Progress.Visibility = Visibility.Visible;
        Progress.IsIndeterminate = true;
        Message("");
        try { await action(); }
        catch (OperationCanceledException) when (download?.IsCancellationRequested == true)
        { Message("下载已暂停。再次点击下载即可继续。"); }
        catch (Exception ex) { Message(ex.Message, InfoBarSeverity.Error); }
        finally
        {
            download?.Dispose();
            download = null;
            Cancel.Visibility = Progress.Visibility = Visibility.Collapsed;
            Setup.IsHitTestVisible = Modes.IsHitTestVisible = Apps.IsHitTestVisible = true;
            Settings.IsEnabled = !booting;
            busy = false;
        }
    }

    void ShowPage(StackPanel page)
    {
        Scroller.ChangeView(null, 0, null, true);
        foreach (var panel in new[] { Setup, Modes, Apps })
            panel.Visibility = panel == page ? Visibility.Visible : Visibility.Collapsed;
        Settings.Visibility = page == Setup ? Visibility.Collapsed : Visibility.Visible;
        Back.Visibility = system.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
        Message("");
    }

    async void Ready(object sender, RoutedEventArgs e) => await Work(async () => {
        var folders = Load();
        if (File.Exists(StorageFile)) storage = File.ReadAllText(StorageFile);
        Target.Text = "下载和安装位置  " + storage;
        library = folders.Library;
        LibraryPath.Text = library;
        ShowPage(Setup);
        if (Directory.Exists(Destination) && !File.Exists(Runtime.Settings)) await Use(Destination);
        else if (!string.IsNullOrEmpty(folders.Sysroot)) await Use(folders.Sysroot);
    });

    async Task Use(string path)
    {
        await Check(path);
        var tmp = Path.Combine(State, Path.GetRandomFileName());
        File.WriteAllText(tmp, path);
        File.Move(tmp, Runtime.Settings, true);
        system = path;
        SystemPath.Text = path;
        bool canBoot = new[] { "StaticTrustCache", "sbin/launchd", "System/Library/xpc/launchd.plist",
            "System/Library/CoreServices/SpringBoard.app/SpringBoard" }.All(p => File.Exists(Path.Combine(system, p)));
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

    async void PickStorage(object sender, RoutedEventArgs e) => await Work(async () => {
        if (await Folder() is not string folder) return;
        var selected = Path.Combine(folder, "WSUAP");
        Directory.CreateDirectory(selected);
        File.WriteAllText(StorageFile, selected);
        storage = selected;
        Target.Text = "下载和安装位置  " + storage;
    });

    async void PickSystem(object sender, RoutedEventArgs e) => await Work(async () => {
        if (await Folder() is string path) await Use(path);
    });

    void SelectImage(string path)
    {
        ImagePath.Text = image = path;
        Install.IsEnabled = true;
    }

    async void PickImage(object sender, RoutedEventArgs e) => await Work(async () => {
        if (await Pick(".ipsw") is string path) SelectImage(path);
    });

    void StopDownload(object sender, RoutedEventArgs e) => download?.Cancel();

    async void Download(object sender, RoutedEventArgs e) => await Work(async () => {
        download = new();
        Cancel.Visibility = Visibility.Visible;
        Progress.IsIndeterminate = false;
        Progress.Value = 0;
        Message("正在连接 Apple CDN…");
        var report = new Progress<double>(percent => {
            Progress.Value = percent;
            Message(percent == 100 ? "正在校验 SHA-256…" : $"已下载 {percent:F1}%");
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
        Message("正在准备安装…");
        int batches = 0;
        await Shell("launcher/install.ps1", ["-Ipsw", image, "-Destination", target],
            line => DispatcherQueue.TryEnqueue(() => Message(line.Contains(": extracted ")
                ? $"正在补充系统服务和设备资源，已完成 {++batches} 批文件…" : line)));
        await Use(target);
        Message("系统已验证，请选择启动模式。", InfoBarSeverity.Success);
    });

    async void StartSystem(object sender, RoutedEventArgs e)
    {
        if (booting || busy) return;
        booting = true;
        Boot.IsEnabled = Settings.IsEnabled = false;
        Boot.Content = "系统运行中";
        try
        {
            var key = System.Security.Cryptography.SHA256.HashData(
                System.Text.Encoding.UTF8.GetBytes(Path.GetFullPath(system).ToUpperInvariant()));
            await Shell("wsapple.ps1", ["ios", "--boot", "--sysroot", system, "--system-data",
                Path.Combine(State, "SystemData", Convert.ToHexString(key)[..16]), "--boot-process-limit", "192", "--window",
                "--network", "off", "--boot-clock-divisor", "6", "--display", "390x844@3"]);
            Message("系统会话已结束。");
        }
        catch (Exception ex) { Message(ex.Message, InfoBarSeverity.Error); }
        finally { booting = false; Boot.IsEnabled = true; Settings.IsEnabled = !busy; Boot.Content = "启动系统"; }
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
                run.IsEnabled = false;
                try
                {
                    var session = Ipa(library, ["run", "--window", "--reuse-window", "--auto-uikit",
                        "--sysroot", system, "--display", "390x844", "--", app.Identifier]);
                    await Task.WhenAny(session, Task.Delay(1500));
                    run.IsEnabled = true;
                    await session;
                }
                catch (Exception ex) { Message(ex.Message, InfoBarSeverity.Error); }
                finally { run.IsEnabled = true; }
            };
            var remove = new Button { Content = "卸载" };
            remove.Click += async (_, _) => await Work(async () => {
                if (!await Confirm("卸载 " + app.Name, app.Identifier + "\n安装目录和数据将归档到应用库。", "卸载")) return;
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
        }
        ApplyFilter();
        if (catalog.Issues.Length > 0) Message(string.Join("\n", catalog.Issues), InfoBarSeverity.Warning);
    }

    async void AddApp(object sender, RoutedEventArgs e) => await Work(async () => {
        if (await Pick(".ipa") is not string file) return;
        var id = await Ipa(library, ["install", "--new-only", file], true);
        if (id.Length > 0)
        {
            if (!await Confirm("更新已安装的应用", id + "\n使用所选 IPA 更新并保留数据？", "更新")) return;
            await Ipa(library, ["install", "--expected-id=" + id, file]);
        }
        Search.Text = "";
        await Refresh();
    });
}
