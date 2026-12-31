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
        if (tag != null && Regex.IsMatch(tag, @"\Av?[0-9]+\.[0-9]+\.[0-9]+\z")
            && Version.TryParse(tag.TrimStart('v'), out var version))
            return version;
        throw new InvalidDataException("Unexpected release tag");
    }

    internal static async Task<Version> Latest(CancellationToken token)
    {
        using var request = new HttpRequestMessage(HttpMethod.Get,
            $"https://api.github.com/repos/{Repository}/releases/latest");
        request.Headers.UserAgent.ParseAdd($"WSUAP-Launcher/{Local}");
        using var response = await Client.SendAsync(request, token).ConfigureAwait(false);
        response.EnsureSuccessStatusCode();
        using var json = JsonDocument.Parse(await response.Content.ReadAsByteArrayAsync(token).ConfigureAwait(false));
        return ParseTag(json.RootElement.GetProperty("tag_name").GetString());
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
        var latest = new DirectoryInfo(folder).EnumerateFiles("system-*.log")
            .Where(f => !f.Attributes.HasFlag(FileAttributes.ReparsePoint)
                && Regex.IsMatch(f.Name, @"^system-[0-9]{8}-[0-9]{9}Z\.log$"))
            .MaxBy(f => f.LastWriteTimeUtc);
        if (latest == null) return;
        using var source = latest.Open(FileMode.Open, FileAccess.Read, FileShare.ReadWrite);
        using var entry = archive.CreateEntry(latest.Name, CompressionLevel.Fastest).Open();
        source.CopyTo(entry);
    }
}
