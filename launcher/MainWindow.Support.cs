using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;
using Microsoft.Windows.ApplicationModel.Resources;
using Windows.Storage.Pickers;

namespace Launcher;

public sealed partial class MainWindow
{
    readonly CancellationTokenSource lifetime = new();
    readonly ResourceLoader resources = new();
    readonly Queue<string> events = new();

    void Record(string line)
    {
        if (events.Count >= 1000) events.Dequeue();
        events.Enqueue($"{DateTimeOffset.Now:O} {line}");
    }

    Support.Release? pending;
    bool profileReady, promptPending;

    void PromptWhenReady()
    {
        if (!promptPending || !profileReady || busy || lifetime.IsCancellationRequested) return;
        promptPending = false;
        if (pending != null) OfferUpdate(true);
    }

    async void CheckNow(object sender, RoutedEventArgs e) => await CheckUpdates(true);

    async Task CheckUpdates(bool manual)
    {
        if (!CheckItem.IsEnabled) return;
        CheckItem.IsEnabled = false;
        try
        {
            var release = await Support.Latest(lifetime.Token);
            // Windows owns the MSIX installation. Never apply a portable ZIP to it.
            if (Runtime.Packaged) release = release with { Asset = null };
            var latest = release.Version;
            if (lifetime.IsCancellationRequested) return;
            Record($"Latest release: {latest}");
            var current = Support.Local.ToString(Support.Local.Revision > 0 ? 4 : 3);
            bool unknown = current == "0.0.0";
            bool newer = !unknown && latest > Support.Local;
            pending = newer ? release : null;
            if (!manual) promptPending = newer;
            InstallUpdate.Visibility = pending?.Asset != null ? Visibility.Visible : Visibility.Collapsed;
            if (manual || newer)
            {
                UpdateNotice.Message = newer ? string.Format(resources.GetString("Available"), latest, current)
                    : unknown ? string.Format(resources.GetString("Unknown"), latest)
                    : string.Format(resources.GetString("Current"), current);
                UpdateNotice.Severity = InfoBarSeverity.Informational;
                UpdateNotice.IsOpen = true;
                if (manual) Scroller.ChangeView(null, 0, null);
            }
        }
        catch (Exception ex)
        {
            Record($"Update check failed: {ex.Message}");
            if (manual && !lifetime.IsCancellationRequested)
            {
                InstallUpdate.Visibility = Visibility.Collapsed;
                UpdateNotice.Message = resources.GetString("Failed");
                UpdateNotice.Severity = InfoBarSeverity.Warning;
                UpdateNotice.IsOpen = true;
                Scroller.ChangeView(null, 0, null);
            }
        }
        finally
        {
            if (!lifetime.IsCancellationRequested) CheckItem.IsEnabled = true;
            PromptWhenReady();
        }
    }

    void UpdateNow(object sender, RoutedEventArgs e) => OfferUpdate(false);

    async void OfferUpdate(bool automatic)
    {
        if (busy || pending is not { } release) return;
        if (release.Asset is not { } asset || (automatic && (booting || activeApps > 0)))
        {
            await Work(async () => {
                var prompt = new ContentDialog {
                    XamlRoot = Root.XamlRoot, Title = resources.GetString("NewVersion"), Content = UpdateNotice.Message,
                    PrimaryButtonText = resources.GetString("ReleaseLink/Content"), CloseButtonText = resources.GetString("Later")
                };
                if (await prompt.ShowAsync() == ContentDialogResult.Primary) Browse(Support.Releases);
            }, preserveNotice: automatic);
            return;
        }
        if (booting || activeApps > 0)
        {
            Message(resources.GetString("EndSessions"), InfoBarSeverity.Warning);
            return;
        }

        bool restart = false;
        await Work(async () => {
            bool full = !asset.LauncherOnly && Updater.IsDistribution(Runtime.Root);
            var prompt = string.Format(resources.GetString(full ? "FullUpdate" : "LauncherUpdate"),
                release.Version, asset.Size / 1048576.0);
            var dialog = new ContentDialog {
                XamlRoot = Root.XamlRoot, Title = resources.GetString("NewVersion"),
                Content = UpdateNotice.Message + "\n\n" + prompt,
                PrimaryButtonText = resources.GetString("Update/Content"), CloseButtonText = resources.GetString("Later")
            };
            if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
            download = new();
            var original = Cancel.Content;
            Cancel.Content = resources.GetString("CancelExport");
            Cancel.Visibility = Visibility.Visible;
            ShowProgress("UpdateDownload", 0, 100);
            int id = operationId;
            var progress = new Progress<int>(percent => {
                if (download == null || id != operationId) return;
                if (percent == 100) ShowProgress("Verifying");
                else ShowProgress("UpdateDownload", percent, 100);
            });
            try
            {
                await Updater.Prepare(Runtime.Root, full, release.Version, asset, progress, download.Token);
                restart = true;
            }
            catch (OperationCanceledException) when (download.IsCancellationRequested)
            { Message(resources.GetString("Cancelled")); }
            catch (Exception ex)
            { Message(resources.GetString("UpdateError") + " " + ex.Message, InfoBarSeverity.Error); }
            finally { Cancel.Content = original; }
        }, preserveNotice: automatic);
        if (restart) window.Close();
    }

    void OpenReleases(object sender, RoutedEventArgs e) => Browse(Support.Releases);
    void OpenIssue(object sender, RoutedEventArgs e) => Browse(Support.Issue());

    void Browse(Uri uri)
    {
        try { System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(uri.AbsoluteUri) { UseShellExecute = true }); }
        catch (Exception ex) { Message(ex.Message, InfoBarSeverity.Error); }
    }

    async void ExportLogs(object sender, RoutedEventArgs e) => await Work(async () => {
        var dialog = new ContentDialog {
            XamlRoot = Root.XamlRoot, Title = resources.GetString("Export/Text"),
            Content = resources.GetString("Privacy"), PrimaryButtonText = resources.GetString("Save"),
            CloseButtonText = resources.GetString("CancelExport")
        };
        if (await dialog.ShowAsync() != ContentDialogResult.Primary) return;
        var picker = new FileSavePicker { SuggestedFileName = $"WSUAP-{DateTime.Now:yyyyMMdd-HHmmss}" };
        picker.FileTypeChoices.Add("ZIP", new[] { ".zip" });
        WinRT.Interop.InitializeWithWindow.Initialize(picker, WinRT.Interop.WindowNative.GetWindowHandle(window));
        var file = await picker.PickSaveFileAsync();
        if (file == null) return;
        ShowProgress("Exporting");
        var snapshot = events.ToArray();
        await Task.Run(() => {
            var temp = Path.Combine(Path.GetDirectoryName(file.Path)!, Path.GetRandomFileName());
            var stream = new FileStream(temp, FileMode.CreateNew, FileAccess.Write);
            try
            {
                using (stream) Support.Export(stream, Runtime.State, snapshot);
                File.Move(temp, file.Path, overwrite: true);
            }
            catch
            {
                File.Delete(temp);
                throw;
            }
        });
        Message(string.Format(resources.GetString("Saved"), file.Path), InfoBarSeverity.Success);
    });
}
