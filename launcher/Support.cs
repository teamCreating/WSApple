using System.IO.Compression;
using System.Net.Http;
using System.Reflection;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace Launcher;

internal static class Support
{
    const string Repository = "teamCreating/WSUAP";
    const string Site = "https://github.com/" + Repository;
    internal static readonly Uri Releases = new(Site + "/releases/latest");
    internal static readonly Version Local = typeof(Support).Assembly.GetName().Version!;
    static string Build => typeof(Support).Assembly
        .GetCustomAttribute<AssemblyInformationalVersionAttribute>()?.InformationalVersion ?? Local.ToString();
    static readonly HttpClient Client = new() { Timeout = TimeSpan.FromSeconds(10), MaxResponseContentBufferSize = 1024 * 1024 };

    internal static Version ParseTag(string? tag)
    {
        var match = Regex.Match(tag ?? "", @"\A(?:v?([0-9]+\.[0-9]+\.[0-9]+)|snapshot-([0-9]+\.[0-9]+\.[0-9]+\.[1-9][0-9]*))\z");
        if (match.Success && Version.TryParse(match.Groups[1].Success ? match.Groups[1].Value : match.Groups[2].Value, out var version))
            return version;
        throw new InvalidDataException("Unexpected release tag");
    }

    internal record Package(Uri Url, long Size, string Hash, bool LauncherOnly);
    internal record Release(Version Version, Package? Asset);

    internal static Release ParseRelease(JsonElement root)
    {
        var tag = root.GetProperty("tag_name").GetString();
        var version = ParseTag(tag);
        Package? fallback = null;
        foreach (var asset in root.GetProperty("assets").EnumerateArray())
        {
            var name = asset.GetProperty("name").GetString();
            bool launcherOnly = name == "WSUAP-Launcher-windows-x64.zip";
            if (!launcherOnly && name != $"WSUAP-{tag}-windows-x64.zip" && name != "WSUAP-windows-x64.zip") continue;
            if (!asset.TryGetProperty("digest", out var digest) || digest.GetString() is not string hash
                || !Regex.IsMatch(hash, @"\Asha256:[a-fA-F0-9]{64}\z")) continue;
            var size = asset.GetProperty("size").GetInt64();
            if (size is <= 0 or > 2147483648) continue;
            var package = new Package(new($"{Site}/releases/download/{tag}/{name}"), size, hash[7..], launcherOnly);
            if (!launcherOnly) return new(version, package);
            fallback = package;
        }
        return new(version, fallback);
    }

    internal static async Task<Release> Latest(CancellationToken token)
    {
        using var request = new HttpRequestMessage(HttpMethod.Get,
            $"https://api.github.com/repos/{Repository}/releases/latest");
        request.Headers.UserAgent.ParseAdd($"WSUAP-Launcher/{Local}");
        using var response = await Client.SendAsync(request, token).ConfigureAwait(false);
        response.EnsureSuccessStatusCode();
        using var json = JsonDocument.Parse(await response.Content.ReadAsByteArrayAsync(token).ConfigureAwait(false));
        return ParseRelease(json.RootElement);
    }

    static string EnvironmentInfo => $"Launcher: {Build}\nOS: {Environment.OSVersion}\n.NET: {Environment.Version}";
    internal static Uri Issue()
    {
        var body = $"## Steps to reproduce\n1. \n\n## Expected behavior\n\n## Actual behavior\n\n## Environment\n{EnvironmentInfo}";
        return new($"{Site}/issues/new?title={Uri.EscapeDataString("[Launcher] ")}&body={Uri.EscapeDataString(body)}");
    }

    internal static void Export(Stream destination, string folder, string[] events)
    {
        using var archive = new ZipArchive(destination, ZipArchiveMode.Create, leaveOpen: true);
        using (var writer = new StreamWriter(archive.CreateEntry("launcher.log").Open()))
        {
            writer.WriteLine(EnvironmentInfo);
            foreach (var line in events) writer.WriteLine(line);
        }
        if (!Path.IsPathFullyQualified(folder) || !Directory.Exists(folder)) return;
        foreach (var kind in new[] { "system", "app" })
        {
            var latest = new DirectoryInfo(folder).EnumerateFiles($"{kind}-*.log")
                .Where(f => !f.Attributes.HasFlag(FileAttributes.ReparsePoint)
                    && Regex.IsMatch(f.Name, $@"^{kind}-[0-9]{{8}}-[0-9]{{9}}Z\.log$"))
                .MaxBy(f => f.LastWriteTimeUtc);
            if (latest == null) continue;
            using var source = latest.Open(FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
            using var entry = archive.CreateEntry(latest.Name, CompressionLevel.Fastest).Open();
            source.CopyTo(entry);
        }
    }
}
