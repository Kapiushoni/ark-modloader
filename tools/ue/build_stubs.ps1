# Build the ShooterGame editor module (C++ stubs). Needs VS 2017 Build Tools + Windows SDK 8.1.
param([string]$Log = "$env:TEMP\ubt_stubs.log")
$ue = if ($env:UE4_ROOT) { $env:UE4_ROOT } else { 'C:\Program Files\Epic Games\UE_4.17' }
$proj = Join-Path $PSScriptRoot 'ShooterGame\ShooterGame.uproject'
& "$ue\Engine\Build\BatchFiles\Build.bat" ShooterGameEditor Win64 Development "$proj" -WaitMutex 2>&1 | Out-File -Encoding utf8 $Log
$code = $LASTEXITCODE
Get-Content $Log | Select-String -Pattern '\): error|^Error|ERROR:' | ForEach-Object { $_.Line.Trim() } | Select-Object -Unique -First 40
"exit $code"
exit $code
