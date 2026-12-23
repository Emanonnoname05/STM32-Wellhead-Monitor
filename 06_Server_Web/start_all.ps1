# Pure ASCII launcher for STM32 Wellhead Monitoring Server + Virtual Node Simulator
$ErrorActionPreference = "Stop"

$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$ServerScript = Join-Path $ScriptDir "server.py"
$SimScript = Join-Path $ScriptDir "sim_node.py"

if (-not (Test-Path $ServerScript)) {
    Write-Host "ERROR: server.py not found in $ScriptDir" -ForegroundColor Red
    exit 1
}
if (-not (Test-Path $SimScript)) {
    Write-Host "ERROR: sim_node.py not found in $ScriptDir" -ForegroundColor Red
    exit 1
}

# Locate Python 3.12, fallback to python in PATH
$PreferredPython = Join-Path $env:LOCALAPPDATA "Programs\Python\Python312\python.exe"
if (Test-Path $PreferredPython) {
    $PythonExe = $PreferredPython
} else {
    $PythonCmd = Get-Command python -ErrorAction SilentlyContinue
    if ($null -eq $PythonCmd) {
        Write-Host "ERROR: Python executable not found." -ForegroundColor Red
        exit 1
    }
    $PythonExe = $PythonCmd.Source
}

Write-Host "Using Python: $PythonExe" -ForegroundColor Cyan

# Start server.py in its own console window
Start-Process -FilePath $PythonExe `
    -ArgumentList @("`"$ServerScript`"") `
    -WorkingDirectory $ScriptDir `
    -WindowStyle Normal

Start-Sleep -Seconds 2

# Start sim_node.py in its own console window
Start-Process -FilePath $PythonExe `
    -ArgumentList @("`"$SimScript`"") `
    -WorkingDirectory $ScriptDir `
    -WindowStyle Normal

Start-Sleep -Seconds 1

$DashboardUrl = "http://127.0.0.1:8000"
Write-Host "Dashboard URL: $DashboardUrl" -ForegroundColor Green

try {
    Start-Process $DashboardUrl | Out-Null
} catch {
    Write-Host "Note: Could not auto-open browser. Open $DashboardUrl manually." -ForegroundColor Yellow
}
