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
    # Keep real process enumeration and window messages out of this test.
    $close = '[PulsaTrayWindow]::Close($running.Id)'
    if (!$stub.Contains($close)) { throw 'Could not isolate tray messages' }
    $stub = $stub.Replace($close, '(Request-TestClose $running.Id)')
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

    $session = [Diagnostics.Process]::GetCurrentProcess().SessionId
    $mock = @{ Running = $false; Closes = 0; Starts = 0; AllowClose = $true; FailStart = $false; Options = '' }
    function Get-Process($Name) {
        if ($Name -ne 'pulsa-tray') { throw 'Unexpected process request' }
        [pscustomobject]@{ Id = 1; SessionId = $session; Path = (Join-Path $root 'other\pulsa-tray.exe') }
        [pscustomobject]@{ Id = 2; SessionId = $session + 1; Path = $program }
        if (!$mock.Running) { return }
        $process = [pscustomobject]@{ Id = 3; SessionId = $session; Path = $program }
        $process | Add-Member ScriptMethod WaitForExit { return !$mock.Running }
        $process
    }
    function Get-CimInstance($ClassName, $Filter) {
        if ($ClassName -ne 'Win32_Process' -or $Filter -ne 'ProcessId = 3') { throw 'Wrong process' }
        @{ CommandLine = "`"$program`" $($mock.Options)" }
    }
    function Request-TestClose($processId) {
        if (!$mock.Running -or $processId -ne 3) { throw 'Wrong tray' }
        $mock.Closes++
        if ($mock.AllowClose) { $mock.Running = $false }
        return $true
    }
    function Start-Process($FilePath, $WorkingDirectory, $WindowStyle, $ArgumentList, [switch]$PassThru) {
        if ($FilePath -ne $program -or $WorkingDirectory -ne $destination -or
            [string]$ArgumentList -ne $mock.Options -or $mock.Running) { throw 'Wrong restart' }
        if ($mock.FailStart) { $mock.FailStart = $false; throw 'Restart failed' }
        if (!(Test-Path -LiteralPath $program)) { throw 'Missing tray on restart' }
        $mock.Running = $true
        $mock.Starts++
        if ($PassThru) {
            $started = [pscustomobject]@{}
            $started | Add-Member ScriptMethod WaitForExit { return $false }
            $started
        }
    }

    # Exercise the same entry point as the one-line command.
    $stub | Invoke-Expression | Out-Null
    $shell = New-Object -ComObject WScript.Shell
    foreach ($link in $menuLink, $startupLink) {
        if (!(Test-Path -LiteralPath $link) -or $shell.CreateShortcut($link).TargetPath -ne $program) {
            throw "First install did not create the expected shortcut at $link"
        }
    }
    if ([IO.File]::ReadAllText($program) -ne 'test payload') { throw 'Missing executable' }
    # Clearing the checkbox in Settings removes just the Startup shortcut.
    Remove-Item -LiteralPath $startupLink
    $stub | Invoke-Expression | Out-Null
    if (Test-Path -LiteralPath $startupLink) { throw 'An identical install re-enabled startup' }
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
    & $installer --version $tag | Out-Null
    if (Test-Path -LiteralPath $startupLink) { throw 'A repair re-enabled startup' }
    if ([IO.File]::ReadAllText($program) -ne 'new payload') { throw 'Update failed' }
    if ($mock.Starts -or $mock.Closes) { throw 'An update started a previously stopped tray' }

    $mock.Running = $true
    $stub | Invoke-Expression | Out-Null
    if ($mock.Closes) { throw 'An identical install interrupted the tray' }
    $tag = 'v1.2.4'
    Remove-Item -LiteralPath $download
    [IO.File]::WriteAllText((Join-Path $payload 'pulsa-tray.exe'), 'next release')
    [IO.Compression.ZipFile]::CreateFromDirectory($payload, $download)
    Write-TestManifest
    $locked = [IO.File]::Open((Join-Path $destination 'pulsa-settings.exe'), 'Open', 'Read', 'None')
    try {
        Assert-Rejection { & $installer } 'close Pulsa Settings'
    } finally { $locked.Dispose() }
    Assert-Rejection { & $installer --version v1.2.3 } 'Invalid Pulsa release signature'
    if ($mock.Closes) { throw 'Failed preflight interrupted the tray' }
    $mock.AllowClose = $false
    Assert-Rejection { & $installer } 'did not close'
    if ([IO.File]::ReadAllText($program) -ne 'new payload') { throw 'Replaced a running tray' }
    $mock.AllowClose = $true
    $mock.FailStart = $true
    Assert-Rejection { & $installer } 'Restart failed'
    if (!$mock.Running -or [IO.File]::ReadAllText($program) -ne 'new payload') { throw 'Rollback failed' }
    $mock.Options = "--config-dir `"$root\config dir`""
    $stub | Invoke-Expression | Out-Null
    if (!$mock.Running -or $mock.Closes -ne 3 -or $mock.Starts -ne 2 -or
        [IO.File]::ReadAllText($program) -ne 'next release') { throw 'Running tray update failed' }
    if (Test-Path -LiteralPath $startupLink) { throw 'A new version re-enabled startup' }
    $mock.Running = $false

    & $installer --autostart | Out-Null
    if ($shell.CreateShortcut($startupLink).TargetPath -ne $program) { throw 'Explicit startup request failed' }
    $tag = 'v1.2.5'
    Write-TestManifest
    $stub | Invoke-Expression | Out-Null
    if ($shell.CreateShortcut($startupLink).TargetPath -ne $program) { throw 'Lost startup preference' }

    $custom = $shell.CreateShortcut($startupLink)
    $custom.Arguments = '--config-dir custom'
    $custom.Save()
    Assert-Rejection { & $installer --uninstall } 'another shortcut'
    $custom.Arguments = ''
    $custom.Save()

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
