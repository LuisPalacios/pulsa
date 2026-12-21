# Pulsa for Windows x64. Run from a file or pipe the bootstrap to Invoke-Expression.
# Usage: .\install.ps1 [--version vX.Y.Z] [--autostart] | --uninstall
& {
    $ErrorActionPreference = 'Stop'
    $TrustedKey = 'ssh-ed25519 AAAAC3NzaC1lZDI1NTE5AAAAIBNmJEAj33/oXqXX/fA6C8JvQk1ju0Jb5qD7K99qo2pK'
    $version = $null
    $autostart = $false
    $uninstall = $false
    for ($i = 0; $i -lt $args.Count; $i++) {
        switch -Regex ($args[$i]) {
            '^--?version$'   { $version = $args[++$i]; if (!$version) { throw 'Missing version' } }
            '^--?autostart$' { $autostart = $true }
            '^--?uninstall$' { $uninstall = $true }
            default { throw "Unknown option: $_" }
        }
    }

    $programs = Join-Path $env:LOCALAPPDATA 'Programs'
    $target = Join-Path $programs 'Pulsa'
    $menu = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs'
    $links = @((Join-Path $menu 'Pulsa.lnk'), (Join-Path $menu 'Startup\Pulsa.lnk'))
    $tray = Join-Path $target 'pulsa-tray.exe'
    $files = @('pulsa.exe', 'pulsa-tray.exe', 'pulsa-settings.exe', 'LICENSE', 'NOTICE')
    $marker = '.pulsa-install'
    function Remove-PulsaDirectory($directory) {
        foreach ($file in ($files + $marker)) {
            $path = Join-Path $directory $file
            if (Test-Path -LiteralPath $path) { [IO.File]::Delete($path) }
        }
        [IO.Directory]::Delete($directory)
    }

    $installed = Test-Path -LiteralPath $target
    if ($installed) {
        $folder = Get-Item -LiteralPath $target -Force
        if (!$folder.PSIsContainer -or ($folder.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
            !(Test-Path -LiteralPath (Join-Path $target $marker) -PathType Leaf)) {
            throw "Refusing to replace an unmanaged installation at $target"
        }
        foreach ($item in Get-ChildItem -LiteralPath $target -Force) {
            if ($item.PSIsContainer -or ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
                $item.Name -notin ($files + $marker)) {
                throw "Move unexpected item out of $target before continuing: $($item.Name)"
            }
        }
    }
    function Assert-PulsaAvailable($name) {
        $path = Join-Path $target $name
        if (![IO.File]::Exists($path)) { return }
        try {
            [IO.File]::Open($path, 'Open', 'ReadWrite', 'None').Dispose()
        } catch {
            if ($name -eq 'pulsa-settings.exe') { throw 'Save your changes and close Pulsa Settings, then try again.' }
            throw "Close Pulsa before updating or uninstalling. Cannot replace $name"
        }
    }

    # The tray owns a hidden top-level window. I ask only the installed copy in this
    # session to quit, using the same cleanup path as Quit in the tray menu.
    function Close-PulsaTray {
        $session = [Diagnostics.Process]::GetCurrentProcess().SessionId
        $running = Get-Process -Name pulsa-tray -ErrorAction SilentlyContinue |
            Where-Object { $_.SessionId -eq $session -and $_.Path -eq $tray }
        if (!$running) { return }
        if (@($running).Count -ne 1) { throw 'Close Pulsa before updating. Found multiple tray processes.' }
        $command = (Get-CimInstance Win32_Process -Filter "ProcessId = $($running.Id)").CommandLine
        $options = @{}
        if (!$command -or $command -notmatch '^\s*(?:"[^"]+"|[^"\s]+)(?:\s+--config-dir\s+("[^"]+"|[^"\s]+))?\s*$') {
            throw 'Close Pulsa before updating. Cannot safely restore the tray command.'
        }
        $folder = $Matches[1]
        if ($folder) {
            if ($folder.Trim('"') -notmatch '^(?:[a-z]:[\\/]|\\\\)') {
                throw 'Close Pulsa before updating. The configuration folder uses a relative path.'
            }
            $options.ArgumentList = "--config-dir $folder"
        }
        if (!('PulsaTrayWindow' -as [type])) {
            Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class PulsaTrayWindow {
    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr FindWindowW(string cls, string title);
    [DllImport("user32.dll")]
    static extern uint GetWindowThreadProcessId(IntPtr window, out uint pid);
    [DllImport("user32.dll")]
    static extern bool PostMessageW(IntPtr window, uint message, IntPtr wp, IntPtr lp);
    public static bool Close(uint pid) {
        IntPtr window = FindWindowW("PulsaTray", "Pulsa");
        uint owner;
        return window != IntPtr.Zero && GetWindowThreadProcessId(window, out owner) != 0 &&
               owner == pid && PostMessageW(window, 0x0010, IntPtr.Zero, IntPtr.Zero); // WM_CLOSE
    }
}
'@
        }
        if (![PulsaTrayWindow]::Close($running.Id) -or !$running.WaitForExit(10000)) {
            throw 'Pulsa did not close. Quit it from the tray and try again.'
        }
        return $options
    }
    $shell = New-Object -ComObject WScript.Shell
    foreach ($link in $links) {
        if (!(Test-Path -LiteralPath $link)) { continue }
        if ((Get-Item -LiteralPath $link -Force).Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Refusing to replace another shortcut at $link"
        }
        $existing = $shell.CreateShortcut($link)
        if ($existing.TargetPath -ne $tray -or $existing.Arguments) {
            throw "Refusing to replace another shortcut at $link"
        }
    }
    if ($uninstall) {
        if ($version -or $autostart) { throw 'Use --uninstall on its own' }
        if (!$installed) { return }
        foreach ($name in $files) { Assert-PulsaAvailable $name }
        foreach ($link in $links) {
            if (Test-Path -LiteralPath $link) { Remove-Item -LiteralPath $link }
        }
        Remove-PulsaDirectory $target
        Write-Output 'Removed Pulsa. Your configuration is unchanged.'
        return
    }

    if ($TrustedKey -notmatch '^ssh-ed25519 [A-Za-z0-9+/=]+$') { throw 'Missing release signing key' }
    if (![Environment]::Is64BitOperatingSystem) { throw 'Pulsa requires 64-bit Windows' }
    $keygen = (Get-Command ssh-keygen.exe -CommandType Application | Select-Object -First 1).Source
    $repo = 'LuisPalacios/pulsa'
    if (!$version) {
        $latest = Invoke-RestMethod -UseBasicParsing -Uri "https://api.github.com/repos/$repo/releases/latest"
        $version = $latest.tag_name
    }
    if ($version -isnot [string] -or $version -cnotmatch '\Av[0-9]+\.[0-9]+\.[0-9]+\z') {
        throw 'Expected a version like v1.2.3'
    }
    $url = "https://github.com/$repo/releases/download/$version"
    $archive = 'pulsa-windows-x64.zip'
    $work = [IO.Directory]::CreateDirectory((Join-Path $programs ([guid]::NewGuid().ToString()))).FullName
    try {
        $manifest = Join-Path $work 'checksums.sha256'
        $signers = Join-Path $work 'allowed_signers'
        $zip = Join-Path $work $archive
        foreach ($file in 'checksums.sha256', 'checksums.sha256.sig') {
            Invoke-WebRequest -UseBasicParsing -Uri "$url/$file" -OutFile (Join-Path $work $file)
        }

        # Write the exact signed bytes. Windows PowerShell pipelines add CRLF.
        [IO.File]::WriteAllText($signers, "pulsa-release $TrustedKey" + [char]10, [Text.Encoding]::ASCII)
        $bytes = [IO.File]::ReadAllBytes($manifest)
        $verify = New-Object Diagnostics.Process
        $verify.StartInfo.FileName = $keygen
        $verify.StartInfo.WorkingDirectory = $work
        $verify.StartInfo.Arguments = '-Y verify -f allowed_signers -I pulsa-release -n pulsa-release -s checksums.sha256.sig'
        $verify.StartInfo.UseShellExecute = $false
        $verify.StartInfo.RedirectStandardInput = $true
        $verify.StartInfo.RedirectStandardOutput = $true
        $verify.StartInfo.RedirectStandardError = $true
        try {
            [void]$verify.Start()
            $verify.BeginOutputReadLine()
            $verify.BeginErrorReadLine()
            $stream = $verify.StandardInput.BaseStream
            $prefix = [Text.Encoding]::ASCII.GetBytes("pulsa $version" + [char]10)
            $stream.Write($prefix, 0, $prefix.Length)
            $stream.Write($bytes, 0, $bytes.Length)
            $stream.Close()
            $verify.WaitForExit()
            if ($verify.ExitCode -ne 0) { throw 'Invalid Pulsa release signature. Check the release and your OpenSSH version.' }
        } finally {
            $verify.Dispose()
        }
        $entries = [regex]::Matches([Text.Encoding]::ASCII.GetString($bytes),
            '(?m)^([a-fA-F0-9]{64})  pulsa-windows-x64\.zip$')
        if ($entries.Count -ne 1) { throw "Expected one checksum for $archive" }
        Invoke-WebRequest -UseBasicParsing -Uri "$url/$archive" -OutFile $zip
        if ((Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash -ne $entries[0].Groups[1].Value) {
            throw 'Invalid Pulsa package checksum'
        }

        $stage = [IO.Directory]::CreateDirectory((Join-Path $work 'stage')).FullName
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $package = [IO.Compression.ZipFile]::OpenRead($zip)
        try {
            if ($package.Entries.Count -ne $files.Count) { throw 'Unexpected Pulsa package contents' }
            foreach ($name in $files) {
                $entry = $package.GetEntry($name)
                if (!$entry -or !$entry.Length) { throw "Missing or empty file in package: $name" }
                $path = Join-Path $stage $name
                [IO.Compression.ZipFileExtensions]::ExtractToFile($entry, $path)
                Unblock-File -LiteralPath $path
            }
        } finally {
            $package.Dispose()
        }
        [IO.File]::WriteAllText((Join-Path $stage $marker), $version)
        # A repeat install repairs the Start menu shortcut without interrupting an up-to-date tray.
        $same = $installed -and [IO.File]::ReadAllText((Join-Path $target $marker)) -ceq $version
        if ($same) {
            foreach ($name in $files) {
                $current = Join-Path $target $name
                if (![IO.File]::Exists($current)) { $same = $false; break }
                try {
                    $digest = (Get-FileHash -LiteralPath $current).Hash
                } catch {
                    throw "Close Pulsa before updating. Cannot read $name"
                }
                if ($digest -ne (Get-FileHash -LiteralPath (Join-Path $stage $name)).Hash) {
                    $same = $false
                    break
                }
            }
        }
        $restart = $null
        if (!$same) {
            if ($installed) {
                foreach ($name in $files) {
                    if ($name -ne 'pulsa-tray.exe') { Assert-PulsaAvailable $name }
                }
                $restart = Close-PulsaTray
            }
            # Keep the old copy outside the scratch directory until the new one starts.
            $previous = "$work.previous"
            try {
                if ($installed) {
                    Assert-PulsaAvailable 'pulsa-tray.exe'
                    [IO.Directory]::Move($target, $previous)
                }
                [IO.Directory]::Move($stage, $target)
                if ($null -ne $restart) {
                    $started = Start-Process -FilePath $tray -WorkingDirectory $target -WindowStyle Hidden -PassThru @restart
                    if ($started.WaitForExit(500)) { throw 'The updated Pulsa tray exited at startup.' }
                }
            } catch {
                if ([IO.Directory]::Exists($previous)) {
                    if ([IO.Directory]::Exists($target)) { [IO.Directory]::Move($target, $stage) }
                    [IO.Directory]::Move($previous, $target)
                }
                if ($null -ne $restart) {
                    Start-Process -FilePath $tray -WorkingDirectory $target -WindowStyle Hidden @restart
                }
                throw
            }
            if ($installed) { Remove-PulsaDirectory $previous }
        }
        foreach ($link in $links) {
            # I enable startup on first install. After that, a missing shortcut means the user opted out.
            if ($link -eq $links[1] -and $installed -and !$autostart) { continue }
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($link))
            $shortcut = $shell.CreateShortcut($link)
            $shortcut.TargetPath = $tray
            $shortcut.WorkingDirectory = $target
            $shortcut.Save()
        }
        if ($same) { Write-Output "Pulsa $version is already installed in $target." }
        elseif ($null -ne $restart) { Write-Output "Installed Pulsa $version in $target and restarted the tray." }
        else { Write-Output "Installed Pulsa $version in $target. Open Pulsa from the Start menu." }
    } finally {
        Remove-Item -LiteralPath $work -Recurse -Force
    }
} @args
