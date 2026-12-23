# build_all.ps1
# Pure ASCII build script for Wellhead_Bootloader and Wellhead_App (STM32F407VET6)
# Usage: powershell -ExecutionPolicy Bypass -File .\build_all.ps1 [-Clean]

param(
    [switch]$Clean
)

$ErrorActionPreference = "Stop"

$RootDir        = Split-Path -Parent $MyInvocation.MyCommand.Path
$BootDir        = Join-Path $RootDir "Wellhead_Bootloader"
$AppDir         = Join-Path $RootDir "Wellhead_App"
$ReleaseDir     = Join-Path $RootDir "release"
$OtaDestDir     = "D:\STM32_Wellhead_Bishe\06_Server_Web\ota_files"
$OtaDestFile    = Join-Path $OtaDestDir "Wellhead_App_v1.0.0.bin"

$BootMaxBytes   = 32768   # 32 KB (Sector 0~1)
$AppMaxBytes    = 491520  # 480 KB (Sector 2~7)

$CubePluginsDir = "C:\ST\STM32CubeIDE_2.0.0\STM32CubeIDE\plugins"

function Add-CubeIdeToolsToPath {
    if (-not (Test-Path $CubePluginsDir)) {
        Write-Warning "CubeIDE plugins directory not found: $CubePluginsDir"
        return
    }

    $toolDirs = Get-ChildItem -Path $CubePluginsDir -Directory -Filter "com.st.stm32cube.ide.mcu.externaltools.*" |
        ForEach-Object {
            $binPath = Join-Path $_.FullName "tools\bin"
            if (Test-Path $binPath) { $binPath }
        }

    foreach ($dir in $toolDirs) {
        if ($env:PATH -notlike "*$dir*") {
            $env:PATH = "$dir;$env:PATH"
        }
    }
}

function Find-ArtifactFile {
    param(
        [string]$ProjectDir,
        [string]$PreferredName
    )
    $candidates = @(
        (Join-Path $ProjectDir "build\$PreferredName"),
        (Join-Path $ProjectDir $PreferredName)
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) { return $c }
    }
    $ext = [System.IO.Path]::GetExtension($PreferredName)
    $found = Get-ChildItem -Path (Join-Path $ProjectDir "build") -Filter "*$ext" -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($null -ne $found) { return $found.FullName }
    return $null
}

function Invoke-ProjectBuild {
    param(
        [string]$ProjectName,
        [string]$ProjectDir,
        [string]$ElfName,
        [string]$BinName
    )
    Write-Host "=== Building $ProjectName ===" -ForegroundColor Cyan
    if (-not (Test-Path (Join-Path $ProjectDir "Makefile"))) {
        throw "Makefile not found in $ProjectDir"
    }

    Push-Location $ProjectDir
    try {
        if ($Clean) {
            Write-Host "Cleaning $ProjectName..."
            & make clean | Out-Host
            if ($LASTEXITCODE -ne 0) {
                throw "make clean failed for $ProjectName (exit $LASTEXITCODE)"
            }
        }

        & make -j4 | Out-Host
        if ($LASTEXITCODE -ne 0) {
            throw "make -j4 failed for $ProjectName (exit $LASTEXITCODE)"
        }

        $elfPath = Find-ArtifactFile -ProjectDir $ProjectDir -PreferredName $ElfName
        if ($null -ne $elfPath) {
            Write-Host "--- Size report: $ProjectName ---" -ForegroundColor Yellow
            & arm-none-eabi-size $elfPath | Out-Host
            if ($LASTEXITCODE -ne 0) {
                throw "arm-none-eabi-size failed for $elfPath"
            }
        } else {
            Write-Warning "ELF file not found for size report in $ProjectDir"
        }

        $binPath = Find-ArtifactFile -ProjectDir $ProjectDir -PreferredName $BinName
        if ($null -eq $binPath) {
            throw "Output binary not found for $ProjectName (expected $BinName)"
        }
        return [string]$binPath
    }
    finally {
        Pop-Location
    }
}

# 1. Configure toolchain PATH
Add-CubeIdeToolsToPath

if (-not (Get-Command arm-none-eabi-gcc -ErrorAction SilentlyContinue)) {
    throw "arm-none-eabi-gcc not found in PATH or CubeIDE externaltools."
}
if (-not (Get-Command make -ErrorAction SilentlyContinue)) {
    throw "make.exe not found in PATH or CubeIDE externaltools."
}

Write-Host "Using gcc:  $((Get-Command arm-none-eabi-gcc).Source)"
Write-Host "Using make: $((Get-Command make).Source)"

# 2. Build Bootloader and App
$bootBinPath = Invoke-ProjectBuild -ProjectName "Wellhead_Bootloader" -ProjectDir $BootDir `
    -ElfName "Wellhead_Bootloader.elf" -BinName "Wellhead_Bootloader.bin"
$appBinPath  = Invoke-ProjectBuild -ProjectName "Wellhead_App" -ProjectDir $AppDir `
    -ElfName "Wellhead_App.elf" -BinName "Wellhead_App.bin"

# 3. Validate binary sizes against Flash partition limits
$bootBytes = [System.IO.File]::ReadAllBytes($bootBinPath)
$appBytes  = [System.IO.File]::ReadAllBytes($appBinPath)

Write-Host "=== Size Validation ===" -ForegroundColor Cyan
Write-Host ("Bootloader.bin : {0} / {1} bytes ({2:N1}%)" -f $bootBytes.Length, $BootMaxBytes, (100.0 * $bootBytes.Length / $BootMaxBytes))
Write-Host ("App.bin        : {0} / {1} bytes ({2:N1}%)" -f $appBytes.Length, $AppMaxBytes, (100.0 * $appBytes.Length / $AppMaxBytes))

if ($bootBytes.Length -gt $BootMaxBytes) {
    throw "Wellhead_Bootloader.bin exceeds $BootMaxBytes bytes limit!"
}
if ($appBytes.Length -gt $AppMaxBytes) {
    throw "Wellhead_App.bin exceeds $AppMaxBytes bytes limit!"
}

# 4. Assemble release directory and merged full image (0xFF padded bootloader + app)
if (-not (Test-Path $ReleaseDir)) {
    New-Item -ItemType Directory -Path $ReleaseDir | Out-Null
}

$relBoot = Join-Path $ReleaseDir "Wellhead_Bootloader.bin"
$relApp  = Join-Path $ReleaseDir "Wellhead_App.bin"
$relFull = Join-Path $ReleaseDir "Wellhead_Full_Image.bin"

Copy-Item -Path $bootBinPath -Destination $relBoot -Force
Copy-Item -Path $appBinPath  -Destination $relApp  -Force

$fullBytes = New-Object byte[] ($BootMaxBytes + $appBytes.Length)
for ($i = 0; $i -lt $BootMaxBytes; $i++) {
    $fullBytes[$i] = 0xFF
}
[System.Array]::Copy($bootBytes, 0, $fullBytes, 0, $bootBytes.Length)
[System.Array]::Copy($appBytes,  0, $fullBytes, $BootMaxBytes, $appBytes.Length)
[System.IO.File]::WriteAllBytes($relFull, $fullBytes)

Write-Host "=== Release Artifacts ===" -ForegroundColor Green
Write-Host "  $relBoot ($($bootBytes.Length) bytes)"
Write-Host "  $relApp ($($appBytes.Length) bytes)"
Write-Host "  $relFull ($($fullBytes.Length) bytes)"

# 5. Copy App image to server OTA directory if it exists
if (Test-Path $OtaDestDir) {
    Copy-Item -Path $relApp -Destination $OtaDestFile -Force
    Write-Host "Copied OTA image to: $OtaDestFile" -ForegroundColor Green
} else {
    Write-Host "OTA directory not found, skipping copy: $OtaDestDir" -ForegroundColor Yellow
}

Write-Host "BUILD ALL SUCCEEDED." -ForegroundColor Green
