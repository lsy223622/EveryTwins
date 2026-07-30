[CmdletBinding()]
param(
    [ValidateSet('Debug', 'Release')]
    [string]$Configuration = 'Debug',
    [switch]$ConfigureOnly,
    [string[]]$Target
)

$ErrorActionPreference = 'Stop'

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (-not (Test-Path -LiteralPath $vswhere)) {
    throw "Visual Studio Installer was not found at '$vswhere'."
}

$installationPath = & $vswhere -latest `
    -products Microsoft.VisualStudio.Product.BuildTools `
    -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    -property installationPath
if ([string]::IsNullOrWhiteSpace($installationPath)) {
    throw 'Visual Studio Build Tools with the MSVC x64/x86 component is required.'
}

$devCmd = Join-Path $installationPath 'Common7\Tools\VsDevCmd.bat'
if (-not (Test-Path -LiteralPath $devCmd)) {
    throw "Visual Studio developer command script was not found at '$devCmd'."
}

$buildCommand = 'call "' + $devCmd + '" -arch=x64 -host_arch=x64 >nul && cmake --preset vs2022-x64'
if (-not $ConfigureOnly) {
    $buildPreset = if ($Configuration -eq 'Debug') { 'build-debug' } else { 'build-release' }
    $buildCommand += ' && cmake --build --preset ' + $buildPreset
    if ($Target.Count -gt 0) {
        foreach ($targetName in $Target) {
            if ([string]::IsNullOrWhiteSpace($targetName) -or $targetName -notmatch '^[A-Za-z0-9_.-]+$') {
                throw "Invalid CMake target name '$targetName'."
            }
        }
        $buildCommand += ' --target ' + [string]::Join(' ', $Target)
    }
}

# Codex's Windows sandbox can inherit both PATH and Path entries. MSBuild
# rejects that duplicate environment, so run CMake in a fresh process with one
# normalized PATH entry while preserving the remaining process environment.
$startInfo = [System.Diagnostics.ProcessStartInfo]::new()
$startInfo.FileName = $env:ComSpec
$startInfo.Arguments = '/d /s /c "' + $buildCommand + '"'
$startInfo.WorkingDirectory = (Get-Location).Path
$startInfo.UseShellExecute = $false
$startInfo.RedirectStandardOutput = $true
$startInfo.RedirectStandardError = $true
$startInfo.Environment.Clear()
foreach ($entry in [System.Environment]::GetEnvironmentVariables('Process').GetEnumerator()) {
    if ($entry.Key -ine 'Path') {
        $startInfo.Environment[$entry.Key] = [string]$entry.Value
    }
}
$startInfo.Environment['PATH'] = $env:PATH

$process = [System.Diagnostics.Process]::new()
$process.StartInfo = $startInfo
Write-Host "EveryTwins build environment: MSVC x64 in a clean child process."
[void]$process.Start()
$standardOutput = $process.StandardOutput.ReadToEndAsync()
$standardError = $process.StandardError.ReadToEndAsync()
$process.WaitForExit()

[Console]::Out.Write($standardOutput.GetAwaiter().GetResult())
[Console]::Error.Write($standardError.GetAwaiter().GetResult())
exit $process.ExitCode
