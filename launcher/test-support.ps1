#requires -Version 7.4
# Exercise the release, issue and archive helpers offline without loading WinUI.
$ErrorActionPreference = 'Stop'
$folder = [IO.Directory]::CreateTempSubdirectory('launcher-check-')
try {
    Add-Type -TypeDefinition @"
#nullable enable
using System;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
$(Get-Content "$PSScriptRoot/Support.cs" -Raw)

public static class SupportChecks
{
    public static void Run(string path)
    {
        if (Support.ParseTag("v0.10.0") <= Support.ParseTag("0.9.9"))
            throw new Exception("Release ordering");
        var snapshot = Support.ParseTag("snapshot-1.2.3.42");
        if (snapshot <= new Version(1, 2, 3, 0) || snapshot >= Support.ParseTag("v1.2.4"))
            throw new Exception("Snapshot ordering");
        foreach (var tag in new[] { "snapshot-1.2.3", "snapshot-1.2.3.0", "v1.2.3.4", "v1.0.0-rc1", "v1.2", "archive/1.2.3", "" })
        {
            try { Support.ParseTag(tag); throw new Exception("Accepted " + tag); }
            catch (InvalidDataException) { }
        }

        File.WriteAllText(Path.Combine(path, "system-private.log"), "private");
        File.WriteAllText(Path.Combine(path, "system.txt"), "private");
        const string session = "system-20261231-123456789Z.log";
        const string appSession = "app-20261231-123456789Z.log";
        foreach (var count in new[] { 1, 2, 3 })
        {
            if (count == 2) File.WriteAllText(Path.Combine(path, session), "session");
            if (count == 3) File.WriteAllText(Path.Combine(path, appSession), "app trace");
            using var stream = new MemoryStream();
            Support.Export(stream, path, new[] { "test event", path });
            stream.Position = 0;
            using var zip = new ZipArchive(stream);
            string Read(string name)
            {
                using var reader = new StreamReader(zip.GetEntry(name)!.Open());
                return reader.ReadToEnd();
            }
            if (zip.Entries.Count != count || !Read("launcher.log").Contains("test event")
                || (count >= 2 && Read(session) != "session")
                || (count == 3 && Read(appSession) != "app trace"))
                throw new Exception("Unexpected archive contents");
        }

        var issue = Support.Issue();
        var query = Uri.UnescapeDataString(issue.Query);
        if (issue.Host != "github.com" || !issue.AbsolutePath.EndsWith("/issues/new")
            || !query.Contains("Steps to reproduce") || !query.Contains("Launcher:")
            || query.Contains(path) || query.Contains("test event"))
            throw new Exception("Unexpected issue draft");
    }
}
"@
    [Launcher.SupportChecks]::Run($folder.FullName)
    Write-Output 'Release tags, ZIP contents and issue draft OK'
} finally {
    $folder.Delete($true)
}
