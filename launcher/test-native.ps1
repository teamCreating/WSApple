#requires -Version 7.4
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/..").Path
. "$root/tools/wsm/dynarmic.ps1"
Initialize-WsmBuildTools
$work = "$root/build/LauncherNative"
$obj = "$work/obj/WSUAP.Launcher"
$target = "$work/native-checks.exe"
Push-Location $work
try {
    Invoke-ProbeTool cl.exe /nologo /std:c++20 /permissive- /utf-8 /EHsc /MD /bigobj /DNOMINMAX /DWIN32_LEAN_AND_MEAN "/I$root/build/LauncherDeps" "$PSScriptRoot/native/Checks.cpp" "$obj/Services.obj" "$obj/miniz.obj" /link shell32.lib ole32.lib winhttp.lib bcrypt.lib version.lib "/OUT:$target"
    $profileDir = [IO.Directory]::CreateTempSubdirectory('wsuap-check-')
    $before = $env:INT_MANAGER_PROFILE
    try {
        $env:INT_MANAGER_PROFILE = $profileDir.FullName
        $state = [IO.Directory]::CreateDirectory("$profileDir/Launcher/SystemData")
        $other = [IO.Directory]::CreateDirectory("$profileDir/other")
        [IO.File]::WriteAllText("$other/data.txt",'protected')
        New-Item -ItemType Junction -Path "$state/link" -Target $other.FullName | Out-Null
        Invoke-ProbeTool $target $profileDir.FullName
        $zip = [IO.Compression.ZipFile]::OpenRead("$profileDir/logs.zip")
        try {
            if ($zip.Entries.Count -ne 2 -or !$zip.GetEntry('launcher.log') -or !$zip.GetEntry('app-20260101-120000000Z.log')) {
                throw 'Wrong log selection'
            }
        } finally { $zip.Dispose() }
    } finally {
        $env:INT_MANAGER_PROFILE = $before
        $profileDir.Delete($true)
    }
} finally { Pop-Location }
