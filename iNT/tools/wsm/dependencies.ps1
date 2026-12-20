#requires -Version 7.0
# SPDX-License-Identifier: GPL-3.0-only

function Update-Dependency([string]$Path, [string]$Old, [string]$New) {
    $content = Get-Content -Raw -LiteralPath $Path
    if (!$content.Contains($Old)) { throw "Unexpected version of $Path" }
    $content.Replace($Old, $New) | Set-Content -LiteralPath $Path -NoNewline -Encoding utf8
}

function Install-WsmSources([string]$Cache, [string]$Root, [switch]$VendorOnly) {
    $lock = Join-Path $PSScriptRoot 'sources.lock'
    $rows = Get-Content -LiteralPath $lock | Where-Object { !$VendorOnly -or !$_.StartsWith('wsm ') }
    foreach ($row in $rows) {
        $name, $repo, $commit, $digest = $row.Split(' ')
        $archive = Join-Path $Cache "$name-$commit.tar.gz"
        if (!(Test-Path -LiteralPath $archive)) {
            curl.exe -fsSL --retry 2 "https://codeload.github.com/$repo/tar.gz/$commit" -o $archive
            if ($LASTEXITCODE) { throw "Failed to download $name" }
        }
        if ((Get-FileHash -LiteralPath $archive).Hash -ne $digest) { throw "Bad checksum for $archive" }
    }
    foreach ($row in $rows) {
        $name, $repo, $commit, $digest = $row.Split(' ')
        $dest = switch ($name) {
            wsm { $Root }
            dynarmic { Join-Path $Root 'vendor/dynarmic' }
            default { Join-Path $Root "vendor/dynarmic/externals/$name" }
        }
        New-Item -ItemType Directory -Force -Path $dest | Out-Null
        tar.exe -xf (Join-Path $Cache "$name-$commit.tar.gz") -C $dest --strip-components 1
        if ($LASTEXITCODE) { throw "Failed to extract $name" }
    }
    # The WSM parent project already provides the required Boost header targets.
    Update-Dependency (Join-Path $Root 'vendor/dynarmic/CMakeLists.txt') 'find_package(Boost 1.57 REQUIRED)' `
        "if(NOT TARGET Boost::headers)`n    find_package(Boost 1.57 REQUIRED)`nendif()"
    # This build enables only A64. One entry indexes a WSM 16 KiB guest page.
    Update-Dependency (Join-Path $Root 'vendor/dynarmic/src/dynarmic/backend/x64/emit_x64_memory.h') `
        'constexpr size_t page_bits = 12;' 'constexpr size_t page_bits = 14;'
    $x64 = Join-Path $Root 'vendor/dynarmic/src/dynarmic/backend/x64'
    Update-Dependency "$x64/a64_emit_x64.h" '#include <map>' "#include <map>`n#include <set>`n#include <atomic>"
    Update-Dependency "$x64/a64_emit_x64.cpp" '__atomic_store_n(reinterpret_cast<u64*>(site_addr), head, __ATOMIC_RELEASE);' `
        'std::atomic_ref<u64>(*reinterpret_cast<u64*>(site_addr)).store(head, std::memory_order_release);'
    Update-Dependency "$x64/a64_emit_x64.cpp" '__atomic_store_n(reinterpret_cast<u64*>(reinterpret_cast<u64>(patch_location) + 2), reinterpret_cast<u64>(target_code_ptr), __ATOMIC_RELEASE);' `
        'std::atomic_ref<u64>(*reinterpret_cast<u64*>(reinterpret_cast<u64>(patch_location) + 2)).store(reinterpret_cast<u64>(target_code_ptr), std::memory_order_release);'
    # Win64 reserves four register home slots. Pass the fifth CAS argument on
    # the stack after that space and preserve 16-byte call alignment.
    Update-Dependency "$x64/a64_emit_x64_memory.cpp" 'code.mov(code.ABI_PARAM5, log2);' `
        "code.sub(rsp, 16);`n        code.mov(qword[rsp + ABI_SHADOW_SPACE], static_cast<u32>(log2));"
    Update-Dependency "$x64/a64_emit_x64_memory.cpp" 'code.CallFunction(&AtomicCASFallback);' `
        "code.CallFunction(&AtomicCASFallback);`n        code.add(rsp, 16);"
    Update-Dependency "$x64/a64_interface.cpp" '#include <ctime>' '#include <chrono>'
    foreach ($var in 't0', 't1') {
        Update-Dependency "$x64/a64_interface.cpp" "timespec $var;`n            clock_gettime(CLOCK_MONOTONIC, &$var);" `
            "const auto $var = std::chrono::steady_clock::now();"
    }
    Update-Dependency "$x64/a64_interface.cpp" '(t1.tv_sec - t0.tv_sec) * 1000000000ull + t1.tv_nsec - t0.tv_nsec' `
        'std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()'
}
