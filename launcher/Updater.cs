using System.Diagnostics;
using System.IO.Compression;
using System.Net.Http;
using System.Reflection;
using System.Security.Cryptography;

namespace Launcher;

internal static class Updater
{
    const string Launcher = "build/Launcher/WSUAP.Launcher";
    internal static bool IsDistribution(string root) =>
        File.Exists(Path.Combine(root, "SHA256SUMS.txt")) &&
        !Path.Exists(Path.Combine(root, ".git")) && !File.Exists(Path.Combine(root, "Cargo.toml"));

    internal static async Task Prepare(string root, bool full, Version version, Support.Package asset,
        IProgress<int> progress, CancellationToken token)
    {
        var exe = Path.GetFullPath(Launcher + ".exe", root);
        if (!string.Equals(exe, Environment.ProcessPath, StringComparison.OrdinalIgnoreCase))
            throw new InvalidOperationException("Unexpected launcher location.");
        var stage = Directory.CreateDirectory(Path.Combine(root, ".update-" + Guid.NewGuid().ToString("N"))).FullName;
        try
        {
            using var timeout = CancellationTokenSource.CreateLinkedTokenSource(token);
            timeout.CancelAfter(TimeSpan.FromMinutes(30));
            using var client = new HttpClient();
            using var response = await client.GetAsync(asset.Url, HttpCompletionOption.ResponseHeadersRead, timeout.Token)
                .ConfigureAwait(false);
            response.EnsureSuccessStatusCode();
            using var input = await response.Content.ReadAsStreamAsync(timeout.Token);
            await Task.Run(() => Stage(input, stage, version, asset, progress, timeout.Token), timeout.Token);
            token.ThrowIfCancellationRequested();

            var script = Path.Combine(stage, "update.ps1");
            using (var source = typeof(Updater).Assembly.GetManifestResourceStream("update.ps1")!)
            using (var destination = File.Create(script))
                await source.CopyToAsync(destination, token);
            token.ThrowIfCancellationRequested();
            var start = new ProcessStartInfo("pwsh.exe") {
                WorkingDirectory = root, UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true,
                ArgumentList = { "-NoProfile", "-NonInteractive", "-File", script, "-ParentId", Environment.ProcessId.ToString() }
            };
            if (full) start.ArgumentList.Add("-Full");
            using var helper = Process.Start(start)!;
            // Keep the current window alive until the helper has opened our process handle.
            try
            {
                if (await helper.StandardOutput.ReadLineAsync().WaitAsync(TimeSpan.FromSeconds(15), token) != "Ready")
                    throw new IOException("Update helper did not start.");
            }
            catch
            {
                if (!helper.HasExited) helper.Kill();
                helper.WaitForExit();
                throw;
            }
        }
        catch
        {
            Directory.Delete(stage, recursive: true);
            throw;
        }
    }

    internal static async Task Stage(Stream input, string stage, Version version, Support.Package asset,
        IProgress<int> progress, CancellationToken token)
    {
        var buffer = new byte[81920];
        using var archive = new FileStream(Path.Combine(stage, "package.zip"), FileMode.CreateNew, FileAccess.ReadWrite);
        using var hash = IncrementalHash.CreateHash(HashAlgorithmName.SHA256);
        int last = -1;
        while (true)
        {
            var count = await input.ReadAsync(buffer, token).ConfigureAwait(false);
            if (count == 0) break;
            if (archive.Length + count > asset.Size) throw new InvalidDataException("Unexpected download size.");
            hash.AppendData(buffer, 0, count);
            archive.Write(buffer, 0, count);
            var percent = (int)(archive.Length * 100 / asset.Size);
            if (percent != last) progress.Report(last = percent);
        }
        if (archive.Length != asset.Size || !asset.Hash.Equals(Convert.ToHexString(hash.GetHashAndReset()), StringComparison.OrdinalIgnoreCase))
            throw new InvalidDataException("SHA-256 or size mismatch.");

        archive.Position = 0;
        using var zip = new ZipArchive(archive, ZipArchiveMode.Read);
        var payload = Path.Combine(stage, "payload") + Path.DirectorySeparatorChar;
        long remaining = 4L << 30;
        foreach (var entry in zip.Entries)
        {
            token.ThrowIfCancellationRequested();
            if (!entry.FullName.StartsWith("WSUAP/", StringComparison.Ordinal) || entry.FullName.Contains(':'))
                throw new InvalidDataException("Unexpected package layout.");
            var path = Path.GetFullPath(entry.FullName[6..], payload);
            if (!path.StartsWith(payload, StringComparison.OrdinalIgnoreCase) || (remaining -= entry.Length) < 0)
                throw new InvalidDataException("Invalid package entry.");
            if (entry.Name.Length == 0) continue;
            Directory.CreateDirectory(Path.GetDirectoryName(path)!);
            using var content = entry.Open();
            using var output = new FileStream(path, FileMode.CreateNew, FileAccess.Write);
            await content.CopyToAsync(output, token).ConfigureAwait(false);
        }
        var required = new List<string> { Launcher + ".exe", Launcher + ".deps.json", Launcher + ".runtimeconfig.json" };
        if (!asset.LauncherOnly) required.AddRange(["wsapple.ps1", "iNT/build/iuwp.exe", "launcher/install.ps1"]);
        foreach (var file in required)
            if (!File.Exists(Path.Combine(payload, file))) throw new InvalidDataException("Missing " + file);
        var assembly = AssemblyName.GetAssemblyName(Path.Combine(payload, Launcher + ".dll"));
        if (assembly.Name != "WSUAP.Launcher" || assembly.Version?.ToString(version.Revision < 0 ? 3 : 4) != version.ToString())
            throw new InvalidDataException("Launcher version does not match the release.");
    }
}
