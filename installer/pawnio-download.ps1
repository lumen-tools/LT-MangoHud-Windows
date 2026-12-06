# Downloads the official PawnIO setup (https://github.com/namazso/PawnIO.Setup)
# and checks its digital signature. Exit codes: 0 ok, 1 download failed,
# 2 signature not valid.
param([string]$Out)
$ErrorActionPreference = 'Stop'
$url = 'https://github.com/namazso/PawnIO.Setup/releases/latest/download/PawnIO_setup.exe'
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    $ProgressPreference = 'SilentlyContinue'
    Invoke-WebRequest -Uri $url -OutFile $Out -UseBasicParsing
} catch {
    Write-Output "Download failed: $($_.Exception.Message)"
    exit 1
}
$sig = Get-AuthenticodeSignature -FilePath $Out
if ($sig.Status -ne 'Valid') {
    Write-Output "Signature not valid: $($sig.Status)"
    Remove-Item -Force $Out -ErrorAction SilentlyContinue
    exit 2
}
Write-Output "Signed by: $($sig.SignerCertificate.Subject)"
exit 0
