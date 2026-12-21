# Run offline with powershell.exe or pwsh. I replace the public key in a temporary
# script block, fake the two web cmdlets and redirect both user directories.
$ErrorActionPreference = 'Stop'
$root = Join-Path ([IO.Path]::GetTempPath()) ('pulsa test ' + [guid]::NewGuid())
$local = $env:LOCALAPPDATA
$roaming = $env:APPDATA
$tag = 'v1.2.3'
$asset = 'pulsa-windows-x64.zip'
$release = Join-Path $root 'release'
$download = Join-Path $release $asset

function Invoke-RestMethod([switch]$UseBasicParsing, $Uri) {
    if ($Uri -cne 'https://api.github.com/repos/LuisPalacios/pulsa/releases/latest') { throw 'Unexpected API call' }
    return @{tag_name = $tag}
}

function Invoke-WebRequest([switch]$UseBasicParsing, $Uri, $OutFile) {
    if ($Uri -cnotmatch '^https://github\.com/LuisPalacios/pulsa/releases/download/v[0-9.]+/([^/]+)$') {
        throw 'Unexpected download'
    }
    [IO.File]::Copy((Join-Path $release $Matches[1]), $OutFile)
}

function Write-TestManifest([int]$Copies = 1) {
    $digest = (Get-FileHash -LiteralPath $download -Algorithm SHA256).Hash.ToLowerInvariant()
    $line = ("$digest  $asset" + [char]10) * $Copies
    [IO.File]::WriteAllText((Join-Path $release 'checksums.sha256'), $line)
    [IO.File]::WriteAllText($message, "pulsa $tag" + [char]10 + $line)
    & ssh-keygen.exe -q -Y sign -f $fixtureKey -n pulsa-release $message
    if ($LASTEXITCODE) { throw 'Fixture signing failed' }
    Move-Item -LiteralPath "$message.sig" -Destination (Join-Path $release 'checksums.sha256.sig') -Force
}

function Assert-Rejection([scriptblock]$Action, [string]$Expected) {
    try { & $Action } catch {
        if ($_.Exception.Message -like "*$Expected*") { return }
        throw
    }
    throw "Expected installer error containing '$Expected'"
}

try {
    [void][IO.Directory]::CreateDirectory($release)
    $fixtureKey = Join-Path $root 'fixture'
    $message = Join-Path $root 'message'
    $generate = Start-Process ssh-keygen.exe -ArgumentList "-q -t ed25519 -N """" -f ""$fixtureKey""" -Wait -PassThru -WindowStyle Hidden
    if ($generate.ExitCode) { throw 'Fixture key generation failed' }
    $public = (([IO.File]::ReadAllText("$fixtureKey.pub") -split '\s+')[0..1] -join ' ')
    $source = [IO.File]::ReadAllText((Join-Path $PSScriptRoot 'install.ps1'))
    $stub = $source -replace '(?m)^ +\$TrustedKey = ''[^'']+''', ('    $TrustedKey = ''' + $public + '''')
    if ($stub -eq $source) { throw 'Could not set the fixture public key' }
    $installer = [scriptblock]::Create($stub)
    $env:LOCALAPPDATA = Join-Path $root 'local'
    $env:APPDATA = Join-Path $root 'roaming'
    $destination = Join-Path $env:LOCALAPPDATA 'Programs\Pulsa'
    $program = Join-Path $destination 'pulsa-tray.exe'
    $startMenu = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs'
    $menuLink = Join-Path $startMenu 'Pulsa.lnk'
    $startupLink = Join-Path $startMenu 'Startup\Pulsa.lnk'
    $payload = [IO.Directory]::CreateDirectory((Join-Path $root 'payload')).FullName
    foreach ($filename in 'pulsa.exe', 'pulsa-tray.exe', 'pulsa-settings.exe', 'LICENSE', 'NOTICE') {
        [IO.File]::WriteAllText((Join-Path $payload $filename), 'test payload')
    }
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    [IO.Compression.ZipFile]::CreateFromDirectory($payload, $download)
    Write-TestManifest

    # Exercise the same entry point as the one-line command.
    $stub | Invoke-Expression | Out-Null
    if (!(Test-Path -LiteralPath $menuLink) -or (Test-Path -LiteralPath $startupLink)) { throw 'Unexpected shortcuts' }
    if ([IO.File]::ReadAllText($program) -ne 'test payload') { throw 'Missing executable' }
    Assert-Rejection { & $installer --version '../test' } 'Expected a version'
    Assert-Rejection { & $installer --version v1.2.4 } 'Invalid Pulsa release signature'
    [IO.File]::AppendAllText($download, 'corruption')
    Assert-Rejection { & $installer } 'Invalid Pulsa package checksum'
    if ([IO.File]::ReadAllText($program) -ne 'test payload') { throw 'Bad update changed the installation' }

    Remove-Item -LiteralPath $download
    [IO.File]::WriteAllText((Join-Path $payload 'pulsa-tray.exe'), 'new payload')
    [IO.Compression.ZipFile]::CreateFromDirectory($payload, $download)
    Write-TestManifest 2
    Assert-Rejection { & $installer } 'Expected one checksum'
    Write-TestManifest
    & $installer --version $tag --autostart | Out-Null
    $shell = New-Object -ComObject WScript.Shell
    if ($shell.CreateShortcut($startupLink).TargetPath -ne $program) { throw 'Unexpected startup target' }
    if ([IO.File]::ReadAllText($program) -ne 'new payload') { throw 'Update failed' }

    $locked = [IO.File]::Open($program, 'Open', 'Read', 'None')
    try {
        Assert-Rejection { & $installer --uninstall } 'Close Pulsa'
        Assert-Rejection { & $installer } 'Close Pulsa'
        if (!(Test-Path -LiteralPath $startupLink)) { throw 'Lost startup shortcut on failure' }
    } finally { $locked.Dispose() }

    Remove-Item -LiteralPath $download
    Remove-Item -LiteralPath (Join-Path $payload 'pulsa-settings.exe')
    [IO.Compression.ZipFile]::CreateFromDirectory($payload, $download)
    Write-TestManifest
    Assert-Rejection { & $installer } 'Unexpected Pulsa package contents'
    if (![IO.File]::Exists((Join-Path $destination 'pulsa-settings.exe'))) { throw 'Lost settings app on failure' }

    $unknown = Join-Path $destination 'unrelated.txt'
    [IO.File]::WriteAllText($unknown, 'mine')
    Assert-Rejection { & $installer -Uninstall } 'unexpected item'
    if ([IO.File]::ReadAllText($unknown) -ne 'mine') { throw 'Deleted unrelated file' }
    Remove-Item -LiteralPath $unknown
    & $installer --uninstall | Out-Null
    foreach ($path in $destination, $menuLink, $startupLink) {
        if (Test-Path -LiteralPath $path) { throw "Uninstall left $path" }
    }
    [void][IO.Directory]::CreateDirectory($destination)
    Assert-Rejection { & $installer --uninstall } 'unmanaged installation'
    'Windows installer tests passed'
} finally {
    $env:LOCALAPPDATA = $local
    $env:APPDATA = $roaming
    Remove-Item -LiteralPath $root -Recurse -Force
}
