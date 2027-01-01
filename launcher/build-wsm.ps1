#requires -Version 7.4
# Build in an independent WSM checkout so its ABI and dependencies stay together.
[CmdletBinding(DefaultParameterSetName='Source')]
param(
    [Parameter(Mandatory, ParameterSetName='Source')][string]$SourceDirectory,
    [Parameter(ParameterSetName='Source')][string]$NugetPath = 'nuget.exe',
    [Parameter(Mandatory, ParameterSetName='Prebuilt')][string]$LauncherDirectory
)
$ErrorActionPreference = 'Stop'
$destination = Join-Path (Resolve-Path "$PSScriptRoot/..").Path 'build/WSM'
if (Test-Path -LiteralPath $destination) {
    throw "Move the existing $destination aside first, or select the new Wsm.Launcher.exe in WSUAP."
}
if ($PSCmdlet.ParameterSetName -eq 'Source') {
    . "$PSScriptRoot/../tools/wsm/dynarmic.ps1"
    $nuget = (Get-Command $NugetPath -CommandType Application).Source
    Initialize-WsmBuildTools
    Push-Location -LiteralPath $SourceDirectory
    $generator = $env:CMAKE_GENERATOR
    try {
        if (!(Test-Path launcher/Wsm.slnx)) { throw 'Expected the upstream WSM WinUI source tree.' }
        $env:CMAKE_GENERATOR = 'Ninja'
        Invoke-ProbeTool cargo build --locked --release --workspace --jobs 4
        Invoke-ProbeTool pwsh -NoProfile -File ./scripts/build-vgpu.ps1
        Invoke-ProbeTool $nuget restore launcher/packages.config -PackagesDirectory target/packages -NonInteractive
        Invoke-ProbeTool msbuild launcher/Wsm.slnx /p:Configuration=Release /p:Platform=x64 /v:minimal
        $LauncherDirectory = (Resolve-Path target/launcher).Path
    } finally {
        $env:CMAKE_GENERATOR = $generator
        Pop-Location
    }
}
$source = (Resolve-Path -LiteralPath $LauncherDirectory).Path
foreach ($file in 'Wsm.Launcher.exe','wsm-launcher-store.exe','Wsm.Guest.exe','wsm_host.dll',
                  'wsm-fwprep.exe','wsm.exe','wsm_reims.dll','GPUBundles') {
    if (!(Test-Path -LiteralPath (Join-Path $source $file))) { throw "Missing WSM component: $file" }
}
$stage = "$destination-$([guid]::NewGuid().ToString('N'))"
[void][IO.Directory]::CreateDirectory($stage)
Get-ChildItem -LiteralPath $source -Force | Where-Object Extension -ne '.pdb' |
    Copy-Item -Destination $stage -Recurse -Force
[IO.Directory]::Move($stage, $destination)
Write-Output "WSM ready in $destination"
