# Install or update Breath of Fire III Enhanced on Windows x64.
#
#   powershell -ExecutionPolicy Bypass -File install.ps1
#   powershell -ExecutionPolicy Bypass -File install.ps1 v0.6.4
#   powershell -ExecutionPolicy Bypass -File install.ps1 -Rollback
#   irm https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.ps1 | iex
#
# Downloads the windows-x64 release archive, unpacks it into INSTALL_DIR and overwrites the
# existing files, so re-running always updates the binaries in place. No game data is downloaded;
# bring your own US disc.
param([string]$Tag = "", [switch]$Rollback)

$ErrorActionPreference = "Stop"

$Repo = if ($env:ENHANCED_REPO) { $env:ENHANCED_REPO } else { "raulcorreia7/bof3-enhanced" }
$InstallDir = if ($env:INSTALL_DIR) { $env:INSTALL_DIR } else { Join-Path $env:LOCALAPPDATA "bof3-enhanced" }
$BackupDir = "$InstallDir.previous"
$Target = "windows-x64"

if ($Rollback) {
    if (-not (Test-Path $BackupDir)) { throw "No previous install to restore at $BackupDir" }
    $TempDir = "$InstallDir.rollback-tmp"
    if (Test-Path $TempDir) { Remove-Item -Path $TempDir -Recurse -Force }
    if (Test-Path $InstallDir) { Move-Item -Path $InstallDir -Destination $TempDir }
    Move-Item -Path $BackupDir -Destination $InstallDir
    Remove-Item -Path $TempDir -Recurse -Force -ErrorAction SilentlyContinue
    Write-Host "Restored the previous install in $InstallDir"
    exit 0
}

$Api = if ($Tag) {
    "https://api.github.com/repos/$Repo/releases/tags/$Tag"
} else {
    "https://api.github.com/repos/$Repo/releases/latest"
}
$Release = Invoke-RestMethod -Uri $Api -Headers @{ "User-Agent" = "bof3-installer"; "Accept" = "application/vnd.github+json" }
$ReleaseTag = [string]$Release.tag_name
if ($ReleaseTag -notmatch '^v[0-9]+\.[0-9]+\.[0-9]+(-[A-Za-z0-9.-]+)?$') {
    throw "Invalid release tag '$ReleaseTag'"
}
$Asset = $Release.assets | Where-Object { $_.name -like "*-$Target.zip" } | Select-Object -First 1
if (-not $Asset) {
    throw "No $Target archive in the $Repo release $($Release.tag_name)"
}
$SumsAsset = $Release.assets | Where-Object { $_.name -match '^SHA256SUMS(\.txt)?$' } | Select-Object -First 1
if (-not $SumsAsset) {
    throw "No SHA256SUMS asset in the $Repo release $($Release.tag_name)"
}
Write-Host "Installing $Repo $($Release.tag_name) $Target into $InstallDir"

$Work = Join-Path ([System.IO.Path]::GetTempPath()) ("bof3-install-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $Work | Out-Null
try {
    $Zip = Join-Path $Work "package.zip"
    Invoke-WebRequest -Uri $Asset.browser_download_url -OutFile $Zip -UseBasicParsing
    $SumsFile = Join-Path $Work "SHA256SUMS.txt"
    Invoke-WebRequest -Uri $SumsAsset.browser_download_url -OutFile $SumsFile -UseBasicParsing
    $Expected = $null
    foreach ($Line in Get-Content -Path $SumsFile) {
        $Parts = $Line -split '\s+', 2
        if ($Parts.Count -eq 2 -and $Parts[1].TrimStart('*') -eq $Asset.name) {
            $Expected = $Parts[0].ToUpperInvariant()
            break
        }
    }
    if (-not $Expected) {
        throw "SHA256SUMS has no entry for $($Asset.name)"
    }
    $Actual = (Get-FileHash -Path $Zip -Algorithm SHA256).Hash
    if ($Actual -ne $Expected) {
        throw "Checksum mismatch for $($Asset.name)"
    }
    Write-Host "Checksum OK ($Expected)"
    if (Get-Command gh -ErrorAction SilentlyContinue) {
        & gh auth status *> $null
        if ($LASTEXITCODE -eq 0) {
            & gh attestation verify $Zip -R $Repo --signer-workflow "$Repo/.github/workflows/release.yml" --source-ref "refs/tags/$ReleaseTag" *> $null
            if ($LASTEXITCODE -ne 0) {
                throw "Release attestation verification failed"
            }
            Write-Host "Provenance OK (gh attestation verify)"
        }
    }
    Expand-Archive -Path $Zip -DestinationPath (Join-Path $Work "src") -Force
    $Inner = Get-ChildItem -Path (Join-Path $Work "src") -Directory | Select-Object -First 1
    if (-not $Inner) { throw "Unexpected archive layout" }
    if (Test-Path (Join-Path $InstallDir "bof3-enhanced.exe")) {
        if (Test-Path $BackupDir) { Remove-Item -Path $BackupDir -Recurse -Force }
        Copy-Item -Path $InstallDir -Destination $BackupDir -Recurse -Force
    }
    New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
    # Merge over the old install: every shipped file, binaries included, is replaced by the new one.
    Copy-Item -Path (Join-Path $Inner.FullName "*") -Destination $InstallDir -Recurse -Force
} finally {
    Remove-Item -Path $Work -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Host "Installed $Target (previous install saved at $BackupDir). Launch with:"
Write-Host "  $InstallDir\bof3-launcher.exe `"C:\path\to\Breath of Fire III (USA).cue`""
