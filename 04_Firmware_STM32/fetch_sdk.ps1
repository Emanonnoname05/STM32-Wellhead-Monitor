# Fetch official ST CMSIS, STM32F4 HAL, and FreeRTOS-Kernel sources into ThirdParty\
$ErrorActionPreference = 'Stop'
$base = Split-Path -Parent $MyInvocation.MyCommand.Path
$tp = Join-Path $base 'ThirdParty'
$tmp = Join-Path $base '_sdk_tmp'

New-Item -ItemType Directory -Force -Path $tp, $tmp | Out-Null

$pkgs = @(
  @{ Name='cmsis_core';           Url='https://api.github.com/repos/STMicroelectronics/cmsis-core/zipball/refs/tags/v5.9.0_20250520' },
  @{ Name='cmsis_device_f4';      Url='https://api.github.com/repos/STMicroelectronics/cmsis-device-f4/zipball/refs/tags/v2.6.12' },
  @{ Name='stm32f4xx_hal_driver'; Url='https://api.github.com/repos/STMicroelectronics/stm32f4xx-hal-driver/zipball/refs/tags/v1.8.6' },
  @{ Name='freertos_kernel';      Url='https://api.github.com/repos/FreeRTOS/FreeRTOS-Kernel/zipball/V11.3.3' }
)

foreach ($p in $pkgs) {
  $zip = Join-Path $tmp "$($p.Name).zip"
  $ext = Join-Path $tmp $p.Name
  if (Test-Path $ext) { Remove-Item -Recurse -Force $ext }
  Write-Host "Downloading $($p.Name)..."
  curl.exe -L --fail --retry 2 --connect-timeout 15 --max-time 180 -sS -A "Mozilla/5.0" -o $zip $p.Url
  if ($LASTEXITCODE -ne 0) { throw "Failed to download $($p.Name)" }
  Expand-Archive -Path $zip -DestinationPath $ext -Force
}

function Get-SingleRoot($dir) {
  $sub = Get-ChildItem -Path $dir -Directory | Select-Object -First 1
  if ($sub) { return $sub.FullName }
  return $dir
}

# 1. CMSIS Core Include
$cmsisIncDst = Join-Path $tp 'CMSIS\Include'
if (Test-Path $cmsisIncDst) { Remove-Item -Recurse -Force $cmsisIncDst }
New-Item -ItemType Directory -Force -Path $cmsisIncDst | Out-Null
$cmsisCoreRoot = Get-SingleRoot (Join-Path $tmp 'cmsis_core')
Copy-Item -Path (Join-Path $cmsisCoreRoot 'Include\*') -Destination $cmsisIncDst -Recurse -Force

# 2. CMSIS Device F4
$devDst = Join-Path $tp 'CMSIS\Device\ST\STM32F4xx'
if (Test-Path $devDst) { Remove-Item -Recurse -Force $devDst }
New-Item -ItemType Directory -Force -Path $devDst | Out-Null
$devRoot = Get-SingleRoot (Join-Path $tmp 'cmsis_device_f4')
Copy-Item -Path (Join-Path $devRoot 'Include') -Destination $devDst -Recurse -Force
Copy-Item -Path (Join-Path $devRoot 'Source') -Destination $devDst -Recurse -Force

# 3. STM32F4xx HAL Driver
$halDst = Join-Path $tp 'STM32F4xx_HAL_Driver'
if (Test-Path $halDst) { Remove-Item -Recurse -Force $halDst }
New-Item -ItemType Directory -Force -Path $halDst | Out-Null
$halRoot = Get-SingleRoot (Join-Path $tmp 'stm32f4xx_hal_driver')
Copy-Item -Path (Join-Path $halRoot 'Inc') -Destination $halDst -Recurse -Force
Copy-Item -Path (Join-Path $halRoot 'Src') -Destination $halDst -Recurse -Force

# 4. FreeRTOS Kernel
$frDst = Join-Path $tp 'FreeRTOS'
if (Test-Path $frDst) { Remove-Item -Recurse -Force $frDst }
New-Item -ItemType Directory -Force -Path $frDst | Out-Null
$frRoot = Get-SingleRoot (Join-Path $tmp 'freertos_kernel')
Copy-Item -Path (Join-Path $frRoot 'include') -Destination $frDst -Recurse -Force
Copy-Item -Path (Join-Path $frRoot '*.c') -Destination $frDst -Force
$portDst = Join-Path $frDst 'portable\GCC\ARM_CM4F'
$memDst = Join-Path $frDst 'portable\MemMang'
New-Item -ItemType Directory -Force -Path $portDst, $memDst | Out-Null
Copy-Item -Path (Join-Path $frRoot 'portable\GCC\ARM_CM4F\*') -Destination $portDst -Recurse -Force
Copy-Item -Path (Join-Path $frRoot 'portable\MemMang\heap_4.c') -Destination $memDst -Force

Remove-Item -Recurse -Force $tmp

Write-Host "SDK_FETCH_DONE=True"
Write-Host "CHECK_STARTUP=$(Test-Path (Join-Path $devDst 'Source\Templates\gcc\startup_stm32f407xx.s'))"
Write-Host "CHECK_F407H=$(Test-Path (Join-Path $devDst 'Include\stm32f407xx.h'))"
Write-Host "CHECK_HALH=$(Test-Path (Join-Path $halDst 'Inc\stm32f4xx_hal.h'))"
Write-Host "CHECK_FRH=$(Test-Path (Join-Path $frDst 'include\FreeRTOS.h'))"
