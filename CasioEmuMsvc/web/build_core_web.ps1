param(
    [string]$BuildDir = "build-core-web",
    [string]$Config = "Release",
    [string]$EmsdkPath = "C:\Users\Administrator\emsdk",
    [string]$CopyTo = "",
    [switch]$DebugInfo,
    [switch]$Standalone,
    [string]$DebuggerCopyTo = ""
)

$ErrorActionPreference = "Stop"
$ProjectRoot = Split-Path -Parent $PSScriptRoot
$BuildPath = if ([System.IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $ProjectRoot $BuildDir }
$EmsdkPath = (Resolve-Path $EmsdkPath).Path
$EmscriptenRoot = Join-Path $EmsdkPath "upstream\emscripten"
$ToolchainFile = Join-Path $EmscriptenRoot "cmake\Modules\Platform\Emscripten.cmake"
$CMakeExe = "cmake"
if (Test-Path "C:\Program Files\CMake\bin\cmake.exe") {
    $CMakeExe = "C:\Program Files\CMake\bin\cmake.exe"
} elseif (Get-Command cmake -ErrorAction SilentlyContinue) {
    $CMakeExe = (Get-Command cmake).Source
} else {
    $PythonCMakeExe = Join-Path $env:APPDATA "Python\Python313\site-packages\cmake\data\bin\cmake.exe"
    if (Test-Path $PythonCMakeExe) {
        $CMakeExe = $PythonCMakeExe
    }
}

if (-not (Test-Path $ToolchainFile)) {
    throw "Emscripten toolchain file was not found under $EmsdkPath."
}

$env:EMSDK = $EmsdkPath
$env:EM_CONFIG = Join-Path $EmsdkPath ".emscripten"
$env:EMSDK_NODE = Join-Path $EmsdkPath "node\22.16.0_64bit\bin\node.exe"
$env:EMSDK_PYTHON = Join-Path $EmsdkPath "python\3.13.3_64bit\python.exe"
$env:EM_CACHE = Join-Path $BuildPath "emscripten_cache"
$env:PATH = "$EmsdkPath;$EmscriptenRoot;$env:PATH"
$PythonScripts = Join-Path $env:APPDATA "Python\Python313\Scripts"
if (Test-Path $PythonScripts) {
    $env:PATH = "$PythonScripts;$env:PATH"
}

New-Item -ItemType Directory -Force $BuildPath | Out-Null
New-Item -ItemType Directory -Force $env:EM_CACHE | Out-Null

& $CMakeExe -S $ProjectRoot -B $BuildPath -G Ninja `
    "-DCMAKE_TOOLCHAIN_FILE=$ToolchainFile" `
    "-DCMAKE_BUILD_TYPE=$Config" `
    "-DCASIOEMU_WEB=ON" `
    "-DCASIOEMU_CORE_WEB=$(if ($Standalone) { 'OFF' } else { 'ON' })" `
    "-DBUILD_EXECUTABLE=ON" `
    "-DCASIOEMU_WEB_DEBUG_INFO=$(if ($DebugInfo) { 'ON' } else { 'OFF' })"
if ($LASTEXITCODE -ne 0) {
    throw "CMake configure failed with exit code $LASTEXITCODE."
}

& $CMakeExe --build $BuildPath --config $Config
if ($LASTEXITCODE -ne 0) {
    throw "CMake build failed with exit code $LASTEXITCODE."
}

Write-Host "Built $BuildPath/CasioEmuCore.js"

if ($CopyTo) {
    New-Item -ItemType Directory -Force $CopyTo | Out-Null
    Copy-Item (Join-Path $BuildPath "CasioEmuCore.js") $CopyTo -Force
    Copy-Item (Join-Path $BuildPath "CasioEmuCore.wasm") $CopyTo -Force
    Write-Host "Copied core to $CopyTo"
    if (!$DebuggerCopyTo) {
        $DebuggerCopyTo = Join-Path $CopyTo "debugger"
    }
}

if ($DebuggerCopyTo) {
    New-Item -ItemType Directory -Force $DebuggerCopyTo | Out-Null
    Get-ChildItem -LiteralPath (Join-Path $BuildPath "debugger") -Force |
        Copy-Item -Destination $DebuggerCopyTo -Recurse -Force
    # Only prune obsolete Vite outputs. Different chunks may share a basename.
    $assets = Join-Path $BuildPath "debugger/assets"
    Get-ChildItem -LiteralPath (Join-Path $DebuggerCopyTo "assets") -File | ForEach-Object {
        if ($_.Name -match '-[\w-]{8}\.(js|css|ico)$' -and
            !(Test-Path -LiteralPath (Join-Path $assets $_.Name))) {
            Remove-Item -LiteralPath $_.FullName
        }
    }
    Write-Host "Copied debugger to $DebuggerCopyTo"
}
