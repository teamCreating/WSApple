#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateSet('x64', 'arm64')]
    [string]$Architecture = 'x64',
    [string]$ZigPath = "$PSScriptRoot/../.venv/Lib/site-packages/ziglang/zig.exe",
    [string]$Source = "$PSScriptRoot/../.cache/unicorn-src",
    [string]$Output = "$PSScriptRoot/../build/$Architecture/unicorn.a",
    [switch]$PairedLoads = ($Architecture -eq 'x64'),
    [switch]$PairedStores = $PairedLoads,
    [switch]$ProfileSlots,
    [switch]$LookupRegion,
    [switch]$ForwardRegisters = ($Architecture -eq 'x64' -and !$PSBoundParameters.ContainsKey('Output'))
)
$ErrorActionPreference = 'Stop'
if ($LookupRegion -and ($Architecture -ne 'x64' -or !$ForwardRegisters -or
    !$PairedStores -or !$PairedLoads -or !$PSBoundParameters.ContainsKey('Output'))) {
    throw 'Use a separate x64 -Output archive with -ForwardRegisters and paired memory operations for X1.'
}
if ($ForwardRegisters -and $Architecture -ne 'x64') {
    throw 'Register forwarding requires the x64 backend.'
}
if ($ProfileSlots -and ($Architecture -ne 'x64' -or !$PSBoundParameters.ContainsKey('Output'))) {
    throw 'Use a separate x64 -Output archive for the dispatch test adapter.'
}
if ($PairedStores -and !$PairedLoads) { throw 'Paired stores require paired loads for the shared TLB span check.' }
if ($PairedLoads -and $Architecture -ne 'x64') { throw 'Paired accesses require the x64 backend' }
$zig = (Resolve-Path -LiteralPath $ZigPath).Path
$outputFile = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Output)
$revision = '8028ec436f2d9376525352dd38ed9ed6b9f6be10' # Unicorn 2.1.4
$remote = 'https://github.com/unicorn-engine/unicorn.git'
$version = & $zig version
if ($LASTEXITCODE) { throw 'Cannot determine Zig version' }
$key = "$Architecture $revision $version $((Get-FileHash -LiteralPath $PSCommandPath).Hash)"
$hotpaths = "$PSScriptRoot/unicorn/arm64-hotpaths.patch"
$key += " $((Get-FileHash -LiteralPath $hotpaths).Hash)"
$translationCost = "$PSScriptRoot/unicorn/translation-cost.patch"
$key += " $((Get-FileHash -LiteralPath $translationCost).Hash)"
$dispatchCost = "$PSScriptRoot/unicorn/dispatch-cost.patch"
$key += " $((Get-FileHash -LiteralPath $dispatchCost).Hash)"
$btypeLookup = "$PSScriptRoot/unicorn/btype-lookup.patch"
$key += " $((Get-FileHash -LiteralPath $btypeLookup).Hash)"
$pacVaLayout = "$PSScriptRoot/unicorn/pac-va-layout.patch"
$key += " $((Get-FileHash -LiteralPath $pacVaLayout).Hash)"
$authenticatedLoad = "$PSScriptRoot/unicorn/authenticated-load.patch"
$key += " $((Get-FileHash -LiteralPath $authenticatedLoad).Hash)"
$localStoreExit = "$PSScriptRoot/unicorn/local-store-exit.patch"
$key += " $((Get-FileHash -LiteralPath $localStoreExit).Hash)"
if ($Architecture -eq 'x64') {
    $localLoadExit = "$PSScriptRoot/unicorn/local-load-exit.patch"
    $key += " $((Get-FileHash -LiteralPath $localLoadExit).Hash)"
    $sharedTlb = "$PSScriptRoot/unicorn/shared-tlb.patch"
    $key += " $((Get-FileHash -LiteralPath $sharedTlb).Hash)"
    $identityTlb = "$PSScriptRoot/unicorn/identity-tlb.patch"
    $key += " $((Get-FileHash -LiteralPath $identityTlb).Hash)"
    $flatRam = "$PSScriptRoot/unicorn/flat-ram.patch"
    $key += " $((Get-FileHash -LiteralPath $flatRam).Hash)"
    $ramNeighbors = "$PSScriptRoot/unicorn/ram-neighbors.patch"
    $key += " $((Get-FileHash -LiteralPath $ramNeighbors).Hash)"
    $compareRegister = "$PSScriptRoot/unicorn/compare-register.patch"
    $key += " $((Get-FileHash -LiteralPath $compareRegister).Hash)"
    $entryPoll = "$PSScriptRoot/unicorn/x64-entry-poll.patch"
    $neonF32 = "$PSScriptRoot/unicorn/neon-f32.patch"
    $neonVector = "$PSScriptRoot/unicorn/neon-vector.patch"
    $inlineNeon = "$PSScriptRoot/unicorn/inline-neon.patch"
    $key += " $((Get-FileHash -LiteralPath $inlineNeon).Hash)"
    $vectorForward = "$PSScriptRoot/unicorn/vector-forward.patch"
    $key += " $((Get-FileHash -LiteralPath $vectorForward).Hash)"
    $key += " $((Get-FileHash -LiteralPath $neonVector).Hash)"
    $key += " $((Get-FileHash -LiteralPath $neonF32).Hash)"
    $key += " $((Get-FileHash -LiteralPath $entryPoll).Hash)"
    $revokeExec = "$PSScriptRoot/unicorn/revoke-exec.patch"
    $key += " $((Get-FileHash -LiteralPath $revokeExec).Hash)"
    $svcRegisters = "$PSScriptRoot/unicorn/svc-registers.patch"
    $key += " $((Get-FileHash -LiteralPath $svcRegisters).Hash)"
    $jitCache = "$PSScriptRoot/unicorn/x64-jit-cache.patch"
    $key += " $((Get-FileHash -LiteralPath $jitCache).Hash)"
    $pairedJumpCache = "$PSScriptRoot/unicorn/paired-jump-cache.patch"
    $key += " $((Get-FileHash -LiteralPath $pairedJumpCache).Hash)"
    if ($ProfileSlots) {
        $slotProbe = "$PSScriptRoot/../tests/dispatch-slots.patch"
        $key += " profile-slots $((Get-FileHash -LiteralPath $slotProbe).Hash)"
    }
    if ($PairedLoads) {
        $pairLoad = "$PSScriptRoot/unicorn/paired-loads.patch"
        $key += " paired-loads $((Get-FileHash -LiteralPath $pairLoad).Hash)"
    }
    if ($PairedStores) {
        $pairStore = "$PSScriptRoot/unicorn/paired-stores.patch"
        $key += " paired-stores $((Get-FileHash -LiteralPath $pairStore).Hash)"
        $vectorMemory = "$PSScriptRoot/unicorn/vector-memory.patch"
        $key += " $((Get-FileHash -LiteralPath $vectorMemory).Hash)"
        $lseRam = "$PSScriptRoot/unicorn/lse-ram.patch"
        $key += " $((Get-FileHash -LiteralPath $lseRam).Hash)"
        $stableTlb = "$PSScriptRoot/unicorn/stable-tlb.patch"
        $key += " $((Get-FileHash -LiteralPath $stableTlb).Hash)"
        $arithFlags = "$PSScriptRoot/unicorn/arithmetic-flags.patch"
        $key += " $((Get-FileHash -LiteralPath $arithFlags).Hash)"
    }
    $regions = "$PSScriptRoot/unicorn/cache-regions.patch"
    if ($LookupRegion) {
        $directory = "$PSScriptRoot/experiments/region"
        $lookup = "$directory/lookup.patch"
        $links = "$directory/links.patch"
        $writable = "$directory/writable.patch"
        $lookupFiles = 'lookup.inc','x1-x64.inc','x1-fields.inc','x1.h','x1-cache.c' | ForEach-Object { Join-Path $directory $_ }
        $key += " lookup $((Get-FileHash -LiteralPath (@($lookup, $links, $writable) + $lookupFiles)).Hash -join ' ')"
    }
    $key += " $((Get-FileHash -LiteralPath $regions).Hash)"
    $nativeBodies = "$PSScriptRoot/unicorn/native-bodies.patch"
    if ($ForwardRegisters) {
        $forward = "$PSScriptRoot/unicorn/forward-register.patch"
        $key += " forward $((Get-FileHash -LiteralPath $forward).Hash)"
        $sharedPoll = "$PSScriptRoot/unicorn/shared-poll.patch"
        $key += " $((Get-FileHash -LiteralPath $sharedPoll).Hash)"
        $indirectLink = "$PSScriptRoot/unicorn/indirect-link.patch"
        $key += " $((Get-FileHash -LiteralPath $indirectLink).Hash)"
        $conditionalLink = "$PSScriptRoot/unicorn/conditional-link.patch"
        $key += " $((Get-FileHash -LiteralPath $conditionalLink).Hash)"
        if ($PairedStores) {
            $ramLoop = "$PSScriptRoot/unicorn/ram-loop.patch"
            $key += " $((Get-FileHash -LiteralPath $ramLoop).Hash)"
        }
    }
    $nativeInclude = "$PSScriptRoot/unicorn/native-bodies.inc"
    $key += " $((Get-FileHash -LiteralPath $nativeBodies).Hash) $((Get-FileHash -LiteralPath $nativeInclude).Hash)"
    $simd = "$PSScriptRoot/unicorn/pauth-ssse3.h"
    $key += " $((Get-FileHash -LiteralPath $simd).Hash)"
}
if ($Architecture -eq 'arm64') {
    $tbMatch = "$PSScriptRoot/unicorn/tb-match.patch"
    $key += " $((Get-FileHash -LiteralPath $tbMatch).Hash)"
    $patch = "$PSScriptRoot/unicorn/veh-arm64.patch"
    $callback = "$PSScriptRoot/unicorn/veh-arm64.S"
    $key += " $((Get-FileHash $patch).Hash) $((Get-FileHash $callback).Hash)"
}
$stamp = "$outputFile.sha256"
$dest = New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outputFile)
$licenses = 'COPYING', 'COPYING_GLIB', 'COPYING.LGPL2'
function Get-UnicornSignature {
    $headers = @(Get-ChildItem -LiteralPath "$dest/include/unicorn" -Filter '*.h' -File -ErrorAction SilentlyContinue | Sort-Object Name)
    if (!$headers) { return '' }
    $files = @($outputFile) + @($licenses | ForEach-Object { "$dest/$_" }) + @($headers.FullName)
    $parts = foreach ($file in $files) {
        if (!(Test-Path -LiteralPath $file -PathType Leaf)) { return '' }
        "$(Split-Path -Leaf $file) $((Get-FileHash -LiteralPath $file).Hash)"
    }
    "$key $($parts -join ' ')"
}
if ((Test-Path -LiteralPath $outputFile -PathType Leaf) -and (Test-Path -LiteralPath $stamp -PathType Leaf)) {
    $signature = Get-UnicornSignature
    if ($signature -and (Get-Content -LiteralPath $stamp -Raw).Trim() -eq $signature) {
        Write-Output "Using cached Unicorn for Windows $Architecture"
        return
    }
}
if (!(Test-Path -LiteralPath "$Source/.git")) {
    git init -q $Source
    if ($LASTEXITCODE) { throw 'Could not initialize Unicorn source cache' }
}
$repo = (Resolve-Path -LiteralPath $Source).Path
git -C $repo cat-file -e "$revision^{commit}" 2>$null
if ($LASTEXITCODE) {
    git -C $repo fetch -q --depth=1 $remote $revision
    if ($LASTEXITCODE) { throw 'Could not fetch Unicorn 2.1.4' }
    git -C $repo update-ref refs/iuwp/unicorn $revision
    if ($LASTEXITCODE) { throw 'Could not retain Unicorn 2.1.4' }
}
if ((git -C $repo rev-parse --verify "$revision^{commit}") -ne $revision) {
    throw 'Invalid Unicorn revision'
}

$stage = (New-Item -ItemType Directory -Path "$dest/unicorn-$([guid]::NewGuid())").FullName
$oldIndex = $env:GIT_INDEX_FILE
try {
    # Read only the pinned C inputs, including in a sparse developer checkout.
    $env:GIT_INDEX_FILE = "$stage/index"
    git -C $repo -c core.sparseCheckout=false read-tree $revision
    if ($LASTEXITCODE) { throw 'Cannot read Unicorn tree' }
    # Both hosts use the same ARM64 helpers and software TLB. Keep the
    # checkout pristine and apply changes only to the temporary index.
    (Get-Content -LiteralPath $hotpaths -Raw).Replace("`r`n", "`n") |
        git -C $repo apply --cached --whitespace=error -
    if ($LASTEXITCODE) { throw 'Cannot adapt Unicorn ARM64 memory lookup and PAC helpers' }
    (Get-Content -LiteralPath $translationCost -Raw).Replace("`r`n", "`n") |
        git -C $repo apply --cached --whitespace=error -
    if ($LASTEXITCODE) { throw 'Cannot instrument Unicorn translation cost' }
    (Get-Content -LiteralPath $dispatchCost -Raw).Replace("`r`n", "`n") |
        git -C $repo apply --cached --whitespace=error -
    if ($LASTEXITCODE) { throw 'Cannot instrument Unicorn block dispatch' }
    (Get-Content -LiteralPath $btypeLookup -Raw).Replace("`r`n", "`n") |
        git -C $repo apply --cached --whitespace=error -
    if ($LASTEXITCODE) { throw 'Cannot reuse Unicorn A64 branch-type flags' }
    # Keep short-circuit key checks on x64. Combining all the differences
    # forces register spills when both jump-cache slots share a refill key.
    if ($Architecture -eq 'arm64') {
        (Get-Content -LiteralPath $tbMatch -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot adapt Unicorn jump cache comparison' }
    }
    (Get-Content -LiteralPath $pacVaLayout -Raw).Replace("`r`n", "`n") |
        git -C $repo apply --cached --whitespace=error -
    if ($LASTEXITCODE) { throw 'Cannot reuse Unicorn A64 layout for pointer authentication' }
    (Get-Content -LiteralPath $authenticatedLoad -Raw).Replace("`r`n", "`n") |
        git -C $repo apply --cached --whitespace=error -
    if ($LASTEXITCODE) { throw 'Cannot apply the LDRAA/LDRAB operand fix' }
    (Get-Content -LiteralPath $localStoreExit -Raw).Replace("`r`n", "`n") |
        git -C $repo apply --cached --whitespace=error -
    if ($LASTEXITCODE) { throw 'Cannot adapt Unicorn local store exit check' }
    if ($Architecture -eq 'x64') {
        (Get-Content -LiteralPath $ramNeighbors -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot index Unicorn RAM offsets' }
        (Get-Content -LiteralPath $localLoadExit -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot adapt Unicorn local load exit check' }
        (Get-Content -LiteralPath $sharedTlb -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot adapt Unicorn shared-cache TLB sizing' }
        (Get-Content -LiteralPath $identityTlb -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot adapt Unicorn identity RAM invalidation' }
        (Get-Content -LiteralPath $flatRam -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot build sorted iOS RAM views' }
        (Get-Content -LiteralPath $compareRegister -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot adapt Unicorn A64 register comparisons' }
        (Get-Content -LiteralPath $entryPoll -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot emit Unicorn x64 block entry polls' }
        (Get-Content -LiteralPath $neonF32 -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot lower ARM64 vector floating-point arithmetic' }
        (Get-Content -LiteralPath $neonVector -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot lower ARM64 vector comparisons, table lookups, FMA and Q accesses' }
        (Get-Content -LiteralPath $revokeExec -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot invalidate translated code on execute permission removal' }
        (Get-Content -LiteralPath $svcRegisters -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot add the A64 SVC register snapshot' }
        (Get-Content -LiteralPath $pairedJumpCache -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot pair the x64 A64 jump cache slots' }
        if ($ProfileSlots) {
            (Get-Content -LiteralPath $slotProbe -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --directory=qemu/accel/tcg --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot instrument x64 dispatch slots' }
        }
        if ($PairedLoads) {
            (Get-Content -LiteralPath $pairLoad -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot install the x64 A64 load-pair experiment' }
        }
        if ($PairedStores) {
            (Get-Content -LiteralPath $pairStore -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot install the x64 A64 store-pair experiment' }
        }
        (Get-Content -LiteralPath $regions -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot partition the x64 translation cache' }
        (Get-Content -LiteralPath $nativeBodies -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot apply x64 native body reuse' }
        Copy-Item -LiteralPath $nativeInclude -Destination $stage
        (Get-Content -LiteralPath $jitCache -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot configure x64 daemon translation storage' }
        if ($ForwardRegisters) {
            (Get-Content -LiteralPath $forward -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot apply x64 register forwarding' }
            (Get-Content -LiteralPath $sharedPoll -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot share x64 block poll callbacks' }
        }
        if ($PairedStores) {
            (Get-Content -LiteralPath $vectorMemory -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot lower contiguous A64 vector transfers' }
            (Get-Content -LiteralPath $lseRam -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot lower aligned A64 read-modify-write operations' }
            (Get-Content -LiteralPath $stableTlb -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot specialize busy x64 TLB lookups' }
            (Get-Content -LiteralPath $arithFlags -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot lower ARM64 carry and overflow flags' }
        }
        (Get-Content -LiteralPath $inlineNeon -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot inline x64 NEON widening and extraction' }
        (Get-Content -LiteralPath $vectorForward -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot forward A64 vector results' }
        if ($ForwardRegisters -and $PairedStores) {
            (Get-Content -LiteralPath $ramLoop -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot coalesce ARM64 RAM loops' }
        }
        if ($ForwardRegisters) {
            (Get-Content -LiteralPath $indirectLink -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot guard recurring ARM64 branch destinations' }
            (Get-Content -LiteralPath $conditionalLink -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot link A64 conditional branches directly' }
        }
        if ($LookupRegion) {
            (Get-Content -LiteralPath $lookup -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot apply the X1 lookup region compiler' }
            (Get-Content -LiteralPath $links -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot apply the X1 indirect branch links' }
            (Get-Content -LiteralPath $writable -Raw).Replace("`r`n", "`n") |
                git -C $repo apply --cached --whitespace=error -
            if ($LASTEXITCODE) { throw 'Cannot specialize X1 writable identity pages' }
            Copy-Item -LiteralPath $lookupFiles -Destination $stage
            $digest = [Security.Cryptography.SHA256]::HashData([Text.Encoding]::UTF8.GetBytes($key))
            '#define X1_VERSION "' + [Convert]::ToHexString($digest) + '"' |
                Set-Content -LiteralPath "$stage/x1-version.h" -Encoding ascii
        }
    }
    if ($Architecture -eq 'arm64') {
        # Only modify the temporary index. Upstream emits x86 instructions
        # for both Windows hosts, including _WIN64 on ARM64.
        (Get-Content -LiteralPath $patch -Raw).Replace("`r`n", "`n") |
            git -C $repo apply --cached --whitespace=error -
        if ($LASTEXITCODE) { throw 'Cannot adapt Unicorn ARM64 Windows callback' }
    }
    $files = git -C $repo ls-tree -r --name-only $revision -- CMakeLists.txt uc.c list.c include glib_compat qemu msvc/aarch64-softmmu |
        Where-Object { $_ -match '(\.[ch]$|CMakeLists\.txt$)' }
    if ($LASTEXITCODE -or !$files) { throw 'Cannot list Unicorn inputs' }
    git -C $repo -c core.sparseCheckout=false -c core.autocrlf=false checkout-index "--prefix=$stage/" --ignore-skip-worktree-bits -- @files @licenses
    if ($LASTEXITCODE) { throw 'Could not extract Unicorn inputs' }
    # Same AArch64 guest, different host code generators. Let TCG detect
    # optional x86 extensions with CPUID and XGETBV at run time.
    if ($Architecture -eq 'x64') {
        Copy-Item -LiteralPath $simd -Destination $stage
        $target = 'x86_64-windows-gnu'
        $backend = 'i386'
        $config = "#define HOST_I386 1`n#define CONFIG_CPUID_H 1"
    } else {
        $target = 'aarch64-windows-gnu'
        $backend = 'aarch64'
        $config = '#define HOST_AARCH64 1'
    }
    @"
$config
#define CONFIG_WIN32 1
#define CONFIG_TCG 1
#define CONFIG_INT128 1
#define CONFIG_ATOMIC64 1
#define CONFIG_PLUGIN 1
"@ | Set-Content -LiteralPath "$stage/config-host.h" -Encoding ascii
    $cmake = Get-Content -LiteralPath "$stage/CMakeLists.txt" -Raw
    function Get-UnicornSources([string]$group) {
        $body = ($cmake -split [regex]::Escape($group), 2)[1].Split(')')[0]
        $matches = [regex]::Matches($body, '(?m)^    (\S+\.c)\r?$')
        if (!$matches.Count) { throw "Missing Unicorn sources in $group" }
        foreach ($match in $matches) { $match.Groups[1].Value }
    }
    $arch = @(Get-UnicornSources 'set(UNICORN_ARCH_COMMON') + @(Get-UnicornSources 'add_library(aarch64-softmmu STATIC')
    # Compile the two ARM helpers together so the optimizer can inline the
    # original address-regime and control-register checks in PAC operations.
    $arch = $arch -ne 'qemu/target/arm/pauth_helper.c'
    Add-Content -LiteralPath "$stage/qemu/target/arm/helper.c" -Value '#include "pauth_helper.c"' -Encoding ascii
    if ($Architecture -eq 'x64') {
        # The decoder emits many small IR operations per guest instruction.
        # Inline these builders while still producing an ordinary COFF library.
        $arch = $arch -ne 'qemu/tcg/tcg-op.c'
        Add-Content -LiteralPath "$stage/qemu/target/arm/translate-a64.c" -Value '#include "tcg/tcg-op.c"' -Encoding ascii
    }
    $units = $arch + @(Get-UnicornSources 'set(UNICORN_SRCS') + @(Get-UnicornSources 'set(UNICORN_COMMON_SRCS')
    # MinGW uses pthreads for QemuThread and VirtualAlloc for memory.
    $units += 'qemu/util/oslib-win32.c', 'qemu/util/qemu-thread-posix.c'
    if ($LookupRegion) { $units += 'x1-cache.c' }
    $flags = @('cc', '-target', $target, '-fno-strict-aliasing', '-fwrapv', '-w', '-DNDEBUG', '-DWIN32_LEAN_AND_MEAN',
               '-DUNICORN_HAS_ARM64', "-I$stage", "-I$stage/glib_compat", "-I$stage/qemu",
               "-I$stage/qemu/include", "-I$stage/include", "-I$stage/qemu/tcg", "-I$stage/qemu/tcg/$backend")
    if ($Architecture -eq 'x64') {
        $flags += '-O3', '-mcx16'
        if ($PairedLoads) { $flags += '-DIUWP_PAIR_LOAD' }
        if ($PairedStores) { $flags += '-DIUWP_PAIR_STORE' }
    } else {
        $flags += '-O2'
        # Zig's Windows ARM64 runtime does not supply Clang's cache flush helper.
        @'
#include <windows.h>
#include <stdlib.h>
void flush_generated_code(char *, char *) __asm__("__clear_cache");
void flush_generated_code(char *start, char *end) {
    if (!FlushInstructionCache(GetCurrentProcess(), start, (SIZE_T)(end - start)))
        abort();
}
'@ | Set-Content -LiteralPath "$stage/cache-win32.c" -Encoding ascii
        $units += 'cache-win32.c'
    }
    $objects = $units | ForEach-Object -Parallel {
        $work = $using:stage
        $opts = $using:flags
        if ($_ -in $using:arch) {
            $opts += '-DNEED_CPU_H', '-include', 'aarch64.h', "-I$work/msvc/aarch64-softmmu", "-I$work/qemu/target/arm"
        }
        # Keep address-mode checks local to the hot ARM helpers. Limit the
        # larger inlining budget to the translation unit measured on x64.
        if ($_ -eq 'qemu/target/arm/helper.c' -and $using:Architecture -eq 'x64') {
            $opts += '-mllvm', '-inline-threshold=2800'
        }
        $object = "$work/$($_.Replace('/', '_')).o"
        & $using:zig @opts -c "$work/$_" -o $object
        if ($LASTEXITCODE) { throw "Cannot compile Unicorn file $_" }
        $object
    } -ThrottleLimit 4
    if ($objects.Count -ne $units.Count) { throw 'Incomplete Unicorn build' }
    if ($Architecture -eq 'arm64') {
        & $zig cc -target $target -c $callback -o "$stage/veh-arm64.o"
        if ($LASTEXITCODE) { throw 'Cannot assemble Unicorn ARM64 Windows callback' }
        $objects += "$stage/veh-arm64.o"
    }
    & $zig ar rcs "$stage/unicorn.a" @objects
    if ($LASTEXITCODE) { throw 'Cannot archive Unicorn objects' }
    # An active compiler may map an existing header on Windows. Preserve
    # byte-identical headers, and publish the archive only after its inputs.
    $headerDir = New-Item -ItemType Directory -Force "$dest/include/unicorn"
    foreach ($header in Get-ChildItem -LiteralPath "$stage/include/unicorn" -Filter '*.h' -File) {
        $installed = Join-Path $headerDir.FullName $header.Name
        if ((Test-Path -LiteralPath $installed -PathType Leaf) -and
            (Get-FileHash -LiteralPath $header.FullName).Hash -eq (Get-FileHash -LiteralPath $installed).Hash) {
            continue
        }
        Copy-Item -LiteralPath $header.FullName -Destination $installed -Force
    }
    foreach ($name in $licenses) { Copy-Item -LiteralPath "$stage/$name" -Destination $dest -Force }
    Move-Item -LiteralPath "$stage/unicorn.a" -Destination $outputFile -Force
    Get-UnicornSignature | Set-Content -LiteralPath $stamp -Encoding ascii
} finally {
    $env:GIT_INDEX_FILE = $oldIndex
    if ((Split-Path -Parent $stage) -eq $dest.FullName -and (Split-Path -Leaf $stage) -match '^unicorn-[0-9a-f-]{36}$') {
        Remove-Item -LiteralPath $stage -Recurse -Force
    }
}
