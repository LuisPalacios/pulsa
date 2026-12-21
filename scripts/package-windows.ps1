# Package the x64 Visual Studio Release build and test the extracted archive.
param(
    [Parameter(Mandatory)][string]$BuildDir,
    [Parameter(Mandatory)][string]$OutputDir,
    [Parameter(Mandatory)][string]$Version,
    [Parameter(Mandatory)][string]$Commit
)
$ErrorActionPreference = 'Stop'
if ($Version -cnotmatch '\Av[0-9]+\.[0-9]+\.[0-9]+\z' -or $Commit -cnotmatch '\A[0-9a-f]{40}\z') {
    throw 'Expected a vX.Y.Z release version and a full Git commit ID'
}

$files = @(
    (Join-Path $BuildDir 'src/cli/Release/pulsa.exe')
    (Join-Path $BuildDir 'src/tray/Release/pulsa-tray.exe')
    (Join-Path $BuildDir 'src/tray/Release/pulsa-settings.exe')
    (Join-Path $PSScriptRoot '../LICENSE')
    (Join-Path $PSScriptRoot '../NOTICE')
)
$out = [IO.Path]::GetFullPath($OutputDir, $PWD.Path)
$asset = Join-Path $out 'pulsa-windows-x64.zip'
$work = Join-Path $out ([guid]::NewGuid().ToString())
$zip = Join-Path $work 'package.zip'
$check = Join-Path $work 'extracted'
[void][IO.Directory]::CreateDirectory($work)
try {
    Compress-Archive -LiteralPath $files -DestinationPath $zip
    Expand-Archive -LiteralPath $zip -DestinationPath $check
    if (@(Get-ChildItem -LiteralPath $check -Force).Count -ne $files.Count) {
        throw 'Unexpected Windows package contents'
    }
    foreach ($source in $files) {
        $file = Join-Path $check ([IO.Path]::GetFileName($source))
        if ((Get-FileHash -LiteralPath $file).Hash -ne (Get-FileHash -LiteralPath $source).Hash) {
            throw "Package content mismatch for $file"
        }
        if ($file.EndsWith('.exe')) {
            if (![Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($file)).Contains("Pulsa $Version $Commit")) {
                throw "Missing build identity in $file"
            }
            $pe = [System.Reflection.PortableExecutable.PEReader]::new([IO.File]::OpenRead($file))
            try {
                if ($pe.PEHeaders.CoffHeader.Machine -ne 'Amd64') { throw "Expected an x64 executable at $file" }
            } finally {
                $pe.Dispose()
            }
        }
    }
    [string]$stamp = & (Join-Path $check 'pulsa.exe') --version
    if ($LASTEXITCODE -ne 0 -or $stamp -cne "pulsa $Version ($($Commit.Substring(0, 7)))") {
        throw "Unexpected version in the extracted package: $stamp"
    }
    [IO.File]::Move($zip, $asset, $true)
    Write-Output "Verified $asset for $stamp"
} finally {
    Remove-Item -LiteralPath $work -Recurse -Force
}
