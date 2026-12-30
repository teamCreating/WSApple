#requires -Version 7.3
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot/icons.ps1"
& dotnet build "$PSScriptRoot/WSUAP.Launcher.csproj" -c Release -p:Platform=x64 -v:minimal
if ($LASTEXITCODE) { throw 'WinUI 3 启动器构建失败。' }
