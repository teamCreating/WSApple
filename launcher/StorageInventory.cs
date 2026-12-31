using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace Launcher;

internal sealed class StorageInventory(string storage, string state, string system, string library, string destination)
{
    internal record Candidate(string Path, long Bytes, DateTime Created, DateTime Written);
    internal record Item(string Label, string Folder, long Bytes, List<Candidate> Files, string? Name = null);
    internal record Disk(string Folder, long Free, long Total);
    internal List<Item> Items { get; } = [];
    internal List<Disk> Disks { get; } = [];
    internal int Skipped { get; private set; }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern bool GetDiskFreeSpaceEx(string path, out long available, out long total, out long free);

    static bool Unavailable(Exception ex) => ex is IOException or UnauthorizedAccessException;
    static bool Plain(DirectoryInfo? directory)
    {
        for (; directory != null; directory = directory.Parent)
            if (!directory.Exists || directory.Attributes.HasFlag(FileAttributes.ReparsePoint)) return false;
        return true;
    }

    // Never walk mount points, junctions or guest-created links.
    void Visit(string root, Action<FileSystemInfo> visit)
    {
        try
        {
            foreach (var entry in new DirectoryInfo(root).EnumerateFileSystemInfos())
            {
                if (entry.Attributes.HasFlag(FileAttributes.ReparsePoint)) { Skipped++; continue; }
                try { visit(entry); }
                catch (Exception ex) when (Unavailable(ex)) { Skipped++; }
            }
        }
        catch (Exception ex) when (Unavailable(ex)) { Skipped++; }
    }

    long Measure(string root, CancellationToken token)
    {
        long bytes = 0;
        Stack<string> pending = new();
        pending.Push(root);
        while (pending.TryPop(out var path))
        {
            token.ThrowIfCancellationRequested();
            Visit(path, entry => {
                token.ThrowIfCancellationRequested();
                if (entry is FileInfo file) bytes += file.Length;
                else pending.Push(entry.FullName);
            });
        }
        return bytes;
    }

    static string AppName(DirectoryInfo home)
    {
        var file = new FileInfo(Path.Combine(home.FullName, "current.json"));
        if (file.Exists && !file.Attributes.HasFlag(FileAttributes.ReparsePoint) && file.Length <= 1024 * 1024)
        {
            try
            {
                using var doc = JsonDocument.Parse(File.ReadAllText(file.FullName));
                if (doc.RootElement.ValueKind == JsonValueKind.Object &&
                    doc.RootElement.TryGetProperty("identifier", out var id) && id.ValueKind == JsonValueKind.String)
                    return id.GetString() ?? home.Name;
            }
            catch (Exception ex) when (Unavailable(ex) || ex is JsonException) { }
        }
        return home.Name;
    }

    static Candidate Snapshot(FileInfo file) => new(file.FullName, file.Length, file.CreationTimeUtc, file.LastWriteTimeUtc);

    internal void Scan(CancellationToken token)
    {
        token.ThrowIfCancellationRequested();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (string path in new[] { storage, state, library, system })
        {
            if (!Path.IsPathFullyQualified(path)) continue;
            var folder = new DirectoryInfo(path);
            if (!folder.Exists || !seen.Add(folder.FullName)) continue;
            if (GetDiskFreeSpaceEx(folder.FullName, out var free, out var total, out _) && total > 0)
                Disks.Add(new(folder.FullName, free, total));
            else Skipped++;
        }

        List<Candidate> logs = [];
        if (Plain(new DirectoryInfo(state)))
        {
            Visit(state, entry => {
                if (entry is FileInfo f && IsLog(f.Name)) logs.Add(Snapshot(f));
            });
            if (logs.Count > 0) Items.Add(new("SpaceLogs", state, logs.Sum(f => f.Bytes), logs));
        }

        var systems = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        if (Path.IsPathFullyQualified(system)) systems.Add(Path.TrimEndingDirectorySeparator(Path.GetFullPath(system)));
        if (Path.IsPathFullyQualified(storage) && Plain(new DirectoryInfo(storage)))
        {
            Visit(storage, entry => {
                if (entry is FileInfo f && (f.Name == Firmware.FileName || f.Name == Firmware.PartName))
                    Items.Add(new(f.Name == Firmware.FileName ? "SpaceImage" : "SpacePart", storage, f.Length, [Snapshot(f)], f.Name));
                if (entry is DirectoryInfo dir && Regex.IsMatch(dir.Name,
                    "^" + Regex.Escape(Path.GetFileName(destination)) + "(-[0-9a-f]{8})?$"))
                    systems.Add(dir.FullName);
            });
        }
        else Skipped++;

        foreach (var path in systems)
            AddFolder("SpaceSystem", path);
        AddFolder("SpaceData", Path.Combine(state, "SystemData"));
        if (Path.IsPathFullyQualified(library) && Directory.Exists(library))
        {
            if (!Plain(new DirectoryInfo(library))) { Skipped++; return; }
            Visit(library, entry => {
                if (entry is not DirectoryInfo home) return;
                bool archive = Regex.IsMatch(home.Name, @"^\.removed-[0-9a-f]{64}-[0-9a-f]{32}$");
                if (archive || Regex.IsMatch(home.Name, "^[0-9a-f]{64}$"))
                    Items.Add(new(archive ? "SpaceArchive" : "SpaceApp", home.FullName,
                        Measure(home.FullName, token), [], AppName(home)));
            });
        }

        void AddFolder(string label, string path)
        {
            if (!Directory.Exists(path)) return;
            if (!Plain(new DirectoryInfo(path))) { Skipped++; return; }
            Items.Add(new(label, path, Measure(path, token), []));
        }
    }

    static bool IsLog(string name) => Regex.IsMatch(name, @"^(system|app)-[0-9]{8}-[0-9]{9}Z\.log$");

    // Revalidate the preview. Never expand a selection into a directory delete.
    internal List<Candidate> Clean(IEnumerable<Candidate> selected)
    {
        var allowed = Items.SelectMany(item => item.Files).ToHashSet();
        List<Candidate> removed = [];
        foreach (var file in selected.Distinct())
        {
            if (!allowed.Contains(file)) continue;
            try
            {
                var current = new FileInfo(file.Path);
                if (!current.Exists || !Plain(current.Directory) ||
                    current.Attributes.HasFlag(FileAttributes.ReparsePoint) || Snapshot(current) != file) continue;
                File.Delete(current.FullName);
                removed.Add(file);
            }
            catch (Exception ex) when (Unavailable(ex)) { }
        }
        return removed;
    }
}
