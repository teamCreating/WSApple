using System.Diagnostics;
using System.Text;
using System.Text.Json;

namespace Launcher;

internal static class Runtime
{
    internal static readonly string Root = FindRoot();
    internal static readonly bool Packaged = HasPackageIdentity();
    static bool HasPackageIdentity()
    {
        try { return Windows.ApplicationModel.Package.Current != null; }
        catch (InvalidOperationException) { return false; } // Unpackaged Win32 launch.
    }
    internal static readonly string Profile = Environment.GetEnvironmentVariable("INT_MANAGER_PROFILE")
        ?? Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "iUWP");
    internal static string State => Path.Combine(Profile, "Launcher");
    internal static string Settings => Path.Combine(State, "system.txt");
    internal static string Python => Path.Combine(Root, "iNT/.venv/Scripts/python.exe");
    internal static string Host => Path.Combine(Root, "iNT/build/iuwp.exe");

    static string FindRoot()
    {
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir != null; dir = dir.Parent)
            if (File.Exists(Path.Combine(dir.FullName, "wsapple.ps1"))) return dir.FullName;
        throw new DirectoryNotFoundException("请在 WSUAP 项目内运行启动器。");
    }

    internal record Folders(string Library, string Sysroot);
    internal record Entry(string Name, string Identifier, string Version, string Build, string? Icon);
    internal record Catalog(Entry[] Apps, string[] Issues);

    internal static Folders Load()
    {
        if (!Path.IsPathFullyQualified(Profile)) throw new IOException("INT_MANAGER_PROFILE 必须为绝对路径。");
        Directory.CreateDirectory(State);
        var config = Path.Combine(Profile, "library.json");
        var folders = File.Exists(config) ? JsonSerializer.Deserialize<Folders>(File.ReadAllText(config))
            : new Folders(Path.Combine(Profile, "Apps"), "");
        if (folders == null || !Path.IsPathFullyQualified(folders.Library))
            throw new IOException("请检查 iNT Manager 的 library.json。");
        return folders with { Sysroot = File.Exists(Settings) ? File.ReadAllText(Settings) : folders.Sysroot };
    }

    internal static async Task<string> Run(string file, string[] args, Action<string>? status = null,
        bool existingAllowed = false, bool capture = false, LaunchPlan? plan = null,
        CancellationToken token = default)
    {
        var start = new ProcessStartInfo(file) {
            WorkingDirectory = Root, UseShellExecute = false, CreateNoWindow = true,
            RedirectStandardOutput = true, RedirectStandardError = true,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8
        };
        if (status != null) start.Environment["WSUAP_INSTALL_PROGRESS"] = "1";
        foreach (var arg in args) start.ArgumentList.Add(arg);
        if (plan != null)
            foreach (var (key, value) in plan.Environment) start.Environment[key] = value;
        using var log = plan?.LogKind is string kind
            ? new FileStream(Path.Combine(State, $"{kind}-{DateTime.UtcNow:yyyyMMdd-HHmmssfff}Z.log"),
                FileMode.CreateNew, FileAccess.Write, FileShare.Read, 4096, useAsync: true)
            : null;
        token.ThrowIfCancellationRequested();
        using var process = Process.Start(start)!;
        async Task<string> Read(StreamReader reader, bool output)
        {
            var buffer = new StringBuilder();
            long remaining = 256L * 1024 * 1024;
            while (await reader.ReadLineAsync().ConfigureAwait(false) is string line)
            {
                if (!output && log != null && remaining > 0)
                {
                    var bytes = Encoding.UTF8.GetBytes(line + Environment.NewLine);
                    remaining -= bytes.Length;
                    if (remaining >= 0)
                    {
                        try { await log.WriteAsync(bytes).ConfigureAwait(false); }
                        catch (IOException) { remaining = 0; }
                    }
                }
                if (status != null && line.StartsWith("WSUAP_PROGRESS ", StringComparison.Ordinal))
                {
                    status(line);
                    continue;
                }
                buffer.AppendLine(line);
                if (!(capture && output) && buffer.Length > 4096) buffer.Remove(0, buffer.Length - 4096);
            }
            return buffer.ToString().Trim();
        }
        var stdout = Read(process.StandardOutput, true);
        var stderr = Read(process.StandardError, false);
        try { await process.WaitForExitAsync(token); }
        catch (OperationCanceledException)
        {
            if (!process.HasExited) process.Kill();
            await Task.WhenAll(stdout, stderr);
            throw;
        }
        var result = await stdout;
        var error = await stderr;
        if (existingAllowed && process.ExitCode == 80) return result;
        if (process.ExitCode != 0)
            throw new IOException(error.Length > 0 ? error : $"运行失败（{process.ExitCode}） {result}");
        return existingAllowed ? "" : result;
    }

    internal static Task<string> Ipa(string library, string[] args, bool detectUpdate = false,
        Action<string>? status = null, LaunchPlan? plan = null) =>
        Run(Python, ["-B", "-X", "utf8", "iNT/tools/ipa.py", "--library", library, .. args],
            status: status, existingAllowed: detectUpdate, capture: args[0] == "list", plan: plan);

    internal static Task<string> Shell(string script, string[] args, Action<string>? status = null,
        LaunchPlan? plan = null) =>
        Run(Packaged ? Path.Combine(Root, "PowerShell", "pwsh.exe") : "pwsh.exe",
            ["-NoProfile", "-NonInteractive", "-File", Path.Combine(Root, script), .. args], status,
            plan: plan);

    internal static async Task Check(string system)
    {
        if (!Path.IsPathFullyQualified(system) || !Directory.Exists(system))
            throw new IOException("找不到系统目录，请重新选择。");
        if (!File.Exists(Host) || !File.Exists(Python) ||
            !File.Exists(Path.Combine(Root, "iNT/build/Runtime/iUWPUIKit.dylib")))
            throw new IOException("运行组件不完整，请运行 ./build.ps1 -Launcher。");
        await Run(Host, ["--check-system", system]);
    }
}
