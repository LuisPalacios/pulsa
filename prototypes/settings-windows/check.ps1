# Scripted checks of the Windows settings prototype. It starts the prototype and works its form
# from outside the process, with the messages a person's clicks and keys would cause, then reads
# the form, the sites file and the log. A second part starts it from the tray prototype.
#
# The window really appears on the screen while the checks run, without taking the focus. A
# confirmation dialog appears twice and does take it, for an instant.
#
# It cannot stand in for a person: how the form looks, a real click, the keyboard under real
# hands and a screen reader are in the README as manual checks.
param(
    [string]$OutDir = (Join-Path $PSScriptRoot 'build\check')
)
$ErrorActionPreference = 'Stop'

Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class SettingsCheck {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lparam);

    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc proc, IntPtr lparam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr hwnd, StringBuilder text, int max);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hwnd, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr dialog, int id);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetNextDlgTabItem(IntPtr dialog, IntPtr control, bool previous);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wparam, StringBuilder lparam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wparam, string lparam);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hwnd, uint msg, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr menu);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetMenuStringW(IntPtr menu, uint item, StringBuilder text, int max, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr menu, int pos);

    // The visible top-level windows of one class that belong to one process.
    public static IntPtr[] WindowsOf(uint pid, string cls) {
        var found = new List<IntPtr>();
        EnumWindows((hwnd, l) => {
            uint owner; GetWindowThreadProcessId(hwnd, out owner);
            if (owner != pid || !IsWindowVisible(hwnd)) return true;
            var name = new StringBuilder(64); GetClassNameW(hwnd, name, 64);
            if (name.ToString() == cls) found.Add(hwnd);
            return true;
        }, IntPtr.Zero);
        return found.ToArray();
    }

    public static string Text(IntPtr hwnd) {
        int length = (int)SendMessageW(hwnd, 0x000E, IntPtr.Zero, IntPtr.Zero);  // WM_GETTEXTLENGTH
        var text = new StringBuilder(Math.Max(length, 0) + 256);
        SendMessageW(hwnd, 0x000D, (IntPtr)text.Capacity, text);                  // WM_GETTEXT
        return text.ToString();
    }

    public static string[] ListItems(IntPtr list) {
        int count = (int)SendMessageW(list, 0x018B, IntPtr.Zero, IntPtr.Zero);    // LB_GETCOUNT
        var items = new string[Math.Max(count, 0)];
        for (int i = 0; i < count; i++) {
            var text = new StringBuilder(256);
            SendMessageW(list, 0x0189, (IntPtr)i, text);                          // LB_GETTEXT
            items[i] = text.ToString();
        }
        return items;
    }

    public static string[] MenuItems(IntPtr menu) {
        int count = GetMenuItemCount(menu);
        var items = new string[Math.Max(count, 0)];
        for (int i = 0; i < count; i++) {
            var text = new StringBuilder(256);
            GetMenuStringW(menu, (uint)i, text, 256, 0x400);
            string label = text.Length == 0 ? "---" : text.ToString().Replace("\t", " | ");
            IntPtr sub = GetSubMenu(menu, i);
            if (sub != IntPtr.Zero) label += " > " + string.Join(", ", MenuItems(sub));
            items[i] = label;
        }
        return items;
    }
}
'@

$exe = Join-Path $PSScriptRoot 'build\pulsa-settings-prototype.exe'
$trayExe = Join-Path $PSScriptRoot '..\tray-windows\build\pulsa-tray-prototype.exe'
if (-not (Test-Path $exe)) { throw "build it first: $exe is missing" }
if (-not (Test-Path $trayExe)) { throw "build the tray prototype first: $trayExe is missing" }
if ($OutDir -match '[\s"]') { throw "the output folder must have no space in its path: $OutDir" }
New-Item -ItemType Directory -Force $OutDir | Out-Null

$ID = @{ List = 100; Add = 101; Remove = 102; Name = 110; Host = 111; Sequence = 112; Show = 113; Probe = 114; Status = 120; Save = 1; Close = 2 }
$tab = "`t"
$script:pass = 0
$script:fail = 0
function Expect([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { $script:pass++; Write-Output ("PASS  {0}  {1}" -f $name, $detail) }
    else { $script:fail++; Write-Output ("FAIL  {0}  {1}" -f $name, $detail) }
}
function WaitFor([scriptblock]$condition, [int]$timeoutMs = 4000) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        if (& $condition) { return $true }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $deadline)
    return $false
}
function LogHas([string]$file, [string]$pattern, [int]$timeoutMs = 4000) {
    return (WaitFor { Select-String -Path $file -Pattern $pattern -Quiet } $timeoutMs)
}
function LogCount([string]$file, [string]$pattern) { @(Select-String -Path $file -Pattern $pattern).Count }
function SiteLines([string]$file) { @(Get-Content -Path $file -Encoding utf8 | Where-Object { $_ -and -not $_.StartsWith('#') }) }
function WriteSites([string]$file) {
    # Invented sites on documentation addresses. Never a real host or a real port.
    $lines = @(
        "home-ssh${tab}host1.example.org${tab}7001/udp 7002/udp 7003/udp${tab}22/tcp",
        "lab-vpn${tab}192.0.2.10${tab}8001/tcp 8002/tcp${tab}",
        "office${tab}2001:db8::10${tab}9001/udp 9002/tcp 9003/udp${tab}443/tcp"
    )
    [System.IO.File]::WriteAllText($file, (($lines -join "`n") + "`n"), (New-Object System.Text.UTF8Encoding($false)))
}

# The form of one running prototype, worked from outside.
function Ctl([int]$id) { [SettingsCheck]::GetDlgItem($script:window, $id) }
function Text([int]$id) { [SettingsCheck]::Text((Ctl $id)) }
function SetText([int]$id, [string]$text) { [void][SettingsCheck]::SendMessageW((Ctl $id), 0x000C, [IntPtr]::Zero, $text) }  # WM_SETTEXT
function Command([int]$id, [int]$code = 0) {
    # What a click on the control sends to its window. It returns when the window has handled it.
    [void][SettingsCheck]::SendMessageW($script:window, 0x0111, [IntPtr](($code -shl 16) -bor $id), (Ctl $id))                # WM_COMMAND
}
function SelectSite([string]$name) {
    $index = [array]::IndexOf([SettingsCheck]::ListItems((Ctl $ID.List)), $name)
    [void][SettingsCheck]::SendMessageW((Ctl $ID.List), 0x0186, [IntPtr]$index, [IntPtr]::Zero)                                # LB_SETCURSEL
    Command $ID.List 1                                                                                                         # LBN_SELCHANGE
}
function SetShow([bool]$on) {
    [void][SettingsCheck]::SendMessageW((Ctl $ID.Show), 0x00F1, [IntPtr][int]$on, [IntPtr]::Zero)                              # BM_SETCHECK
    Command $ID.Show
}
function Fill([string]$name, [string]$hostName, [string]$sequence, [string]$probe) {
    SetText $ID.Name $name; SetText $ID.Host $hostName; SetText $ID.Sequence $sequence; SetText $ID.Probe $probe
}
function Key([int]$id, [int]$key) {
    [void][SettingsCheck]::PostMessageW((Ctl $id), 0x0100, [IntPtr]$key, [IntPtr]::Zero)                                       # WM_KEYDOWN
    [void][SettingsCheck]::PostMessageW((Ctl $id), 0x0101, [IntPtr]$key, [IntPtr]::Zero)                                       # WM_KEYUP
}
# Asks the window to draw itself into a picture. Nothing is copied from the screen, so the rest
# of the desktop is never in it. A session that cannot do it goes on without the picture.
function Picture([string]$name) {
    try {
        $rect = New-Object SettingsCheck+RECT
        [void][SettingsCheck]::GetWindowRect($script:window, [ref]$rect)
        $bitmap = New-Object System.Drawing.Bitmap(($rect.Right - $rect.Left), ($rect.Bottom - $rect.Top))
        $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
        $hdc = $graphics.GetHdc()
        $drawn = [SettingsCheck]::PrintWindow($script:window, $hdc, 2)  # PW_RENDERFULLCONTENT
        $graphics.ReleaseHdc($hdc)
        if ($drawn) { $bitmap.Save((Join-Path $OutDir $name), [System.Drawing.Imaging.ImageFormat]::Png) }
        $graphics.Dispose(); $bitmap.Dispose()
    } catch { }
}
function FindWindowOf($process) {
    $script:window = [IntPtr]::Zero
    [void](WaitFor { $found = [SettingsCheck]::WindowsOf([uint32]$process.Id, 'PulsaSettingsPrototype'); if ($found.Count -gt 0) { $script:window = $found[0] }; $found.Count -gt 0 })
    return ($script:window -ne [IntPtr]::Zero)
}
function AnswerRemove($process, [int]$button) {
    # The confirmation is a modal dialog, so the click is posted and the dialog answered apart.
    [void][SettingsCheck]::PostMessageW($script:window, 0x0111, [IntPtr]$ID.Remove, (Ctl $ID.Remove))
    $dialog = [IntPtr]::Zero
    [void](WaitFor { $found = [SettingsCheck]::WindowsOf([uint32]$process.Id, '#32770'); if ($found.Count -gt 0) { $script:dialogFound = $found[0] }; $found.Count -gt 0 })
    $dialog = $script:dialogFound
    if ($null -eq $dialog -or $dialog -eq [IntPtr]::Zero) { return $false }
    $question = [SettingsCheck]::Text([SettingsCheck]::GetDlgItem($dialog, 0xFFFF))
    [void][SettingsCheck]::SendMessageW($dialog, 0x0111, [IntPtr]$button, [IntPtr]::Zero)
    $script:dialogFound = [IntPtr]::Zero
    [void](WaitFor { [SettingsCheck]::WindowsOf([uint32]$process.Id, '#32770').Count -eq 0 })
    return ($question -match '^Remove ')
}

# --- part 1: the settings program by itself ----------------------------------------------------
Write-Output '== the settings program by itself'
$sites = Join-Path $OutDir 'sites.txt'
$log = Join-Path $OutDir 'settings.log'
WriteSites $sites
Set-Content -Path $log -Value '' -NoNewline
$secrets = '\b(7001|7002|7003|7100|7200|8001|8002|9001|9002|9003)\b|example\.org|192\.0\.2\.|2001:db8'

$proc = Start-Process -FilePath $exe -ArgumentList '--sites-file', "`"$sites`"", '--log', "`"$log`"", '--no-activate' -PassThru
try {
    Expect 'starts without elevation' (LogHas $log 'start: elevated=0 integrity=0x2000') ((Select-String -Path $log -Pattern 'start:').Line)
    Expect 'its window appears' (FindWindowOf $proc)
    Expect 'the controls are drawn with visual styles' (LogHas $log 'window: themed_controls=true')
    Expect 'does not take the focus when asked not to' ([SettingsCheck]::GetForegroundWindow() -ne $script:window)
    Expect 'lists the sites of the file' ((([SettingsCheck]::ListItems((Ctl $ID.List))) -join ',') -eq 'home-ssh,lab-vpn,office')

    $order = @(); $control = Ctl $ID.List
    for ($i = 0; $i -lt 12; $i++) {
        $order += [SettingsCheck]::GetDlgCtrlID($control)
        $control = [SettingsCheck]::GetNextDlgTabItem($script:window, $control, $false)
        if ($control -eq (Ctl $ID.List)) { break }
    }
    Expect 'the Tab key walks the form in reading order' (($order -join ',') -eq '100,101,102,110,111,112,113,114,1,2') ($order -join ',')

    SelectSite 'home-ssh'
    Expect 'choosing a site fills the form' ((Text $ID.Name) -eq 'home-ssh' -and (Text $ID.Host) -eq 'host1.example.org' -and (Text $ID.Probe) -eq '22/tcp')
    $hidden = Text $ID.Sequence
    Expect 'a hidden sequence cannot be read from another process' ($hidden -eq '') "read $($hidden.Length) characters"
    SetShow $true
    Expect 'the sequence shows when asked' ((Text $ID.Sequence) -eq '7001/udp 7002/udp 7003/udp')
    Picture 'form-shown.png'
    SetShow $false
    Picture 'form-hidden.png'
    Expect 'and hides again' ((Text $ID.Sequence) -eq '')

    SetText $ID.Host 'host2.example.org'
    Command $ID.Save
    Expect 'an edit is saved to the file' ((Text $ID.Status) -eq 'Saved.' -and (SiteLines $sites)[0] -eq "home-ssh${tab}host2.example.org${tab}7001/udp 7002/udp 7003/udp${tab}22/tcp") (Text $ID.Status)
    Expect 'the file is replaced whole: no temporary file is left' (-not (Test-Path "$sites.tmp"))

    Command $ID.Add
    Expect 'Add empties the form' ((Text $ID.Name) -eq '' -and (Text $ID.Host) -eq '')
    Fill 'extra' '192.0.2.20' '7100/udp   7200/tcp' ''
    Command $ID.Save
    Expect 'a new site is saved, with its sequence in one form' ((SiteLines $sites).Count -eq 4 -and (SiteLines $sites)[3] -eq "extra${tab}192.0.2.20${tab}7100/udp 7200/tcp${tab}")
    Expect 'the list follows' ((([SettingsCheck]::ListItems((Ctl $ID.List))) -join ',') -eq 'home-ssh,lab-vpn,office,extra')

    $before = Get-FileHash $sites
    Command $ID.Add
    Fill 'office' '192.0.2.30' '7100/udp' ''
    Command $ID.Save
    Expect 'a name that exists is refused' ((Text $ID.Status) -match 'already exists') (Text $ID.Status)
    Fill 'Bad Name' '192.0.2.30' '7100/udp' ''
    Command $ID.Save
    Expect 'a name outside the allowed characters is refused' ((Text $ID.Status) -match '^Name:') (Text $ID.Status)
    Fill 'bad' '192.0.2.30' '7001 7002/udp' ''
    Command $ID.Save
    Expect 'a step without a protocol is refused, and the message names the step' ((Text $ID.Status) -match 'step 1') (Text $ID.Status)
    Fill 'bad' '192.0.2.30' '7001/udp 70000/tcp' ''
    Command $ID.Save
    Picture 'form-refused.png'
    Expect 'a port out of range is refused, and the message names the step' ((Text $ID.Status) -match 'step 2') (Text $ID.Status)
    Fill 'bad' '192.0.2.30' '7001/udp' '53/udp'
    Command $ID.Save
    Expect 'a probe that is not TCP is refused' ((Text $ID.Status) -match '^Probe:') (Text $ID.Status)
    Expect 'a refused form changes nothing in the file' ((Get-FileHash $sites).Hash -eq $before.Hash)

    SelectSite 'lab-vpn'
    $asked = AnswerRemove $proc 7   # No
    Expect 'Remove asks first, and No keeps the site' ($asked -and (SiteLines $sites).Count -eq 4)
    SelectSite 'lab-vpn'
    $asked = AnswerRemove $proc 6   # Yes
    Expect 'Yes removes it' ($asked -and (WaitFor { (SiteLines $sites).Count -eq 3 }) -and -not ((SiteLines $sites) -match '^lab-vpn'))

    $rect = New-Object SettingsCheck+RECT
    [void][SettingsCheck]::GetWindowRect((Ctl $ID.Name), [ref]$rect); $width100 = $rect.Right - $rect.Left
    $send = Start-Process -FilePath $exe -ArgumentList '--send', '"dpi 144"' -Wait -PassThru
    [void][SettingsCheck]::GetWindowRect((Ctl $ID.Name), [ref]$rect); $width150 = $rect.Right - $rect.Left
    Picture 'form-150.png'
    Expect 'the form is laid out again for 150 %' ($send.ExitCode -eq 0 -and $width150 -eq [int]($width100 * 1.5)) "a field goes from $width100 to $width150 pixels"
    [void](Start-Process -FilePath $exe -ArgumentList '--send', '"dpi 0"' -Wait -PassThru)

    $second = Start-Process -FilePath $exe -ArgumentList '--sites-file', "`"$sites`"", '--no-activate' -PassThru
    $left = $second.WaitForExit(4000)
    Expect 'a second copy hands over to the first and leaves' ($left -and $second.ExitCode -eq 3 -and (LogHas $log 'instance: a second copy asked for the window')) "exit code $($second.ExitCode)"
    Expect 'there is still one window' ([SettingsCheck]::WindowsOf([uint32]$proc.Id, 'PulsaSettingsPrototype').Count -eq 1)

    SelectSite 'office'
    SetText $ID.Host '2001:db8::20'
    $saved = LogCount $log 'site: saved'
    Key $ID.Host 0x0D   # Enter
    Expect 'Enter saves' ((WaitFor { (LogCount $log 'site: saved') -gt $saved }) -and ((SiteLines $sites) -match "^office${tab}2001:db8::20${tab}").Count -eq 1)

    Key $ID.Host 0x1B   # Escape
    $exited = $proc.WaitForExit(4000)
    Expect 'Escape closes the window, and the program ends' ($exited -and $proc.ExitCode -eq 0 -and (LogHas $log 'stop: closed'))
}
finally {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
}
Expect 'the log names sites and holds no host and no port' ((LogCount $log $secrets) -eq 0 -and (LogCount $log 'site: saved name=extra steps=2') -eq 1)

# --- part 2: started from the tray -----------------------------------------------------------
Write-Output ''
Write-Output '== started from the tray'
$sites2 = Join-Path $OutDir 'sites-tray.txt'
$trayLog = Join-Path $OutDir 'tray.log'
$log2 = Join-Path $OutDir 'settings-from-tray.log'
WriteSites $sites2
Set-Content -Path $trayLog -Value '' -NoNewline
Set-Content -Path $log2 -Value '' -NoNewline
function TraySend([string]$command) {
    $p = Start-Process -FilePath $trayExe -ArgumentList '--send', "`"$command`"" -Wait -PassThru
    if ($p.ExitCode -ne 0) { throw "tray command '$command' failed with exit code $($p.ExitCode)" }
}
function SettingsProcesses() { @(Get-Process -Name 'pulsa-settings-prototype' -ErrorAction SilentlyContinue) }

$tray = Start-Process -FilePath $trayExe -PassThru -ArgumentList '--log', "`"$trayLog`"", '--sites-file', "`"$sites2`"", '--settings', "`"$exe`"", '--settings-args', "`"--no-activate --log $log2`""
try {
    Expect 'the tray takes its sites from the file' (LogHas $trayLog 'sites: loaded count=3 from the file')

    TraySend 'menu'
    $popup = [IntPtr]::Zero
    [void](WaitFor { $found = [SettingsCheck]::WindowsOf([uint32]$tray.Id, '#32768'); if ($found.Count -gt 0) { $script:popupFound = $found[0] }; $found.Count -gt 0 })
    $popup = $script:popupFound
    Start-Sleep -Milliseconds 300
    $items = [SettingsCheck]::MenuItems([SettingsCheck]::SendMessageW($popup, 0x01E1, [IntPtr]::Zero, [IntPtr]::Zero))  # MN_GETHMENU
    $settingsAt = [array]::IndexOf($items, "Settings$([char]0x2026)")
    Expect 'the tray menu has a Settings entry' ($settingsAt -ge 0) ($items -join ' / ')
    # Down once per entry down to Settings, separators not counted, then Enter: the keyboard chooses it.
    $downs = @($items[0..$settingsAt] | Where-Object { $_ -ne '---' }).Count
    foreach ($key in (@(0x28) * $downs + 0x0D)) {
        [void][SettingsCheck]::PostMessageW($popup, 0x0100, [IntPtr]$key, [IntPtr]::Zero)
        [void][SettingsCheck]::PostMessageW($popup, 0x0101, [IntPtr]$key, [IntPtr]::Zero)
        Start-Sleep -Milliseconds 200
    }
    Expect 'choosing it starts the settings program' ((LogHas $trayLog 'menu: closed command=5') -and (LogHas $trayLog 'settings: started waiting=1'))
    [void](WaitFor { (SettingsProcesses).Count -eq 1 })
    $child = (SettingsProcesses) | Select-Object -First 1
    Expect 'as a process of its own, with its own window' ($null -ne $child -and $child.Id -ne $tray.Id -and (FindWindowOf $child))
    Expect 'on the same file' ((([SettingsCheck]::ListItems((Ctl $ID.List))) -join ',') -eq 'home-ssh,lab-vpn,office')

    TraySend 'open home-ssh'
    Expect 'the tray keeps working while the window is open' (LogHas $trayLog 'home-ssh -> open')

    TraySend 'settings'
    Expect 'asking again starts no second window' ((LogHas $trayLog 'settings: already running') -and (LogHas $log2 'instance: a second copy asked for the window') -and (WaitFor { (SettingsProcesses).Count -eq 1 }))

    Command $ID.Add
    Fill 'garage' '192.0.2.40' '7100/udp 7200/udp' ''
    Command $ID.Save
    SelectSite 'lab-vpn'
    [void](AnswerRemove $child 6)
    [void][SettingsCheck]::PostMessageW($script:window, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)  # WM_CLOSE
    Expect 'the tray sees the settings program end' (LogHas $trayLog 'settings: ended exit=0')
    Expect 'and reloads the sites: one added, one removed' (LogHas $trayLog 'sites: reloaded count=3 added=1 removed=1')
    Expect 'a site that stayed keeps its state' (LogHas $trayLog 'icon: state=open .*1 open, 0 closed, 2 unknown')

    TraySend 'menu'
    $script:popupFound = [IntPtr]::Zero
    [void](WaitFor { $found = [SettingsCheck]::WindowsOf([uint32]$tray.Id, '#32768'); if ($found.Count -gt 0) { $script:popupFound = $found[0] }; $found.Count -gt 0 })
    Start-Sleep -Milliseconds 300
    $items = [SettingsCheck]::MenuItems([SettingsCheck]::SendMessageW($script:popupFound, 0x01E1, [IntPtr]::Zero, [IntPtr]::Zero))
    Expect 'the menu shows the edited list' ((($items -join "`n") -match 'garage \| unknown') -and (($items -join "`n") -notmatch 'lab-vpn') -and (($items -join "`n") -match 'home-ssh \| open')) ($items -join ' / ')
    [void][SettingsCheck]::PostMessageW($script:popupFound, 0x0100, [IntPtr]0x1B, [IntPtr]::Zero)
    [void](LogHas $trayLog 'menu: closed command=0')

    TraySend 'quit'
    Expect 'the tray quits' ($tray.WaitForExit(4000))
}
finally {
    if (-not $tray.HasExited) { Stop-Process -Id $tray.Id -Force }
    # Only a settings program that this script's tray started, never another one.
    if ($null -ne $child -and -not $child.HasExited) { Stop-Process -Id $child.Id -Force }
}
Expect 'neither log holds a host or a port' (((LogCount $trayLog $secrets) + (LogCount $log2 $secrets)) -eq 0)

Write-Output ''
Write-Output ("{0} passed, {1} failed" -f $script:pass, $script:fail)
if ($script:fail -gt 0) { exit 1 }
