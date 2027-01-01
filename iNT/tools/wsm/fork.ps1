#requires -Version 7.0
# SPDX-License-Identifier: GPL-3.0-only

# teamCreating/wsm b054a4d, vendor/dynarmic. Its external gitlinks match
# tools/wsm/sources.lock. The fork includes the Windows and 16 KiB fixes.
function Initialize-WsmFork([string]$SourceDirectory, [string]$CacheDirectory) {
    $row = 'dynarmic yushu789/dynarmic f73198472ce627e58ede463caaacba3558f4741c DE8ADF311BC1FF6F2A8448A36FA88EED78A57A1D2CFF325B70854616987681DF'
    $lock = Join-Path $PSScriptRoot '../../../tools/wsm/sources.lock'
    $revision = $row + ' ' + (Get-FileHash -LiteralPath $lock).Hash
    $vendor = "$SourceDirectory/vendor/dynarmic"
    $stamp = "$vendor/.prepared"
    if (Test-Path -LiteralPath $stamp) {
        if ((Get-Content -LiteralPath $stamp) -ne $revision) { throw "Move stale $vendor before rebuilding." }
        return
    }
    if (Test-Path -LiteralPath $vendor) { throw "Move unverified $vendor before rebuilding." }
    New-Item -ItemType Directory -Force -Path $CacheDirectory | Out-Null
    $rows = @($row) + @(Get-Content -LiteralPath $lock | Where-Object { !$_.StartsWith('dynarmic ') })
    foreach ($source in $rows) {
        $name = $source.Split(' ')[0]
        $archive = Get-WsmSourceArchive $source $CacheDirectory
        $dest = if ($name -eq 'dynarmic') { $vendor } else { "$vendor/externals/$name" }
        New-Item -ItemType Directory -Force $dest | Out-Null
        Invoke-ProbeTool tar.exe -xf $archive -C $dest --strip-components 1
    }
    Set-Content -LiteralPath $stamp -Value $revision
}

# Add the fork callback to the probe's private copies only. The context
# belongs to one guest and remains valid until probe_destroy returns.
function Enable-WsmJitAuth([string]$Wrapper, [string]$Cpu) {
    $cpp = Split-Path -Parent $Wrapper
    Update-Dependency "$cpp/wsm_dynarmic.h" 'void* user_data;' @'
void* user_data;
    void* auth_context;
    uint8_t (*pointer_auth)(void*, uint64_t, uint64_t, uint32_t, uint64_t*);
'@
    Update-Dependency "$cpp/../src/lib.rs" 'pub user_data: *mut c_void,' @'
pub user_data: *mut c_void,
    pub(crate) auth: crate::JitAuth,
'@
    Update-Dependency $Cpu 'interpret_threshold: usize,' @'
interpret_threshold: usize,
        auth: crate::JitAuth,
'@
    Update-Dependency $Cpu 'user_data: bridge_ptr,' "user_data: bridge_ptr,`n                auth,"
    Update-Dependency $Wrapper 'void ExceptionRaised(' @'
bool PointerAuth(uint64_t value, uint64_t modifier, Dynarmic::A64::PointerAuthOperation op,
                     uint64_t& out) override {
        return cb_.pointer_auth && cb_.pointer_auth(cb_.auth_context, value, modifier,
                                                    static_cast<uint32_t>(op), &out);
    }
    void ExceptionRaised(
'@
    Update-Dependency $Wrapper 'uc.enable_cycle_counting = true;' @'
uc.enable_cycle_counting = true;
    uc.enable_pointer_authentication = config->callbacks.pointer_auth != nullptr;
'@
}
