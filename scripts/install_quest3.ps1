<#
.SYNOPSIS
    Installs Turismo2VR APK onto Meta Quest 3 via ADB and pushes gt2_sim.bin.

.DESCRIPTION
    Builds (optional) and installs app-debug.apk via adb, then pushes the user's
    Gran Turismo 2 (1999) PS1 Simulation Mode disc image (.bin) to the Quest 3
    zero-permission app-scoped directory
    (/sdcard/Android/data/com.turismo2vr.app/files/gt2_sim.bin)
    or fallback (/sdcard/Turismo2VR/gt2_sim.bin).

.EXAMPLE
    .\scripts\install_quest3.ps1 -DiscPath "C:\path\to\gt2_sim.bin"

.EXAMPLE
    .\scripts\install_quest3.ps1 -BuildIfMissing -Launch
#>
[CmdletBinding()]
param(
    [string]$ApkPath = "",
    [string]$DiscPath = "",
    [switch]$UseFallbackDir,
    [switch]$BuildIfMissing,
    [switch]$SkipDiscPush,
    [switch]$Launch
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
if ([string]::IsNullOrWhiteSpace($ApkPath)) {
    $ApkPath = Join-Path $RepoRoot "app\build\outputs\apk\debug\app-debug.apk"
}

function Resolve-Adb {
    $cmd = Get-Command adb -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }

    $candidates = @(
        (Join-Path $env:LOCALAPPDATA "Android\Sdk\platform-tools\adb.exe"),
        (Join-Path $env:ANDROID_HOME "platform-tools\adb.exe"),
        "C:\Users\flowp\AppData\Local\Android\Sdk\platform-tools\adb.exe"
    )
    foreach ($c in $candidates) {
        if ($c -and (Test-Path $c)) { return $c }
    }
    throw "adb.exe not found in PATH or Android SDK platform-tools. Install Android Platform-Tools or SideQuest."
}

function Resolve-DiscPath([string]$ExplicitPath) {
    if (-not [string]::IsNullOrWhiteSpace($ExplicitPath)) {
        if (-not (Test-Path $ExplicitPath)) {
            throw "Disc image not found at: $ExplicitPath"
        }
        return (Resolve-Path $ExplicitPath).Path
    }

    $parentDir = Split-Path -Parent $RepoRoot
    $candidates = @(
        (Join-Path $RepoRoot "gt2_sim.bin"),
        (Join-Path $parentDir "gt2_sim.bin"),
        (Join-Path $parentDir "disc_sim\Gran Turismo 2 (Simulation Mode) (v1.1).bin")
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) { return (Resolve-Path $c).Path }
    }
    return ""
}

$adb = Resolve-Adb
Write-Host "[Turismo2VR] Using ADB: $adb" -ForegroundColor Cyan

if (-not (Test-Path $ApkPath)) {
    if ($BuildIfMissing) {
        Write-Host "[Turismo2VR] APK missing; building :app:assembleDebug..." -ForegroundColor Yellow
        if (-not $env:JAVA_HOME -and (Test-Path "C:\Program Files\Microsoft\jdk-17.0.21.21-hotspot")) {
            $env:JAVA_HOME = "C:\Program Files\Microsoft\jdk-17.0.21.21-hotspot"
        }
        Push-Location $RepoRoot
        try {
            & (Join-Path $RepoRoot "gradlew.bat") ":app:assembleDebug"
            if ($LASTEXITCODE -ne 0) {
                throw "Gradle build failed with exit code $LASTEXITCODE"
            }
        } finally {
            Pop-Location
        }
    } else {
        throw "APK not found at $ApkPath. Run .\gradlew.bat :app:assembleDebug or pass -BuildIfMissing."
    }
}

Write-Host "[Turismo2VR] Checking connected Quest devices..." -ForegroundColor Cyan
$devicesOut = & $adb devices
$authorized = $devicesOut | Where-Object { $_ -match "\tdevice$" }
$unauthorized = $devicesOut | Where-Object { $_ -match "\tunauthorized$" }

if ($unauthorized) {
    throw "Quest 3 is unauthorized. Put on the headset and accept the 'Allow USB debugging' prompt, then re-run."
}
if (-not $authorized) {
    throw "No ADB device detected. Enable Developer Mode on Quest 3, connect via USB-C, and run 'adb devices'."
}

Write-Host "[Turismo2VR] Installing APK: $ApkPath" -ForegroundColor Cyan
& $adb install -r -d $ApkPath
if ($LASTEXITCODE -ne 0) {
    throw "adb install failed with exit code $LASTEXITCODE"
}

if (-not $SkipDiscPush) {
    $resolvedDisc = Resolve-DiscPath $DiscPath
    if ([string]::IsNullOrWhiteSpace($resolvedDisc)) {
        Write-Warning "No gt2_sim.bin disc path supplied or auto-detected. Skipping disc push."
        Write-Host "Push manually later with:" -ForegroundColor Yellow
        Write-Host "  adb push <path-to-gt2_sim.bin> /sdcard/Android/data/com.turismo2vr.app/files/gt2_sim.bin"
    } else {
        $targetDir = if ($UseFallbackDir) {
            "/sdcard/Turismo2VR"
        } else {
            "/sdcard/Android/data/com.turismo2vr.app/files"
        }
        $targetFile = "$targetDir/gt2_sim.bin"

        Write-Host "[Turismo2VR] Preparing Quest directory: $targetDir" -ForegroundColor Cyan
        & $adb shell mkdir -p $targetDir
        if ($LASTEXITCODE -ne 0) {
            throw "Failed to create directory $targetDir on Quest."
        }

        $localSize = (Get-Item $resolvedDisc).Length
        Write-Host ("[Turismo2VR] Pushing {0:N2} MB disc image -> {1}" -f ($localSize / 1MB), $targetFile) -ForegroundColor Cyan
        & $adb push $resolvedDisc $targetFile
        if ($LASTEXITCODE -ne 0) {
            throw "adb push failed with exit code $LASTEXITCODE"
        }

        Write-Host "[Turismo2VR] Verifying remote file:" -ForegroundColor Cyan
        & $adb shell ls -lh $targetFile
    }
}

if ($Launch) {
    Write-Host "[Turismo2VR] Launching Turismo2VR on Quest 3..." -ForegroundColor Green
    & $adb shell am start -n com.turismo2vr.app/.MainActivity
}

Write-Host "[Turismo2VR] Done! Launch 'Turismo2VR' from Quest Library -> Unknown Sources." -ForegroundColor Green
