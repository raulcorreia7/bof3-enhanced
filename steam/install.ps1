# Install or update Breath of Fire III Enhanced on Windows x64.
#
#   powershell -ExecutionPolicy Bypass -File install.ps1
#   powershell -ExecutionPolicy Bypass -File install.ps1 v0.3.0
#   irm https://raw.githubusercontent.com/raulcorreia7/bof3-enhanced/main/steam/install.ps1 | iex
#
# Downloads the windows-x64 release archive, unpacks it into INSTALL_DIR and overwrites the
# existing files, so re-running always updates the binaries in place. No game data is downloaded;
# bring your own US disc.
param([string]$Tag = "")

$ErrorActionPreference = "Stop"

$Repo = if ($env:BOF3_REPO) { $env:BOF3_REPO } else { "raulcorreia7/bof3-enhanced" }
$InstallDir = if ($env:INSTALL_DIR) { $env:INSTALL_DIR } else { Join-Path $env:LOCALAPPDATA "bof3-enhanced" }
$Target = "windows-x64"

$Api = if ($Tag) {
    "https://api.github.com/repos/$Repo/releases/tags/$Tag"
} else {
    "https://api.github.com/repos/$Repo/releases/latest"
}
$Release = Invoke-RestMethod -Uri $Api -Headers @{ "User-Agent" = "bof3-installer"; "Accept" = "application/vnd.github+json" }
$Asset = $Release.assets | Where-Object { $_.name -like "*-$Target.zip" } | Select-Object -First 1
if (-not $Asset) {
    throw "No $Target archive in the $Repo release $($Release.tag_name)"
}
Write-Host "Installing $Repo $($Release.tag_name) $Target into $InstallDir"

$Work = Join-Path ([System.IO.Path]::GetTempPath()) ("bof3-install-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $Work | Out-Null
try {
    $Zip = Join-Path $Work "package.zip"
    Invoke-WebRequest -Uri $Asset.browser_download_url -OutFile $Zip -UseBasicParsing
    Expand-Archive -Path $Zip -DestinationPath (Join-Path $Work "src") -Force
    $Inner = Get-ChildItem -Path (Join-Path $Work "src") -Directory | Select-Object -First 1
    if (-not $Inner) { throw "Unexpected archive layout" }
    New-Item -ItemType Directory -Path $InstallDir -Force | Out-Null
    # Merge over the old install: every shipped file, binaries included, is replaced by the new one.
    Copy-Item -Path (Join-Path $Inner.FullName "*") -Destination $InstallDir -Recurse -Force
} finally {
    Remove-Item -Path $Work -Recurse -Force -ErrorAction SilentlyContinue
}

Write-Host "Installed $Target. Launch with:"
Write-Host "  $InstallDir\bof3-enhanced.exe `"C:\path\to\Breath of Fire III (USA).cue`""
