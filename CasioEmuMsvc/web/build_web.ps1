param(
    [string]$BuildDir = "build-web",
    [string]$Config = "Release",
    [string]$EmsdkPath = "C:\Users\Administrator\emsdk"
)

$ErrorActionPreference = "Stop"
& "$PSScriptRoot/build_core_web.ps1" -BuildDir $BuildDir -Config $Config -EmsdkPath $EmsdkPath -Standalone
