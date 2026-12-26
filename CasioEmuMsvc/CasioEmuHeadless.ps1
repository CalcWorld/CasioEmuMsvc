# Run the GUI-subsystem executable in this console and wait for it to stop.
$ErrorActionPreference = 'Stop'
$info = [System.Diagnostics.ProcessStartInfo]::new()
$info.FileName = Join-Path $PSScriptRoot 'CasioEmuMsvc.exe'
$info.WorkingDirectory = $PWD.ProviderPath
$info.UseShellExecute = $false
$arguments = @($args) + 'headless=1'
if ($null -ne $info.ArgumentList) {
    foreach ($argument in $arguments) { $info.ArgumentList.Add([string]$argument) }
} else {
    # Windows PowerShell 5.1 needs a command line. Escape quotes and trailing backslashes.
    $info.Arguments = $(foreach ($argument in $arguments) {
        '"' + ([string]$argument -replace '(\\*)"', '$1$1\"' -replace '(\\+)$', '$1$1') + '"'
    }) -join ' '
}

$server = [System.Diagnostics.Process]::new()
$server.StartInfo = $info
$started = $false
try {
    $started = $server.Start()
    # The server receives Ctrl+C directly. Short waits let PowerShell run finally.
    while (-not $server.WaitForExit(200)) { }
    $code = $server.ExitCode
} finally {
    try {
        if ($started -and -not $server.WaitForExit(10000)) {
            [Console]::Error.WriteLine("Shutdown timed out. Stopping server tree (PID $($server.Id)).")
            if ($PSVersionTable.PSVersion.Major -ge 7) {
                $server.Kill($true)
            } else {
                $kill = [System.Diagnostics.ProcessStartInfo]::new("$env:SystemRoot\System32\taskkill.exe", "/PID $($server.Id) /T /F")
                $kill.UseShellExecute = $false
                $killer = [System.Diagnostics.Process]::Start($kill)
                $killer.WaitForExit()
                $killer.Dispose()
            }
            if (-not $server.WaitForExit(5000)) { throw 'Server did not exit.' }
        }
    } finally {
        $server.Dispose()
    }
}
exit $code
