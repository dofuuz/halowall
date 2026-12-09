# Checks the output of "build.cmd Release dist" and "build.cmd Release package" (run from the repository root; needs build/dependents.txt from dumpbin).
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

# The Store package: same exe, identity version X.Y.Z.0 (the Store needs revision 0), resources indexed.
$msix = "halowall-$version-x64.msix"
$pkg = [IO.Compression.ZipFile]::OpenRead((Resolve-Path "dist/$msix").Path)
try {
    $entries = @($pkg.Entries | ForEach-Object FullName)
    foreach ($entry in 'halowall.exe', 'AppxManifest.xml', 'resources.pri', 'README.txt', 'LICENSE.txt') {
        if ($entry -notin $entries) { throw "${msix}: no $entry" }
    }
    if ('AppxSignature.p7x' -in $entries) { throw "${msix} is signed; the Store signs it" }
    $reader = New-Object IO.StreamReader($pkg.GetEntry('AppxManifest.xml').Open())
    try { [xml]$manifest = $reader.ReadToEnd() } finally { $reader.Dispose() }
    $sha = [Security.Cryptography.SHA256]::Create()
    $stream = $pkg.GetEntry('halowall.exe').Open()
    try { $packedHash = -join ($sha.ComputeHash($stream) | ForEach-Object { $_.ToString('X2') }) } finally { $stream.Dispose() }
} finally { $pkg.Dispose() }
$identity = $manifest.Package.Identity
if ($identity.Version -ne "$version.0") { throw "${msix}: version $($identity.Version), expected $version.0" }
if ($identity.ProcessorArchitecture -ne 'x64') { throw "${msix}: architecture $($identity.ProcessorArchitecture)" }
if ($packedHash -ne (& $hash build/Release/halowall.exe)) { throw "$msix has another exe than build" }

"$name ok, $msix ok ($($identity.Name) $($identity.Version)), depends on: $($dlls -join ', ')"
if ($env:GITHUB_OUTPUT) { "name=$name", "msix=$msix" | Out-File $env:GITHUB_OUTPUT -Append -Encoding utf8 }
