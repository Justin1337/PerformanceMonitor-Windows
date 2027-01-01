#requires -Version 7.0
[CmdletBinding()]
param(
    [ValidateSet('x64','x86')][string]$Platform='x64',
    [ValidateSet('Release','Debug')][string]$Configuration='Release'
)
$ErrorActionPreference='Stop'
$root=Split-Path -Parent $PSScriptRoot
$vswhere=Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
$vs=& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'MSVC with the x64 and x86 tools is required.' }
$msbuild=Join-Path $vs 'MSBuild\Current\Bin\MSBuild.exe'
$kits=Get-ItemPropertyValue 'HKLM:\SOFTWARE\Microsoft\Windows Kits\Installed Roots' KitsRoot10
$sdk=Get-ChildItem (Join-Path $kits Include) -Directory |
    Where-Object { Test-Path (Join-Path $_.FullName 'um\Windows.h') } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (!$sdk) { throw 'A Windows SDK is required.' }
Push-Location $root
try {
    & $msbuild .\Monitoring.sln /m /t:Rebuild /v:minimal "/p:Configuration=$Configuration" "/p:Platform=$Platform" "/p:WindowsTargetPlatformVersion=$($sdk.Name)"
    if ($LASTEXITCODE) { throw 'MSBuild failed.' }
    $folder=if ($Platform -eq 'x64') {"x64\$Configuration"} else {$Configuration}
    $exe=Join-Path $root "$folder\Monitoring.exe"
    $info = (Get-Item -LiteralPath $exe -ErrorAction Stop).VersionInfo
    if ($info.ProductName -cne 'PerformanceMonitor-Windows' -or !$info.ProductVersion) {
        throw 'Missing or invalid application version.'
    }
    "Built $exe ($($info.ProductVersion))"
} finally { Pop-Location }
