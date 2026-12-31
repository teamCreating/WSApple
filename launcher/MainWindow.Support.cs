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

    async void CheckNow(object sender, RoutedEventArgs e) => await CheckUpdates(true);

    async Task CheckUpdates(bool manual)
    {
        if (!CheckItem.IsEnabled) return;
        CheckItem.IsEnabled = false;
        try
        {
            var latest = await Support.Latest(lifetime.Token);
            if (lifetime.IsCancellationRequested) return;
            Record($"Latest stable release: {latest}");
            var current = Support.Local.ToString(3);
            bool unknown = current == "0.0.0";
            bool newer = !unknown && latest > Support.Local;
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
                UpdateNotice.Message = resources.GetString("Failed");
                UpdateNotice.Severity = InfoBarSeverity.Warning;
                UpdateNotice.IsOpen = true;
                Scroller.ChangeView(null, 0, null);
            }
        }
        finally { if (!lifetime.IsCancellationRequested) CheckItem.IsEnabled = true; }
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
        WinRT.Interop.InitializeWithWindow.Initialize(picker, WinRT.Interop.WindowNative.GetWindowHandle(this));
        var file = await picker.PickSaveFileAsync();
        if (file == null) return;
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
