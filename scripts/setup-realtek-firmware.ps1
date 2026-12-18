param(
    [string]$DestinationDirectory = (Join-Path (Split-Path $PSScriptRoot -Parent) 'data\firmware')
)

$ErrorActionPreference = 'Stop'

# Pinned linux-firmware tag and SHA256 hashes (matching BTstack Realtek RTL8761BU loader expectations; no .bin suffix).
$sourceBase = 'https://kernel.googlesource.com/pub/scm/linux/kernel/git/firmware/linux-firmware/+/refs/tags/20260221/'
$files = @(
    @{ Source = 'rtl_bt/rtl8761bu_fw.bin'; Name = 'rtl8761bu_fw'; Hash = '1D7A9597349AD89344FA16C1913D3E39E9A12E966E417CA16871BC79BBE59EDB' },
    @{ Source = 'rtl_bt/rtl8761bu_config.bin'; Name = 'rtl8761bu_config'; Hash = '6C28A3F07C6A30ED208C4B64862A23F02B7D93543EA980EDD24DF16BAB45095F' },
    @{ Source = 'LICENCE.rtlwifi_firmware.txt'; Name = 'LICENCE.rtlwifi_firmware.txt'; Hash = 'A61351665B4F264F6C631364F85B907D8F8F41F8B369533EF4021765F9F3B62E' }
)

try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
    New-Item -ItemType Directory -Path $DestinationDirectory -Force | Out-Null
    $DestinationDirectory = (Resolve-Path -LiteralPath $DestinationDirectory).Path

    foreach ($file in $files) {
        $targetPath = Join-Path $DestinationDirectory $file.Name
        if ((Test-Path -LiteralPath $targetPath -PathType Leaf) -and
            (Get-FileHash -LiteralPath $targetPath -Algorithm SHA256).Hash -eq $file.Hash) {
            Write-Host "Verified cached Realtek dependency: $($file.Name)"
            continue
        }

        Write-Host "Downloading Realtek dependency: $($file.Name)"
        $response = Invoke-WebRequest -UseBasicParsing -Uri ($sourceBase + $file.Source + '?format=TEXT') -TimeoutSec 30
        $encoded = $response.Content
        if ($encoded -is [byte[]]) {
            $encoded = [Text.Encoding]::ASCII.GetString($encoded)
        }
        $bytes = [Convert]::FromBase64String($encoded)
        $stagingPath = Join-Path $DestinationDirectory ($file.Name + '.' + [Guid]::NewGuid().ToString('N') + '.download')
        try {
            [IO.File]::WriteAllBytes($stagingPath, $bytes)
            if ((Get-FileHash -LiteralPath $stagingPath -Algorithm SHA256).Hash -ne $file.Hash) {
                throw "SHA256 mismatch for $($file.Name)."
            }
            Move-Item -LiteralPath $stagingPath -Destination $targetPath -Force
        }
        finally {
            if (Test-Path -LiteralPath $stagingPath) {
                Remove-Item -LiteralPath $stagingPath -Force
            }
        }
    }
    Write-Host "Realtek firmware is ready: $DestinationDirectory"
}
catch {
    Write-Error "Failed to prepare Realtek firmware: $($_.Exception.Message)" -ErrorAction Continue
    exit 1
}
