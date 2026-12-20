# Builds the Windows settings prototype with clang and the Windows SDK. No CMake: one file, one command.
$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$out = Join-Path $here 'build'
New-Item -ItemType Directory -Force $out | Out-Null

$clang = (Get-Command clang++ -ErrorAction Stop).Source
$arguments = @(
    '-std=c++23', '-O2', '-Wall', '-Wextra', '-Wpedantic', '-Werror',
    '-DUNICODE', '-D_UNICODE',
    (Join-Path $here 'main.cpp'),
    '-o', (Join-Path $out 'pulsa-settings-prototype.exe'),
    '-luser32', '-lgdi32', '-lshell32', '-ladvapi32', '-lcomctl32', '-luxtheme',
    '-Xlinker', '/SUBSYSTEM:WINDOWS',
    # The request for version 6 of the common controls goes inside the executable.
    '-Xlinker', '/MANIFEST:EMBED'
)
& $clang @arguments
if ($LASTEXITCODE -ne 0) { throw "clang++ failed with exit code $LASTEXITCODE" }
Write-Output "built $(Join-Path $out 'pulsa-settings-prototype.exe')"
