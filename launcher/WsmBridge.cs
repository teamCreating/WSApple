using System.Diagnostics;
using System.Text;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace Launcher;

// Keep WSM's store and native WinUI guest together. The in-tree wsm.exe is a different CLI.
internal sealed class WsmBridge
{
    internal const string LauncherFile = "Wsm.Launcher.exe";
    const string StoreFile = "wsm-launcher-store.exe";
    internal string Folder { get; }
    internal record Instance(string Id, string Name, string Version, string Build);
    internal record Firmware(string RuntimeId, string Runtime, string Version, string Build, string Board, bool Ready);
    internal record Reply(bool Ok, string? Error, Instance[]? Instances, Firmware[]? Runtimes, string? Selected);
    internal sealed class StoreError(string code) : Exception(code);

    internal WsmBridge(string folder)
    {
        if (!Path.IsPathFullyQualified(folder)) throw new DirectoryNotFoundException(folder);
        Folder = Path.GetFullPath(folder);
        foreach (var name in new[] { LauncherFile, StoreFile, "Wsm.Guest.exe", "wsm_host.dll", "wsm.exe", "wsm-fwprep.exe", "wsm_reims.dll" })
            if (!File.Exists(Path.Combine(Folder, name))) throw new FileNotFoundException(name);
    }

    static bool ValidId(string id) => id != null && Regex.IsMatch(id, @"\A[a-f0-9]{32}\z");

    internal ProcessStartInfo OpenCommand(string? id = null, bool edit = false)
    {
        var start = new ProcessStartInfo(Path.Combine(Folder, LauncherFile)) {
            WorkingDirectory = Folder, UseShellExecute = false
        };
        if (id != null)
        {
            if (!ValidId(id)) throw new InvalidDataException();
            start.ArgumentList.Add(edit ? "--edit" : "--show");
            start.ArgumentList.Add(id);
        }
        return start;
    }

    async Task<Reply> Request(object request, bool readOnly)
    {
        var start = new ProcessStartInfo(Path.Combine(Folder, StoreFile)) {
            WorkingDirectory = Folder, UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true,
            StandardInputEncoding = new UTF8Encoding(false), StandardOutputEncoding = Encoding.UTF8
        };
        using var process = Process.Start(start) ?? throw new IOException();
        var response = process.StandardOutput.ReadToEndAsync();
        var errors = process.StandardError.BaseStream.CopyToAsync(Stream.Null);
        // A read can be abandoned. Let the store finish any write transaction itself.
        using var timeout = new CancellationTokenSource();
        if (readOnly) timeout.CancelAfter(TimeSpan.FromSeconds(30));
        try
        {
            await process.StandardInput.WriteAsync(JsonSerializer.Serialize(request));
            process.StandardInput.Close();
            await process.WaitForExitAsync(timeout.Token);
            await errors;
            var result = JsonSerializer.Deserialize<Reply>(await response, JsonSerializerOptions.Web);
            if (process.ExitCode != 0 || result == null) throw new InvalidDataException();
            if (!result.Ok) throw new StoreError(result.Error ?? "unknown");
            return result;
        }
        catch (OperationCanceledException) when (timeout.IsCancellationRequested)
        {
            if (!process.HasExited) process.Kill();
            throw new TimeoutException();
        }
    }

    internal async Task<Instance[]> List()
    {
        var reply = await Request(new { op = "list" }, true);
        if (reply.Instances == null || reply.Instances.Any(i => i == null || !ValidId(i.Id) || string.IsNullOrWhiteSpace(i.Name)))
            throw new InvalidDataException();
        return reply.Instances.OrderByDescending(i => i.Id == reply.Selected).ToArray();
    }

    internal async Task<Firmware[]> Catalog()
    {
        var reply = await Request(new { op = "catalog" }, true);
        return reply.Runtimes?.Where(r => r.Ready && Path.IsPathFullyQualified(r.Runtime)).ToArray()
            ?? throw new InvalidDataException();
    }

    internal Task<Reply> Import(string path) => Request(new { op = "importInstance", path }, false);

    internal Task<Reply> Create(string name, Firmware firmware) => Request(new {
        op = "create", name = name.Trim(), catalogOnly = true, runtime = firmware.Runtime,
        runtimeId = firmware.RuntimeId, allowNetwork = false
    }, false);
}
