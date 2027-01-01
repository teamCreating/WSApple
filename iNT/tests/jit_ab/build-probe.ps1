#requires -Version 7.0
# Disposable, metrics-only build. Never patch the checked-out engine or a shipping archive.
param(
 [Parameter(Mandatory)][string]$Tree,
 [Parameter(Mandatory)][string]$Output,
 [Parameter(Mandatory)][string]$Zig,
 [Parameter(Mandatory)][string]$Source,
 [Parameter(Mandatory)][ValidateSet(0,1,2,4)][int]$Variant
)
$ErrorActionPreference='Stop'
$PSNativeCommandUseErrorActionPreference=$true
$Tree=(Resolve-Path $Tree).Path
$Zig=(Resolve-Path $Zig).Path
$Source=(Resolve-Path $Source).Path
$out=(New-Item -ItemType Directory $Output -Force).FullName
$tools=(New-Item -ItemType Directory "$out/tools" -Force).FullName
Copy-Item -LiteralPath "$Tree/iNT/tools/build-unicorn.ps1","$Tree/iNT/tools/unicorn" -Destination $tools -Recurse -Force
function Set-ProbeFragment([string]$body, [string]$old, [string]$new) {
    if ($body.Split($old,[StringSplitOptions]::None).Count -ne 2) { throw "Unexpected match count for $old" }
    return $body.Replace($old,$new)
}
# Only this private build links to the paired host-side probe. The fourth word
# following the three stock timing counters points to the per-engine probe.
$path="$tools/unicorn/translation-cost.patch"
$patch=(Get-Content $path -Raw).Replace("`r`n","`n")
$patch=Set-ProbeFragment $patch '@@ -1856,7 +1875,9 @@' '@@ -1856,7 +1875,14 @@'
$record=@"
     tcg_tb_insert(tcg_ctx, tb);
+    iuwp_end_translation(cpu->uc, false);
+    if (cpu->uc->iuwp_translation_stats) {
+        extern void jit_ab_record(uint64_t *, uint64_t, uint32_t, uint32_t, uint32_t, uint32_t, uint64_t, uint64_t);
+        jit_ab_record(cpu->uc->iuwp_translation_stats, tb->pc, tb->flags, tb->cflags, tb->size,
+                      gen_code_size, tcg_ctx->region.recycled, tcg_ctx->tb_ctx.tb_flush_count);
+    }
"@
$patch=Set-ProbeFragment $patch "     tcg_tb_insert(tcg_ctx, tb);`n+    iuwp_end_translation(cpu->uc, false);" $record.Replace("`r`n","`n")
Set-Content -LiteralPath $path -Value $patch -NoNewline -Encoding utf8NoBOM
$flags=@{}
if ($Variant -eq 1) { $flags.HotRegions=$true }
& "$tools/build-unicorn.ps1" -ZigPath $Zig -Source $Source -Output "$out/unicorn.a" @flags
$body=(Get-Content "$Tree/engines/ios/unicorn.cpp" -Raw).Replace("`r`n","`n")
$body=Set-ProbeFragment $body 'uint64_t translation[3]{};' 'uint64_t translation[4]{};'
$body=Set-ProbeFragment $body '    uc_engine* uc;' "    BootProbe probe;`n    uc_engine* uc;"
$body=Set-ProbeFragment $body '    ~Engine() override {' "    ~Engine() override {`n        probe.finish();"
$extra=switch ($Variant) { 2 {'peerStats'} 4 {'invalidationStats'} default {'nullptr'} }
$anchor='        if (timed) iuwp_translation_stats(uc, cpuTiming.translation);'
$body=Set-ProbeFragment $body $anchor ("        if (timed) probe.attach(uc, cpuTiming.translation, nativeStats, $extra, paths.systemPid);`n"+$anchor)
$body=Set-ProbeFragment $body 'extern "C" void iuwp_dispatch_stats(uc_engine*, uint64_t[15]);' ('extern "C" void iuwp_dispatch_stats(uc_engine*, uint64_t[15]);'+"`n"+'#include "probe.hpp"')
Set-Content "$out/engine-ab.cpp" -Value $body -Encoding utf8NoBOM
Copy-Item "$PSScriptRoot/probe.hpp" $out -Force
$opts=@("-DJIT_HEAT=$([int]($Variant -eq 1))","-DJIT_PEERS=$([int]($Variant -eq 2))","-DJIT_RANGES=$([int]($Variant -eq 4))")
Push-Location "$Tree/iNT"
try {
    & $Zig c++ -target x86_64-windows-gnu -std=c++20 -O2 -Wall -Wextra -municode -Ithird_party/idroid "-I$out/include" -Isrc -I../engines/ios @opts src/main.cpp src/windows/desktop.cpp "$out/engine-ab.cpp" "$out/unicorn.a" -luser32 -lgdi32 -lbcrypt -lntdll -lole32 -luuid -limm32 -lws2_32 -liphlpapi -lcrypt32 -lwinmm -o "$out/iuwp.exe"
} finally { Pop-Location }
Get-FileHash "$out/iuwp.exe", "$out/unicorn.a" | Format-Table Hash,Path
