#requires -Version 7.3
param([string]$Zig, [string]$Bridge, [string]$Output)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$root = (Resolve-Path "$PSScriptRoot/../..").Path
if (!$Zig) { $Zig = "$root/.venv/Lib/site-packages/ziglang/zig.exe" }
$Zig = (Resolve-Path -LiteralPath $Zig).Path
if ((& $Zig version) -ne '0.14.1') { throw 'Expected Zig 0.14.1' }
if (!$Bridge) { $Bridge = "$root/build/iuwp_phase3.dll" }
if (!$Output) { $Output = "$root/build/phase5a-native-arm64.zip" }
$Output = [IO.Path]::GetFullPath($Output, $PWD.Path)
$Bridge = [IO.Path]::GetFullPath($Bridge, $PWD.Path)
$work = New-Item -ItemType Directory -Force "$root/build/phase5a-native-arm64"
Push-Location $root
try {
    $common = @('c++', '-target', 'aarch64-windows-gnu', '-std=c++20', '-O2', '-s', '-Ithird_party/idroid')
    $libs = @('-lbcrypt', '-lws2_32', '-liphlpapi', '-lcrypt32', '-lwinmm')
    $guests = 'hello', 'memory', 'anonshared', 'machvm', 'mementry', 'ports', 'notifications', 'vectorio', 'environment'
    foreach ($guest in $guests) {
        & $Zig cc -target aarch64-ios -c -O2 -ffreestanding -mno-red-zone -fno-stack-protector "tests/guest/$guest.c" -o "$work/$guest.o"
        & $Zig build-exe "$work/$guest.o" -target aarch64-ios "-L$(Split-Path $Zig)/lib/libc/darwin" -fentry=_main -fno-compiler-rt -fstrip "-femit-bin=$work/$guest"
        $image = [IO.File]::ReadAllBytes("$work/$guest")
        if ([BitConverter]::ToUInt32($image, 0) -ne 0xfeedfacfu -or [BitConverter]::ToUInt32($image, 4) -ne 0x0100000c) {
            throw "Not an ARM64 Mach-O: $guest"
        }
    }
    $include = New-Item -ItemType Directory -Force "$work/include"
    [IO.File]::WriteAllText("$include/fixture.inc", ([IO.File]::ReadAllBytes("$work/environment") -join ','))
    & $Zig @common -Isrc "-I$include" tools/experiments/arm64/tls.cpp @libs -o "$work/tls.exe"
    & $Zig @common -Isrc tests/native_memory.cpp @libs -o "$work/native_memory.exe"
    & $Zig @common -municode tests/codesign.cpp -lbcrypt -o "$work/codesign.exe"
    $tests = 'scene', 'boot_touch_test', 'io_digitizer', 'io_digitizer_event'
    foreach ($test in $tests) {
        & $Zig @common "tests/$test.cpp" -o "$work/$test.exe"
    }
    & $Zig @common -municode -DIUWP_NATIVE_BACKEND src/main.cpp src/windows/desktop.cpp -Isrc ../engines/ios/native.cpp `
        -luser32 -lgdi32 -lntdll -lole32 -luuid -limm32 @libs -o "$work/iuwp-native-arm64.exe"
    & $Zig @common tests/trust_ports.cpp @libs -o "$work/trust_ports.exe"
    Copy-Item -LiteralPath $Bridge -Destination "$work/iuwp_phase3.dll"
    $binaries = @('tls.exe', 'native_memory.exe', 'codesign.exe', 'trust_ports.exe', 'iuwp-native-arm64.exe', 'iuwp_phase3.dll')
    $binaries += $tests | ForEach-Object { "$_.exe" }
    foreach ($name in $binaries) {
        $pe = [System.Reflection.PortableExecutable.PEReader]::new([IO.File]::OpenRead("$work/$name"))
        try {
            if ($pe.PEHeaders.CoffHeader.Machine -ne 'Arm64') { throw "Not ARM64: $name" }
        } finally { $pe.Dispose() }
    }
    $archivePath = "$work/kit-$([guid]::NewGuid()).zip"
    $archive = [IO.Compression.ZipFile]::Open($archivePath, 'Create')
    function Add-File($path, $entry) {
        [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, (Resolve-Path -LiteralPath $path).Path, $entry)
    }
    try {
        foreach ($name in $binaries + ($guests | Where-Object { $_ -ne 'environment' })) {
            Add-File "$work/$name" "build/$name"
        }
        foreach ($project in 'idroid', 'ioswine', 'x86sim') {
            foreach ($name in 'LICENSE', 'README.md') {
                Add-File "third_party/$project/$name" "third_party/$project/$name"
            }
        }
        Add-File '../wsm/LICENSE' 'third_party/wsm/LICENSE'
        $source = Join-Path $work "source-$([guid]::NewGuid())"
        & pwsh -NoProfile -File tools/wsm/phase3/build.ps1 -BootArm64 -ExportSource $source
        foreach ($file in Get-ChildItem -LiteralPath $source -Recurse -File) {
            $relative = [IO.Path]::GetRelativePath($source, $file.FullName).Replace('\','/')
            Add-File $file.FullName "third_party/wsm/$relative"
        }
        Add-File "$PSScriptRoot/README.md" README.md
        Add-File "$PSScriptRoot/test.ps1" test.ps1
        Add-File tools/firmware/phase5a.paths phase5a.paths
    } finally { $archive.Dispose() }
    Move-Item -LiteralPath $archivePath -Destination $Output -Force
    Get-FileHash -LiteralPath $Output
} finally { Pop-Location }
