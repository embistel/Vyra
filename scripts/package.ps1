param(
    [string]$BuildDirectory = 'build',
    [string]$OutDirectory = 'out'
)
# Creates a portable Windows package: out/Vyra-<version>-win64.zip
# Vyra.exe is plain Win32 (comctl32 v6): besides the executables it needs
# only nvCOMP (GPU builds) and the MSVC runtime.
$ErrorActionPreference = 'Stop'
$projectDir = Split-Path $PSScriptRoot -Parent
$build = Resolve-Path (Join-Path $projectDir $BuildDirectory)
$version = (Select-String -Path (Join-Path $projectDir 'CMakeLists.txt') -Pattern 'project\(Vyra VERSION ([0-9.]+)').Matches[0].Groups[1].Value
$name = "Vyra-$version-win64"
$out = Join-Path $projectDir $OutDirectory
$stage = Join-Path $out $name
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force $stage, (Join-Path $stage 'licenses') | Out-Null

foreach ($file in 'Vyra.exe', 'vyra-cli.exe') {
    $src = Join-Path $build $file
    if (Test-Path $src) { Copy-Item $src $stage }
    else { throw "missing build output: $file" }
}
# The nvCOMP DLL the build linked (its name carries the major version); none in a CPU-only build.
$nvcompDll = $null
$runtime = (Get-Content (Join-Path $build 'CMakeCache.txt') | Select-String '^NVCOMP_RUNTIME:FILEPATH=(.*)$').Matches
if ($runtime) { $nvcompDll = Get-Item (Join-Path $build (Split-Path $runtime[0].Groups[1].Value -Leaf)) -ErrorAction SilentlyContinue }
if ($nvcompDll) { Copy-Item $nvcompDll.FullName $stage }
# MSVC runtime next to the executables: the three DLLs that Vyra.exe,
# vyra-cli.exe and nvCOMP import (no Visual C++ Redistributable needed).
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vsRoot = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
$crt = Get-ChildItem (Join-Path $vsRoot 'VC\Redist\MSVC\*\x64\Microsoft.VC14*.CRT') -Directory -ErrorAction SilentlyContinue |
    Sort-Object FullName -Descending | Select-Object -First 1
if ($crt) {
    foreach ($dll in 'msvcp140.dll', 'vcruntime140.dll', 'vcruntime140_1.dll') { Copy-Item (Join-Path $crt.FullName $dll) $stage }
} else { Write-Warning 'MSVC runtime not found; the package needs the Visual C++ Redistributable installed.' }

Copy-Item (Join-Path $projectDir 'README.md'), (Join-Path $projectDir 'README.ko.md'), (Join-Path $projectDir 'LICENSE'), (Join-Path $projectDir 'THIRD_PARTY_NOTICES.md') $stage
$nvcomp = Join-Path $projectDir '.deps\nvidia\libnvcomp'
if ($nvcompDll) {
    Copy-Item (Join-Path $nvcomp 'LICENSE') (Join-Path $stage 'licenses\nvCOMP-LICENSE.txt')
    Copy-Item (Join-Path $nvcomp 'NOTICE') (Join-Path $stage 'licenses\nvCOMP-NOTICE.txt')
}
$deps = Join-Path $build '_deps'
$cacheLines = Get-Content (Join-Path $build 'CMakeCache.txt')
function Resolve-DepSource([string]$Key, [string]$FallbackFolder) {
    $m = ($cacheLines | Select-String "^${Key}:PATH=(.+)$").Matches
    if ($m -and (Test-Path $m[0].Groups[1].Value)) { return $m[0].Groups[1].Value }
    return (Join-Path $deps $FallbackFolder)
}
Copy-Item (Join-Path (Resolve-DepSource 'FETCHCONTENT_SOURCE_DIR_ZLIBNG' 'zlibng-src') 'LICENSE.md') (Join-Path $stage 'licenses\zlib-ng-LICENSE.md')
Copy-Item (Join-Path (Resolve-DepSource 'FETCHCONTENT_SOURCE_DIR_LZ4' 'lz4-src') 'lib\LICENSE') (Join-Path $stage 'licenses\lz4-LICENSE.txt')
Copy-Item (Join-Path (Resolve-DepSource 'FETCHCONTENT_SOURCE_DIR_ZSTD' 'zstd-src') 'LICENSE') (Join-Path $stage 'licenses\zstd-LICENSE.txt')

$zip = Join-Path $out "$name.zip"
if (Test-Path $zip) { Remove-Item $zip }
Compress-Archive -Path $stage -DestinationPath $zip
Write-Host "Package: $zip"
