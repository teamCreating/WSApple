#requires -Version 7.4
param([Parameter(Mandatory)][string]$Directory, [string]$Thumbprint)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$package = @(Get-ChildItem $Directory -Filter 'WSUAP-*.msix')
if ($package.Count -ne 1) { throw 'Expected one MSIX' }
$tool = (Get-ChildItem "${env:ProgramFiles(x86)}/Windows Kits/10/bin/*/x64/signtool.exe" |
    Sort-Object { [version]$_.Directory.Parent.Name } | Select-Object -Last 1).FullName
$imported = $false
try {
    if (!$Thumbprint) {
        $cert = [Security.Cryptography.X509Certificates.X509Certificate2]::new(
            [Convert]::FromBase64String($env:WSUAP_PFX_BASE64), $env:WSUAP_PFX_PASSWORD.Trim(),
            [Security.Cryptography.X509Certificates.X509KeyStorageFlags]::PersistKeySet)
        $env:WSUAP_PFX_BASE64 = $env:WSUAP_PFX_PASSWORD = $null
        if (Test-Path "Cert:/CurrentUser/My/$($cert.Thumbprint)") {
            throw 'Certificate already installed. Use -Thumbprint for local signing.'
        }
        $store = [Security.Cryptography.X509Certificates.X509Store]::new('My','CurrentUser')
        $store.Open('ReadWrite')
        try {
            $store.Add($cert)
            $imported = $true
        } finally {
            $store.Close()
        }
    } else {
        $cert = Get-Item "Cert:/CurrentUser/My/$Thumbprint"
    }
    & $tool sign /fd SHA256 /sha1 $cert.Thumbprint $package[0].FullName
    $archive = [IO.Compression.ZipFile]::OpenRead($package[0].FullName)
    try {
        $stream = $archive.GetEntry('AppxSignature.p7x').Open()
        $buffer = [IO.MemoryStream]::new()
        $stream.CopyTo($buffer)
        $cms = [Security.Cryptography.Pkcs.SignedCms]::new()
        # AppX prefixes the PKCS#7 signature with four bytes ("PKCX").
        $cms.Decode($buffer.ToArray()[4..($buffer.Length - 1)])
        $cms.CheckSignature($true)
        if ($cms.SignerInfos[0].Certificate.Thumbprint -ne $cert.Thumbprint) { throw 'Publisher mismatch' }
    } finally {
        $archive.Dispose()
    }
    [IO.File]::WriteAllBytes("$Directory/WSUAP-Publisher.cer",$cert.RawData)
    Get-ChildItem $Directory -File -Filter 'WSUAP-*' | Sort-Object Name | ForEach-Object {
        "$((Get-FileHash $_.FullName).Hash.ToLowerInvariant())  $($_.Name)"
    } | Set-Content "$Directory/SHA256SUMS.txt" -Encoding ascii
} finally {
    if ($imported -and $cert) { Remove-Item -LiteralPath "Cert:/CurrentUser/My/$($cert.Thumbprint)" -DeleteKey }
}
