# Backward-compatible wrapper calling scripts/start_web.ps1
& (Join-Path $PSScriptRoot "start_web.ps1") @args
