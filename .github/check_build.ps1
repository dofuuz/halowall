# Checks the output of "build.cmd Release dist" (run from the repository root; needs build/dependents.txt from dumpbin).
$ErrorActionPreference = 'Stop'

$match = Select-String -Path CMakeLists.txt -Pattern '^project\(halowall VERSION (\d+\.\d+\.\d+)'
if (-not $match) { throw 'no project version in CMakeLists.txt' }
$version = $match.Matches[0].Groups[1].Value
$name = "halowall-$version-win64"

# Static CRT: no Visual C++ Redistributable or UCRT DLLs.
$dlls = @(Get-Content build/dependents.txt | Where-Object { $_ -match '^\s+\S+\.dll\s*$' } | ForEach-Object { $_.Trim() })
if (-not $dlls) { throw 'no DLLs found in build/dependents.txt' }
$crt = @($dlls | Where-Object { $_ -match '^(vcruntime|msvcp|msvcr|concrt|vcomp|ucrtbase|api-ms-win-crt)' })
if ($crt) { throw "depends on the C++ runtime: $crt" }

# Version resource (SignPath enforces the product name and version).
$info = (Get-Item build/Release/halowall.exe).VersionInfo
$expected = @{ ProductName = 'HaloWall'; ProductVersion = $version; FileVersion = $version; OriginalFilename = 'halowall.exe' }
foreach ($key in $expected.Keys) {
    if ($info.$key -ne $expected[$key]) { throw "${key}: '$($info.$key)', expected '$($expected[$key])'" }
}

# The zip and the folder it was made from.
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::OpenRead((Resolve-Path "dist/$name.zip").Path)
try { $zipped = @($zip.Entries | Where-Object Name | ForEach-Object FullName | Sort-Object) } finally { $zip.Dispose() }
$files = @('LICENSE.txt', 'README.txt', 'halowall.exe')
$want = @($files | ForEach-Object { "$name/$_" } | Sort-Object)
if (Compare-Object $want $zipped) { throw "zip contains: $zipped" }
if (Compare-Object $files @(Get-ChildItem "dist/$name" -Name)) { throw "dist/$name contains other files" }
$hash = { param($path) (Get-FileHash $path -Algorithm SHA256).Hash }
if ((& $hash build/Release/halowall.exe) -ne (& $hash "dist/$name/halowall.exe")) { throw 'dist has another exe than build' }

"$name ok, depends on: $($dlls -join ', ')"
if ($env:GITHUB_OUTPUT) { "name=$name" | Out-File $env:GITHUB_OUTPUT -Append -Encoding utf8 }
