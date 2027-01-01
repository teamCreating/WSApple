#requires -Version 7.4
# Only the disposable profile below is scanned and cleaned.
$ErrorActionPreference = 'Stop'
$temp = [IO.Directory]::CreateTempSubdirectory('wsuap-storage-')
try {
    $source = @"
#nullable enable
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using System.Net.Http;
using System.Net;
using System.Net.Http.Headers;
using System.Security.Cryptography;
$(Get-Content "$PSScriptRoot/StorageInventory.cs" -Raw)
$((Get-Content "$PSScriptRoot/Firmware.cs" -Raw).Split('namespace Launcher;')[-1])

public static class StorageChecks
{
    public static void Run(string root)
    {
        string Folder(string name) => Directory.CreateDirectory(Path.Combine(root, name)).FullName;
        string Write(string dir, string name, string data = "1234")
        {
            var path = Path.Combine(dir, name);
            File.WriteAllText(path, data);
            return path;
        }
        string state = Folder("Launcher"), storage = Folder("Downloads"), system = Folder("Downloads/build");
        string library = Folder("Apps"), hash = new string('a', 64);
        string app = Folder("Apps/" + hash), archive = Folder("Apps/.removed-" + hash + "-" + Guid.NewGuid().ToString("N"));
        string data = Write(Folder("Launcher/SystemData"), "save");
        string bundle = Write(app, "current.json", "{\"identifier\":\"demo.app\"}");
        string archived = Write(archive, "save");
        string guest = Write(system, "kernel");
        string other = Write(storage, "local.ipsw");
        string custom = Write(state, "app-other.log");
        string image = Write(storage, Firmware.FileName), part = Write(storage, Firmware.PartName);
        string log = Write(state, "system-20260101-120000000Z.log");
        string locked = Write(state, "app-20260101-120000000Z.log");
        string changed = Write(state, "app-20260101-120000001Z.log");

        StorageInventory Scan()
        {
            var inventory = new StorageInventory(storage, state, system, library, system);
            inventory.Scan(CancellationToken.None);
            return inventory;
        }
        var view = Scan();
        if (view.Disks.Count == 0 || view.Skipped == 0 ||
            view.Items.Single(i => i.Label == "SpaceSystem").Bytes != 4 ||
            view.Items.Single(i => i.Label == "SpaceData").Bytes != 4 ||
            view.Items.Single(i => i.Label == "SpaceApp").Name != "demo.app" ||
            view.Items.Single(i => i.Label == "SpaceArchive").Bytes != 4)
            throw new Exception("Incorrect usage or junction traversal");
        var preview = view.Items.SelectMany(i => i.Files).ToList();
        if (preview.Count != 5) throw new Exception("Incorrect cleanup scope");
        File.AppendAllText(changed, "new");
        using (File.Open(locked, FileMode.Open, FileAccess.Write, FileShare.Read))
        {
            var removed = view.Clean(preview.Where(f => f.Path != image));
            if (removed.Count != 2 || File.Exists(log) || File.Exists(part))
                throw new Exception("Cleanup did not respect locks or changed files");
        }
        foreach (var path in new[] {image, other, custom, guest, data, bundle, archived, locked, changed})
            if (!File.Exists(path)) throw new Exception("Unexpected deletion " + path);
        var next = Scan();
        if (next.Clean(next.Items.Single(i => i.Label == "SpaceImage").Files).Count != 1 || File.Exists(image))
            throw new Exception("IPSW cleanup failed");
        try { Scan().Scan(new CancellationToken(true)); throw new Exception("Ignored cancellation"); }
        catch (OperationCanceledException) { }
    }
}
"@
    Add-Type -TypeDefinition $source
    $system = [IO.Directory]::CreateDirectory((Join-Path $temp.FullName 'Downloads/build'))
    $target = [IO.Directory]::CreateDirectory((Join-Path $temp.FullName 'external'))
    [IO.File]::WriteAllText((Join-Path $target.FullName 'keep'), 'not part of this system')
    $junction = Join-Path $system.FullName 'linked'
    [void](New-Item -ItemType Junction -Path $junction -Target $target.FullName)
    [Launcher.StorageChecks]::Run($temp.FullName)
    Write-Output 'Storage sizes, junctions, selective cleanup, changed and locked files, cancellation OK'
} finally {
    $temp.Delete($true)
}
