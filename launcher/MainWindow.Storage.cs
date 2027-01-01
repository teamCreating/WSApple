using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Automation;
using Microsoft.UI.Xaml.Controls;
using static Launcher.StorageInventory;

namespace Launcher;

public sealed partial class MainWindow
{
    static string SpaceSize(long bytes)
    {
        string[] units = ["B", "KiB", "MiB", "GiB", "TiB", "PiB"];
        double size = bytes;
        int index = 0;
        while (size >= 1024 && index < units.Length - 1) { size /= 1024; index++; }
        return $"{size:0.##} {units[index]}";
    }

    string SpaceText(string key, params object[] args) => string.Format(resources.GetString(key), args);

    static TextBlock SpaceLine(string text, bool strong = false) => new() {
        Text = text, TextWrapping = TextWrapping.Wrap, IsTextSelectionEnabled = true,
        Style = (Style)Application.Current.Resources[strong ? "BodyStrongTextBlockStyle" : "Detail"]
    };

    HyperlinkButton FolderLink(string path)
    {
        var link = new HyperlinkButton {
            Content = new TextBlock { Text = path, TextWrapping = TextWrapping.Wrap },
            HorizontalContentAlignment = HorizontalAlignment.Left, Padding = new Thickness(0)
        };
        link.Click += async (_, _) => {
            try
            {
                if (await Windows.System.Launcher.LaunchFolderPathAsync(path)) return;
            }
            catch (Exception ex) { Record(ex.Message); }
            link.Content = SpaceLine(SpaceText("SpaceOpenFailed", path));
        };
        return link;
    }

    async void ManageStorage(object sender, RoutedEventArgs e) => await Work(async () => {
        string? result = null;
        while (true)
        {
            var inventory = new StorageInventory(storage, Runtime.State, system, library, Destination);
            var panel = new StackPanel { Spacing = 12 };
            var dialog = new ContentDialog {
                XamlRoot = Root.XamlRoot, Title = SpaceText("SpaceTitle"), Content = panel,
                CloseButtonText = SpaceText("SpaceClose"), DefaultButton = ContentDialogButton.Close,
                PrimaryButtonText = SpaceText("SpaceClean"), IsPrimaryButtonEnabled = false,
                SecondaryButtonText = SpaceText("SpaceRefresh"), IsSecondaryButtonEnabled = false
            };
            bool changeLocation = false;
            var choices = new List<(CheckBox Box, Item Item)>();
            using var cancel = new CancellationTokenSource();
            panel.Children.Add(SpaceLine(SpaceText("SpaceScanning")));
            panel.Children.Add(new ProgressBar { IsIndeterminate = true });
            var showing = dialog.ShowAsync();
            dialog.Closing += (_, _) => cancel.Cancel();
            try
            {
                await Task.Run(() => inventory.Scan(cancel.Token));
                if (!cancel.IsCancellationRequested)
                    PopulateStorage(inventory, dialog, panel, choices, result, () => {
                        changeLocation = true;
                        dialog.Hide();
                    });
            }
            catch (OperationCanceledException) when (cancel.IsCancellationRequested) { }
            catch { dialog.Hide(); await showing; throw; }

            var action = await showing;
            if (changeLocation)
            {
                await ChangeStorage();
                result = null;
                continue;
            }
            if (action == ContentDialogResult.None) return;
            result = null;
            if (action == ContentDialogResult.Secondary) continue;
            var selected = choices.Where(x => x.Box.IsChecked == true).Select(x => x.Item).ToList();
            var files = selected.SelectMany(x => x.Files).ToList();
            if (files.Count == 0 || activeApps > 0 || booting) continue;
            var review = new StackPanel { Spacing = 8 };
            review.Children.Add(SpaceLine(SpaceText("SpaceWarning", files.Count, SpaceSize(files.Sum(x => x.Bytes))), true));
            foreach (var item in selected)
            {
                review.Children.Add(SpaceLine(SpaceText(item.Label) + " · " + SpaceSize(item.Bytes), true));
                review.Children.Add(SpaceLine(item.Folder));
                review.Children.Add(SpaceLine(string.Join("\n", item.Files.Select(f => Path.GetFileName(f.Path)))));
            }
            var confirm = new ContentDialog {
                XamlRoot = Root.XamlRoot, Title = SpaceText("SpaceConfirm"), Content = review,
                PrimaryButtonText = SpaceText("SpaceDelete"), CloseButtonText = SpaceText("CancelExport"),
                DefaultButton = ContentDialogButton.Close
            };
            if (await confirm.ShowAsync() != ContentDialogResult.Primary) continue;
            ShowProgress("SpaceCleaning");
            var removed = await Task.Run(() => inventory.Clean(files));
            ProgressPanel.Visibility = Visibility.Collapsed;
            elapsedTimer.Stop();
            if (removed.Any(f => string.Equals(f.Path, image, StringComparison.OrdinalIgnoreCase)))
            {
                image = "";
                Install.IsEnabled = false;
                ImageState.Text = SpaceText("SpaceNoImage");
                ImagePath.Text = SpaceText("SpaceSelectImage");
                Fetch.Style = (Style)Application.Current.Resources["AccentButtonStyle"];
            }
            result = SpaceText("SpaceResult", removed.Count, SpaceSize(removed.Sum(f => f.Bytes)), files.Count - removed.Count);
            Record(result);
        }
    });

    void PopulateStorage(StorageInventory inventory, ContentDialog dialog, StackPanel panel,
        List<(CheckBox Box, Item Item)> choices, string? result, Action changeLocation)
    {
        panel.Children.Clear();
        dialog.IsSecondaryButtonEnabled = true;
        if (result != null) panel.Children.Add(SpaceLine(result, true));
        panel.Children.Add(SpaceLine(SpaceText("SpaceLocation"), true));
        var others = new StackPanel { Spacing = 8 };
        foreach (var disk in inventory.Disks)
        {
            var target = string.Equals(disk.Folder, Path.GetFullPath(storage), StringComparison.OrdinalIgnoreCase)
                ? panel : others;
            target.Children.Add(SpaceLine(SpaceText("SpaceCapacity", SpaceSize(disk.Free), SpaceSize(disk.Total))));
            target.Children.Add(new ProgressBar { Value = 100 * (1 - (double)disk.Free / disk.Total) });
            target.Children.Add(FolderLink(disk.Folder));
        }
        var change = new Button { Content = SpaceText("SpaceChange") };
        change.Click += (_, _) => changeLocation();
        panel.Children.Add(change);
        panel.Children.Add(SpaceLine(SpaceText("SpaceFuture")));
        if (others.Children.Count > 0)
            panel.Children.Add(new Expander { Header = SpaceText("SpaceOther"), Content = others,
                HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Stretch });
        if (inventory.Skipped > 0) panel.Children.Add(SpaceLine(SpaceText("SpaceSkipped", inventory.Skipped)));
        var cleanable = inventory.Items.Where(x => x.Files.Count > 0).ToList();
        var summary = SpaceLine("", true);
        panel.Children.Add(summary);
        bool locked = activeApps > 0 || booting;
        panel.Children.Add(SpaceLine(SpaceText(locked ? "SpaceBusy" : "SpaceHint")));
        void UpdateSelection()
        {
            var selected = choices.Where(x => x.Box.IsChecked == true).ToList();
            dialog.IsPrimaryButtonEnabled = !locked && selected.Count > 0;
            summary.Text = SpaceText("SpaceSelection", SpaceSize(selected.Sum(x => x.Item.Bytes)),
                SpaceSize(cleanable.Sum(x => x.Bytes)));
        }
        foreach (var item in cleanable.OrderByDescending(x => x.Bytes))
        {
            var box = new CheckBox { IsEnabled = !locked,
                Content = new TextBlock { TextWrapping = TextWrapping.Wrap,
                    Text = SpaceText("SpaceChoice", SpaceText(item.Label), item.Files.Count, SpaceSize(item.Bytes)) } };
            AutomationProperties.SetAutomationId(box, item.Label);
            choices.Add((box, item));
            box.Checked += (_, _) => UpdateSelection();
            box.Unchecked += (_, _) => UpdateSelection();
            panel.Children.Add(box);
            if (item.Name != null) panel.Children.Add(SpaceLine(item.Name));
        }
        UpdateSelection();
        panel.Children.Add(SpaceLine(SpaceText("SpaceProtected"), true));
        panel.Children.Add(SpaceLine(SpaceText("SpaceLogical")));
        foreach (var group in inventory.Items.Where(x => x.Files.Count == 0).GroupBy(x => x.Label))
        {
            var rows = new StackPanel { Spacing = 6 };
            foreach (var item in group.OrderByDescending(x => x.Bytes))
            {
                rows.Children.Add(SpaceLine((item.Name == null ? "" : item.Name + " · ") + SpaceSize(item.Bytes), true));
                rows.Children.Add(FolderLink(item.Folder));
            }
            panel.Children.Add(new Expander {
                Header = SpaceText("SpaceChoice", SpaceText(group.Key), group.Count(), SpaceSize(group.Sum(x => x.Bytes))),
                Content = rows, HorizontalAlignment = HorizontalAlignment.Stretch,
                HorizontalContentAlignment = HorizontalAlignment.Stretch
            });
        }
    }
}
