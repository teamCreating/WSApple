#requires -Version 7.0
[CmdletBinding()]
param([switch]$Test, [switch]$NativeArm64, [switch]$Arm64, [string]$Sysroot, [switch]$Library, [switch]$SystemGpu, [switch]$Npu, [switch]$Launcher,
      [switch]$PairedLoads = $true, [switch]$PairedStores = $PairedLoads,
      [switch]$ForwardRegisters = $true)
$ErrorActionPreference = 'Stop'
Push-Location $PSScriptRoot
try {
    if ($NativeArm64 -and ($Test -or $Library -or $SystemGpu -or $Sysroot -or $Launcher)) {
        throw "Use -NativeArm64 alone to build the standalone Windows ARM64 host and UIKit runtime."
    }
    if ([System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture -eq 'Arm64') {
        $Arm64 = $true
    }
    function Invoke-BuildTool($program) {
        # On Windows the previous linker output can briefly be delete-pending.
        # Retry only that write failure. Never repeat a test or a package install.
        if ($program -eq $zig -or $args[0] -eq 'tests/ld64.py') {
            for ($attempt = 0; $attempt -le 2; $attempt++) {
                $messages = & $program @args 2>&1
                $code = $LASTEXITCODE
                if ($code -eq 0) {
                    $messages
                    return
                }
                if ($attempt -eq 2 -or !($messages -match '^(?:rust-lld|lld-link): error: failed to write output .+: permission denied$')) {
                    $messages
                    throw "$program exited with $code"
                }
                Write-Warning "Linker output temporarily inaccessible. Retrying in 500 ms."
                Start-Sleep -Milliseconds 500
            }
        }
        & $program @args
        if ($LASTEXITCODE -ne 0) { throw "$program exited with $LASTEXITCODE" }
    }

    if (-not (Test-Path .venv/Scripts/python.exe)) {
        Invoke-BuildTool uv venv --python 3.13 .venv
    }
    Invoke-BuildTool uv pip install --python .venv/Scripts/python.exe ziglang==0.14.1
    if ($Test -or $Sysroot -or $Library -or $NativeArm64 -or $Launcher) {
        Invoke-BuildTool uv pip install --python .venv/Scripts/python.exe Pillow==13.0.0
    }
    $packages = '.venv/Lib/site-packages'
    $zig = "$packages/ziglang/zig.exe"
    New-Item -ItemType Directory -Force build | Out-Null
    if ($Npu) {
        if ($NativeArm64 -or [Runtime.InteropServices.RuntimeInformation]::OSArchitecture -ne 'X64') {
            throw 'The OpenVINO NPU plug-in requires the Windows x64 host.'
        }
        Invoke-BuildTool uv pip install --python .venv/Scripts/python.exe openvino==2026.5.1
        Invoke-BuildTool .venv/Scripts/python.exe tests/bridge.py --coreml
        $ov = "$packages/openvino"
        New-Item -ItemType Directory -Force build/npu | Out-Null
        Invoke-BuildTool $zig c++ -target x86_64-windows-gnu -std=c++20 -O2 -Wall -Wextra -shared "-I$ov/include" src/windows/npu.cpp "$ov/libs/openvino_c.lib" -o build/npu/iuwp_npu.dll
        foreach ($dll in 'openvino.dll', 'openvino_c.dll', 'openvino_intel_npu*.dll', 'tbb*.dll',
                         'openvino_ir_frontend.dll', 'openvino_onnx_frontend.dll') {
            Copy-Item "$ov/libs/$dll" build/npu
        }
    }
    if ($SystemGpu) {
        # Package the workspace GPU bridge with the system host. An explicit
        # WSM_REIMS_DLL remains an external runtime override.
        $workspaceBridge = Join-Path $PSScriptRoot '../wsm/target/wsm-vgpu/release/wsm_reims.dll'
        if (!$env:WSM_REIMS_DLL -and (Test-Path -LiteralPath $workspaceBridge -PathType Leaf)) {
            # Branch switches preserve target/. Let Cargo check the bridge and
            # its dependencies before copying an existing local build.
            if ((Test-Path -LiteralPath ../wsm/target/reims-vgpu/.git) -and
                (Test-Path -LiteralPath ../wsm/target/metal2vulkan/.git)) {
                Invoke-BuildTool pwsh -NoProfile -File ../wsm/scripts/build-vgpu.ps1
            }
            Copy-Item -LiteralPath $workspaceBridge -Destination build/wsm_reims.dll
        }
        if (!$Sysroot) { Invoke-BuildTool .venv/Scripts/python.exe tests/gpu_bundle.py }
        if ($Test) {
            if (!$env:WSM_REIMS_DLL -and !(Test-Path -LiteralPath build/wsm_reims.dll -PathType Leaf)) {
                throw 'Build the workspace GPU bridge or set WSM_REIMS_DLL to its absolute path.'
            }
            foreach ($testName in 'system_gpu', 'system_gpu_panel') {
                Invoke-BuildTool $zig c++ -target x86_64-windows-gnu -std=c++20 -O2 -Wall -Wextra -municode "tests/$testName.cpp" -luser32 -lole32 -luuid -o "build/$testName.exe"
                if ($testName -eq 'system_gpu_panel' -and !$env:WSM_REIMS_DLL) {
                    # This test also exercises the standalone application API,
                    # which still requires an explicit bridge.
                    try {
                        $env:WSM_REIMS_DLL = (Resolve-Path -LiteralPath build/wsm_reims.dll).Path
                        Invoke-BuildTool "./build/$testName.exe"
                    } finally {
                        $env:WSM_REIMS_DLL = $null
                    }
                } else {
                    Invoke-BuildTool "./build/$testName.exe"
                }
            }
        }
    }
    if ($Test) { Invoke-BuildTool .venv/Scripts/python.exe tests/modules.py }

    $desktop = @('-std=c++20', '-O2', '-Wall', '-Wextra', '-municode', '-Ithird_party/idroid',
                 'src/main.cpp', 'src/windows/desktop.cpp', '-luser32', '-lgdi32', '-lbcrypt', '-lntdll', '-lole32', '-luuid', '-limm32')
    function Build-TranslatedHost($architecture, $target, $exe) {
        $pairOptions = @{}
        if ($architecture -eq 'x64') {
            $pairOptions = @{ PairedLoads = $PairedLoads; PairedStores = $PairedStores; ForwardRegisters = $ForwardRegisters }
        }
        ./tools/build-unicorn.ps1 -ZigPath $zig -Architecture $architecture @pairOptions
        $engines = @('../engines/ios/unicorn.cpp')
        if ($architecture -eq 'arm64') { $engines += '../engines/ios/native.cpp' }
        Invoke-BuildTool $zig c++ -target $target @desktop "-Ibuild/$architecture/include" -Isrc @engines "build/$architecture/unicorn.a" -lws2_32 -liphlpapi -lcrypt32 -lwinmm -o $exe
        if ($Test -and $architecture -eq [Runtime.InteropServices.RuntimeInformation]::OSArchitecture.ToString()) {
            $pollTest = "build/$architecture/unicorn_budget.exe"
            Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_budget.c "build/$architecture/unicorn.a" -o $pollTest
            Invoke-BuildTool "./$pollTest"
            if ($architecture -eq 'x64') {
                $neonTest = "build/$architecture/unicorn_neon_f32.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_neon_f32.c "build/$architecture/unicorn.a" -o $neonTest
                Invoke-BuildTool "./$neonTest"
                $vectorTest = "build/$architecture/unicorn_vector.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_vector.c "build/$architecture/unicorn.a" -o $vectorTest
                Invoke-BuildTool "./$vectorTest"
                $registrationTest = "build/$architecture/unicorn_launchd.exe"
                Invoke-BuildTool $zig c++ -target $target -std=c++20 -O2 -Wall -Wextra -Isrc "-Ibuild/$architecture/include" tests/unicorn_launchd.cpp "build/$architecture/unicorn.a" -o $registrationTest
                Invoke-BuildTool "./$registrationTest"
                $svcTest = "build/$architecture/unicorn_svc.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_svc.c "build/$architecture/unicorn.a" -o $svcTest
                Invoke-BuildTool "./$svcTest"
                $resultTest = "build/$architecture/unicorn_svc_result.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_svc_result.c "build/$architecture/unicorn.a" -o $resultTest
                Invoke-BuildTool "./$resultTest"
                $branchTest = "build/$architecture/unicorn_indirect.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_indirect.c "build/$architecture/unicorn.a" -o $branchTest
                Invoke-BuildTool "./$branchTest"
                $compareTest = "build/$architecture/unicorn_compare.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_compare.c "build/$architecture/unicorn.a" -o $compareTest
                Invoke-BuildTool "./$compareTest"
                $tlbTest = "build/$architecture/unicorn_shared_tlb.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_shared_tlb.c "build/$architecture/unicorn.a" -o $tlbTest
                Invoke-BuildTool "./$tlbTest"
                $ramTest = "build/$architecture/unicorn_ram.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_ram.c "build/$architecture/unicorn.a" -o $ramTest
                Invoke-BuildTool "./$ramTest"
                $lseTest = "build/$architecture/unicorn_lse.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_lse.c "build/$architecture/unicorn.a" -o $lseTest
                Invoke-BuildTool "./$lseTest"
                foreach ($operation in 'load', 'store') {
                    $pairTest = "build/$architecture/unicorn_pair_$operation.exe"
                    Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" "tests/unicorn_pair_$operation.c" "build/$architecture/unicorn.a" -o $pairTest
                    Invoke-BuildTool "./$pairTest"
                }
                $regionsTest = "build/$architecture/unicorn_regions.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_regions.c "build/$architecture/unicorn.a" -o $regionsTest
                Invoke-BuildTool "./$regionsTest"
                $nativeTest = "build/$architecture/unicorn_native.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_native.c "build/$architecture/unicorn.a" -o $nativeTest
                Invoke-BuildTool "./$nativeTest"
                $commitTest = "build/$architecture/unicorn_jit_commit.exe"
                Invoke-BuildTool $zig cc -target $target -O2 -Wall -Wextra "-Ibuild/$architecture/include" tests/unicorn_jit_commit.c "build/$architecture/unicorn.a" -o $commitTest
                Invoke-BuildTool "./$commitTest"
            }
        }
    }
    if (!$NativeArm64) { Build-TranslatedHost x64 x86_64-windows-gnu build/iuwp.exe }
    if ($Npu -and $Test) {
        Invoke-BuildTool .venv/Scripts/python.exe tests/test_coreml.py
        if ($Sysroot) {
            Invoke-BuildTool .venv/Scripts/python.exe tests/npu.py --sysroot $Sysroot
            Invoke-BuildTool .venv/Scripts/python.exe tests/coreml_app.py $Sysroot
        } else { Invoke-BuildTool .venv/Scripts/python.exe tests/npu.py }
    }
    if ($SystemGpu -and $Sysroot) {
        Invoke-BuildTool .venv/Scripts/python.exe tests/gpu_bundle.py --sysroot $Sysroot
    }
    if ($Arm64 -or $NativeArm64) {
        Invoke-BuildTool $zig c++ -target aarch64-windows-gnu @desktop -DIUWP_NATIVE_BACKEND -Isrc ../engines/ios/native.cpp -lws2_32 -liphlpapi -lcrypt32 -o build/iuwp-native-arm64.exe
        if (!$NativeArm64) { Build-TranslatedHost arm64 aarch64-windows-gnu build/iuwp-arm64.exe }
    }
    if ($Test -or $Sysroot -or $Library -or $NativeArm64 -or $Launcher) {
        Invoke-BuildTool $zig cc -target aarch64-ios -c -O2 -ffreestanding -mno-red-zone -fno-stack-protector src/guest/present.c -o build/submit.o
        foreach ($unit in 'snapshot', 'touch', 'keyboard') {
            Invoke-BuildTool $zig clang -target arm64-apple-ios17.0 -isystem "$packages/ziglang/lib/include" -c -O2 -ffreestanding -mno-red-zone -fno-stack-protector "third_party/ioswine/$unit.m" -o "build/$unit.o"
        }
        Invoke-BuildTool .venv/Scripts/python.exe tests/bridge.py
    }
    if ($NativeArm64) { return }
    foreach ($source in Get-ChildItem tests/guest/*.c) {
        $name = $source.BaseName
        Invoke-BuildTool $zig cc -target aarch64-ios -c -O2 -ffreestanding -mno-red-zone -fno-stack-protector $source.FullName -o "build/$name.o"
        Invoke-BuildTool $zig build-exe "build/$name.o" -target aarch64-ios "-L$packages/ziglang/lib/libc/darwin" -fentry=_main -fno-compiler-rt "-femit-bin=build/$name"
    }
    if ($Test -or $Sysroot) {
        Invoke-BuildTool $zig cc -target aarch64-ios -c -O2 -ffreestanding -mno-red-zone -fno-stack-protector tests/system/guest.c -o build/system.o
        foreach ($sample in 'dispatch', 'mutex', 'condition', 'rwlock', 'exclusive', 'after', 'runloop', 'graphics', 'metal', 'surface', 'pcm', 'gpu', 'display', 'cas', 'frontboard', 'present', 'arenas', 'account', 'network', 'netwait', 'pthread', 'interfaces') {
            Invoke-BuildTool $zig cc -target aarch64-ios -c -O2 -ffreestanding -mno-red-zone -fno-stack-protector "tests/system/$sample.c" -o "build/$sample.o"
        }
        foreach ($sample in 'foundation', 'bundle', 'persistence', 'defaults', 'listing', 'uikit', 'offscreen', 'views', 'symbol', 'stream', 'urlsession', 'trust', 'remoteio', 'metalpass') {
            Invoke-BuildTool $zig clang -target arm64-apple-ios17.0 -isystem "$packages/ziglang/lib/include" -c -O2 -ffreestanding -fblocks -mno-red-zone -fno-stack-protector "tests/system/$sample.m" -o "build/$sample.o"
        }
        Invoke-BuildTool $zig clang -target arm64-apple-ios17.0 -c -O2 -ffreestanding -fblocks -mno-red-zone -fno-stack-protector tests/system/trampoline.m -o build/trampoline.o
        foreach ($unit in 'add', 'import', 'init', 'start') {
            Invoke-BuildTool $zig cc -target aarch64-ios -c -O2 -ffreestanding -mno-red-zone -fno-stack-protector "tests/framework/$unit.c" -o "build/$unit.o"
        }
        Invoke-BuildTool $zig build-lib -dynamic -target aarch64-ios "-L$packages/ziglang/lib/libc/darwin" -fno-compiler-rt --name add build/add.o '-femit-bin=build/libadd.dylib'
        Invoke-BuildTool $zig build-exe -target aarch64-ios "-L$packages/ziglang/lib/libc/darwin" -fno-compiler-rt -fentry=_main build/import.o tests/framework/add.tbd '-femit-bin=build/import'
        Invoke-BuildTool $zig clang -target arm64e-apple-ios17.0 -fptrauth-calls -fptrauth-returns -O2 -ffreestanding -mno-red-zone -fno-stack-protector -c tests/framework/import.c -o build/arm64e.o
        Invoke-BuildTool .venv/Scripts/python.exe tests/ld64.py
        Invoke-BuildTool .venv/Scripts/python.exe tests/taplamp.py
        Invoke-BuildTool $zig cc -target aarch64-ios -c tests/linker.s -o build/linker.o
        Invoke-BuildTool .venv/Scripts/python.exe tests/linker.py
        Invoke-BuildTool $zig c++ -std=c++20 -O2 third_party/idroid/tests/host/machotest.cpp -o build/machotest.exe
        Invoke-BuildTool ./build/machotest.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 ../core/abi/tests/commpage.cpp -o build/commpage-test.exe
        Invoke-BuildTool ./build/commpage-test.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 third_party/idroid/tests/host/sysctltest.cpp -o build/sysctltest.exe
        Invoke-BuildTool ./build/sysctltest.exe
        foreach ($unit in 'xpcwire', 'scene', 'pointer', 'boot_touch_test', 'trust_wire', 'io_digitizer', 'io_digitizer_event') {
            Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra "tests/$unit.cpp" -o "build/$unit.exe"
            Invoke-BuildTool "./build/$unit.exe"
        }
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -Ithird_party/idroid tests/trust_ports.cpp -lbcrypt -lws2_32 -lcrypt32 -o build/trust_ports.exe
        Invoke-BuildTool ./build/trust_ports.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -Isrc -Ithird_party/idroid tests/service_image_cache.cpp -lbcrypt -lws2_32 -liphlpapi -lcrypt32 -o build/service_image_cache.exe
        Invoke-BuildTool ./build/service_image_cache.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra tests/clipboard.cpp -luser32 -ladvapi32 -o build/clipboard.exe
        Invoke-BuildTool ./build/clipboard.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -Ithird_party/idroid tests/input.cpp -o build/input.exe
        Invoke-BuildTool ./build/input.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -Ithird_party/idroid tests/desktop_input.cpp -luser32 -lgdi32 -lbcrypt -lntdll -lole32 -luuid -limm32 -o build/desktop_input.exe
        Invoke-BuildTool ./build/desktop_input.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -Ithird_party/idroid tests/inbox.cpp -lntdll -lbcrypt -o build/inbox.exe
        Invoke-BuildTool ./build/inbox.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -Ithird_party/idroid tests/mutations.cpp -lntdll -lbcrypt -o build/mutations.exe
        Invoke-BuildTool ./build/mutations.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -municode -Isrc -Ithird_party/idroid tests/firmware_index.cpp -lbcrypt -o build/firmware-index.exe
        Invoke-BuildTool ./build/firmware-index.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -Ithird_party/idroid tests/volume.cpp -lntdll -o build/volume.exe
        Invoke-BuildTool ./build/volume.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -Ithird_party/idroid tests/flock.cpp -o build/test-flock.exe
        Invoke-BuildTool ./build/test-flock.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -Isrc -Ithird_party/idroid tests/native_memory.cpp -lbcrypt -lws2_32 -liphlpapi -lcrypt32 -o build/native-memory.exe
        Invoke-BuildTool ./build/native-memory.exe
        Invoke-BuildTool $zig c++ -std=c++20 -O2 -Wall -Wextra -municode -Ithird_party/idroid tests/codesign.cpp -lbcrypt -o build/codesign.exe
        Invoke-BuildTool ./build/codesign.exe build/signed-probe
        Invoke-BuildTool .venv/Scripts/python.exe tests/runtime.py
        if ($Sysroot) {
            Invoke-BuildTool .venv/Scripts/python.exe tests/network.py --sysroot $Sysroot
        } else {
            Invoke-BuildTool .venv/Scripts/python.exe tests/network.py
        }
        Invoke-BuildTool .venv/Scripts/python.exe tests/ipa.py
        if ($Test) {
            Invoke-BuildTool .venv/Scripts/python.exe tests/catalog.py
            Invoke-BuildTool .venv/Scripts/python.exe tests/ipa_icons.py
        }
        ./tests/desktop-shortcut.ps1
        Invoke-BuildTool .venv/Scripts/python.exe tests/cache.py
        if ($Sysroot) {
            Invoke-BuildTool .venv/Scripts/python.exe tests/arm64e_threads.py $Sysroot
            Invoke-BuildTool .venv/Scripts/python.exe tests/unwind.py $Sysroot
            Invoke-BuildTool .venv/Scripts/python.exe tests/file_watch.py $Sysroot
            Invoke-BuildTool .venv/Scripts/python.exe tests/frameworks.py $Sysroot
            Invoke-BuildTool .venv/Scripts/python.exe tests/persistence.py $Sysroot
            Invoke-BuildTool .venv/Scripts/python.exe tests/defaults.py $Sysroot
            Invoke-BuildTool .venv/Scripts/python.exe tests/sqlite.py $Sysroot
            Invoke-BuildTool .venv/Scripts/python.exe tests/firmware.py $Sysroot
            Invoke-BuildTool .venv/Scripts/python.exe tests/lifecycle.py $Sysroot
        }
        if ($Arm64) {
            Invoke-BuildTool .venv/Scripts/python.exe tests/arm64.py
        }
    }
    if ($Library) {
        ./tools/build-library.ps1 -Arm64:$Arm64
    }
} finally {
    Pop-Location
}
