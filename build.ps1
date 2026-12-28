# Builds dist\canon-lbp1120-windows-x64.zip. Nothing is installed: every tool is
# downloaded from its official source, checked by SHA-256 and unpacked in .cache.
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = 'Tls12'
$root = $PSScriptRoot; $cache = "$root\.cache"; $build = "$root\build"; $dist = "$root\dist"
$out = "$dist\canon-lbp1120-windows-x64"

function Get-Tool($url, $sha) {
    $f = "$cache\" + ($url -split '/')[-1]
    if (-not (Test-Path $f)) { Write-Host "Downloading $url"; Invoke-WebRequest $url -OutFile $f -UseBasicParsing }
    if ((Get-FileHash $f -Algorithm SHA256).Hash -ne $sha) { throw "Bad checksum: $f" }
    $f
}
function Assert-Exit($what) { if ($LASTEXITCODE -ne 0) { throw "$what failed ($LASTEXITCODE)" } }

if (-not (Test-Path "$root\libcapt\libcapt")) { throw 'Missing submodule: git submodule update --init' }
New-Item -ItemType Directory -Force $cache, "$build\include" | Out-Null

# Tools
$zigZip = Get-Tool 'https://ziglang.org/download/0.17.1/zig-x86_64-windows-0.17.1.zip' 'b03f477a1943673e02aca0f570e8030dffd536ce1f45cbc4d3326ec31159562e'
$zig = "$cache\zig-x86_64-windows-0.17.1\zig.exe"
if (-not (Test-Path $zig)) { Expand-Archive $zigZip $cache -Force }
$gsExe = Get-Tool 'https://github.com/ArtifexSoftware/ghostpdl-downloads/releases/download/gs10081/gs10081w64.exe' 'e661bfbbbbbd3935a5b6f26dd5e5856e3b1434288178a1132be1cdd5fc28adb8'
$gs = "$cache\gs"
if (-not (Test-Path "$gs\bin\gswin64c.exe")) {
    # 7-Zip is only used to unpack the Ghostscript installer (administrative extraction, no install)
    $msi = Get-Tool 'https://github.com/ip7z/7zip/releases/download/26.06/7z2606-x64.msi' '6dc822569e777d9a3ecd5ffcbc22b55600af87e6c5d9810a64e8566cf5a4af9f'
    $p = Start-Process msiexec -ArgumentList '/a', "`"$msi`"", '/qn', "TARGETDIR=`"$cache\7zip`"" -Wait -PassThru
    if ($p.ExitCode) { throw "7-Zip extraction failed ($($p.ExitCode))" }
    $7z = (Get-ChildItem "$cache\7zip" -Recurse -Filter 7z.exe | Select-Object -First 1).FullName
    & $7z x $gsExe "-o$gs" -y | Out-Null; Assert-Exit 'Ghostscript extraction'
}

# Program
[IO.File]::WriteAllText("$build\include\Config.hpp", "#pragma once`n#define LIBCAPT_HAVE_BYTESWAP 1`n")
$src = @("$root\src\lbp1120.cpp") + (Get-ChildItem "$root\libcapt\libcapt" -Recurse -Filter *.cpp).FullName
& $zig c++ -target x86_64-windows-gnu -std=c++23 -O2 -Wall "-I$build\include" "-I$root\libcapt\libcapt" "-I$root\libcapt" `
    -municode -static -s $src -lsetupapi -lgdi32 -lws2_32 -lwtsapi32 -ladvapi32 -o "$build\lbp1120.exe"
Assert-Exit 'Compilation'

# Package
if (Test-Path $dist) { Remove-Item $dist -Recurse -Force }
New-Item -ItemType Directory -Force "$out\gs\bin", "$out\vcredist" | Out-Null
Copy-Item "$build\lbp1120.exe", "$root\installer\*.bat", "$root\LICENSE", "$root\THIRD_PARTY.md" $out
Copy-Item "$root\libcapt\LICENSE" "$out\LICENSE-libcapt.txt"
Copy-Item "$gs\bin\gswin64c.exe", "$gs\bin\gsdll64.dll" "$out\gs\bin"
Copy-Item "$gs\lib", "$gs\Resource", "$gs\iccprofiles" "$out\gs" -Recurse
Copy-Item "$gs\doc\COPYING" "$out\gs"
$vc = "$gs\vcredist_x64.exe"
if ((Get-AuthenticodeSignature $vc).Status -ne 'Valid') { throw 'vcredist signature is not valid' }
Copy-Item $vc "$out\vcredist"
Compress-Archive $out "$dist\canon-lbp1120-windows-x64.zip"
Write-Host "Done: $dist\canon-lbp1120-windows-x64.zip"
