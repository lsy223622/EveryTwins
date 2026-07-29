[CmdletBinding()]
param(
    [ValidateSet('x64', 'x86', 'arm64')]
    [string]$Architecture = 'x64'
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
$cmakeBin = Join-Path $installationPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin'
$ninjaBin = Join-Path $installationPath 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja'

if (-not (Test-Path -LiteralPath $devCmd)) {
    throw "Visual Studio developer command script was not found at '$devCmd'."
}
if (-not (Test-Path -LiteralPath (Join-Path $cmakeBin 'cmake.exe'))) {
    throw "The Visual Studio CMake component was not found at '$cmakeBin'."
}

$environmentLines = & $env:ComSpec /d /s /c "call `"$devCmd`" -arch=$Architecture -host_arch=x64 >nul && set"
if ($LASTEXITCODE -ne 0) {
    throw "VsDevCmd failed with exit code $LASTEXITCODE."
}

$importedNames = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::OrdinalIgnoreCase)
foreach ($line in $environmentLines) {
    $separator = $line.IndexOf('=')
    if ($separator -le 0) {
        continue
    }

    $name = $line.Substring(0, $separator)
    $value = $line.Substring($separator + 1)
    if ($name -ieq 'Path') {
        $name = 'PATH'
    }
    if (-not $importedNames.Add($name)) {
        continue
    }
    Set-Item -Path "Env:$name" -Value $value
}

$env:PATH = "$cmakeBin;$ninjaBin;$env:PATH"

Write-Host "EveryTwins build environment loaded: MSVC $Architecture, CMake $(cmake --version | Select-Object -First 1)."
