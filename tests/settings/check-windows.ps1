# Scripted checks of pulsa-settings on Windows. It starts the real program on a throwaway
# configuration folder and works its form from outside the process, with the messages a person's
# clicks and keys would cause, then reads the form and the files. A second part starts it from the
# tray's "Settings" entry and reads what the tray does when the window closes.
#
# The window really appears while the checks run. It needs an interactive desktop session, so the gate
# does not run it. How the form looks, a real click, the keyboard under real hands and a screen reader
# stay manual. -StartupOnly checks login shortcuts in an isolated profile without launching a tray.
param(
    [string]$Build = (Join-Path $PSScriptRoot '..\..\build\health'),
    [switch]$StartupOnly
)
$ErrorActionPreference = 'Stop'

Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class SettingsCheck {
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lparam);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc proc, IntPtr lparam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr hwnd, StringBuilder text, int max);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr dialog, int id);
    [DllImport("user32.dll")] public static extern int GetDlgCtrlID(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr GetNextDlgTabItem(IntPtr dialog, IntPtr control, bool previous);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wparam, StringBuilder lparam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wparam, string lparam);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hwnd, uint msg, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr menu);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetMenuStringW(IntPtr menu, uint item, StringBuilder text, int max, uint flags);

    [StructLayout(LayoutKind.Sequential)] public struct Rect { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct Placement {
        public int Length, Flags, ShowCmd, MinX, MinY, MaxX, MaxY;
        public Rect Normal;
    }
    [DllImport("user32.dll")] public static extern bool GetWindowPlacement(IntPtr hwnd, ref Placement placement);
    [DllImport("user32.dll")] public static extern bool SetWindowPlacement(IntPtr hwnd, ref Placement placement);

    // Where the window sits, as the top left of its normal place: what the program saves.
    public static string TopLeft(IntPtr hwnd) {
        var p = new Placement(); p.Length = Marshal.SizeOf(p);
        GetWindowPlacement(hwnd, ref p);
        return p.Normal.Left + "," + p.Normal.Top;
    }

    // Moves the window as a drag of its title bar would, keeping its size.
    public static void MoveTo(IntPtr hwnd, int left, int top) {
        var p = new Placement(); p.Length = Marshal.SizeOf(p);
        GetWindowPlacement(hwnd, ref p);
        p.Normal.Right += left - p.Normal.Left; p.Normal.Bottom += top - p.Normal.Top;
        p.Normal.Left = left; p.Normal.Top = top; p.ShowCmd = 1;  // SW_SHOWNORMAL
        SetWindowPlacement(hwnd, ref p);
    }

    // The visible top-level windows of one class; of one process, or of any when pid is 0.
    public static IntPtr[] WindowsOf(uint pid, string cls, bool visible) {
        var found = new List<IntPtr>();
        EnumWindows((hwnd, l) => {
            uint owner; GetWindowThreadProcessId(hwnd, out owner);
            if ((pid != 0 && owner != pid) || (visible && !IsWindowVisible(hwnd))) return true;
            var name = new StringBuilder(64); GetClassNameW(hwnd, name, 64);
            if (name.ToString() == cls) found.Add(hwnd);
            return true;
        }, IntPtr.Zero);
        return found.ToArray();
    }

    public static uint ProcessOf(IntPtr hwnd) { uint pid; GetWindowThreadProcessId(hwnd, out pid); return pid; }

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
            items[i] = text.Length == 0 ? "---" : text.ToString().Replace("\t", " | ");
        }
        return items;
    }
}
'@

$settings = Join-Path $Build 'src\tray\Release\pulsa-settings.exe'
$tray = Join-Path $Build 'src\tray\Release\pulsa-tray.exe'
$cli = Join-Path $Build 'src\cli\Release\pulsa.exe'
$fakeGh = Join-Path $Build 'tests\Release\fake-gh.exe'
$required = if ($StartupOnly) { $settings, $tray } else { $settings, $tray, $cli, $fakeGh }
foreach ($exe in $required) { if (-not (Test-Path $exe)) { throw "build it first: $exe is missing" } }
if ((Get-Process -Name 'pulsa-settings' -ErrorAction SilentlyContinue) -or
    (!$StartupOnly -and (Get-Process -Name 'pulsa-tray' -ErrorAction SilentlyContinue))) {
    throw 'close pulsa-settings and pulsa-tray first: each lets one copy run per session'
}

# The window's last position lives in the user's registry. The checks set their own and put the
# person's back at the end.
$placeKey = 'HKCU:\Software\Pulsa'
$placeValue = 'Settings window'
$savedPlace = (Get-ItemProperty -Path $placeKey -Name $placeValue -ErrorAction SilentlyContinue).$placeValue
function Restore-WindowPlace {
    if ($null -ne $savedPlace) {
        Set-ItemProperty -Path $placeKey -Name $placeValue -Value $savedPlace -Type Binary
    } else {
        Remove-ItemProperty -Path $placeKey -Name $placeValue -ErrorAction SilentlyContinue
    }
}

$ID = @{ List = 100; Add = 101; Remove = 102; Name = 110; Host = 111; Open = 112; Close = 113; Show = 114; Probe = 115; Status = 120; Account = 130; Link = 131; SaveSource = 132; Sources = 140; NewSource = 141; RemoveSource = 142; SourceStatus = 143; Save = 1; Cancel = 2 }
$ID.Startup = 150
$ID.StartupStatus = 151
$script:pass = 0
$script:fail = 0
function Expect([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { $script:pass++; Write-Output ("PASS  {0}  {1}" -f $name, $detail) }
    else { $script:fail++; Write-Output ("FAIL  {0}  {1}" -f $name, $detail) }
}
function Until([scriptblock]$condition, [int]$timeoutMs = 5000) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        if (& $condition) { return $true }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $deadline)
    return $false
}
function Read([string]$path) { if (Test-Path $path) { [System.IO.File]::ReadAllText($path) } else { '' } }

function Ctl([int]$id) { [SettingsCheck]::GetDlgItem($script:window, $id) }
function Text([int]$id) { [SettingsCheck]::Text((Ctl $id)) }
function SetText([int]$id, [string]$text) { [void][SettingsCheck]::SendMessageW((Ctl $id), 0x000C, [IntPtr]::Zero, $text) }  # WM_SETTEXT
function Command([int]$id, [int]$code = 0) {
    # What a click on the control sends to its window. It returns when the window has handled it.
    [void][SettingsCheck]::SendMessageW($script:window, 0x0111, [IntPtr](($code -shl 16) -bor $id), (Ctl $id))  # WM_COMMAND
}
function Items() { [SettingsCheck]::ListItems((Ctl $ID.List)) }
function SelectSite([string]$label) {
    $index = [array]::IndexOf((Items), $label)
    [void][SettingsCheck]::SendMessageW((Ctl $ID.List), 0x0186, [IntPtr]$index, [IntPtr]::Zero)  # LB_SETCURSEL
    Command $ID.List 1                                                                           # LBN_SELCHANGE
}
function Fill([string]$name, [string]$hostName, [string]$open, [string]$close, [string]$probe) {
    SetText $ID.Name $name; SetText $ID.Host $hostName; SetText $ID.Open $open; SetText $ID.Close $close; SetText $ID.Probe $probe
}
function Key([int]$id, [int]$key) {
    [void][SettingsCheck]::PostMessageW((Ctl $id), 0x0100, [IntPtr]$key, [IntPtr]::Zero)  # WM_KEYDOWN
    [void][SettingsCheck]::PostMessageW((Ctl $id), 0x0101, [IntPtr]$key, [IntPtr]::Zero)  # WM_KEYUP
}
function FindWindowOf([uint32]$processId, [bool]$visible = $true) {
    $script:window = [IntPtr]::Zero
    [void](Until { $found = [SettingsCheck]::WindowsOf($processId, 'PulsaSettings', $visible); if ($found.Count -gt 0) { $script:window = $found[0] }; $found.Count -gt 0 })
    return ($script:window -ne [IntPtr]::Zero)
}
function AnswerRemove([uint32]$processId, [int]$button, [int]$id = $ID.Remove) {
    # The confirmation is modal, so the click is posted and the dialog answered apart.
    [void][SettingsCheck]::PostMessageW($script:window, 0x0111, [IntPtr]$id, (Ctl $id))
    $script:dialog = [IntPtr]::Zero
    [void](Until { $found = [SettingsCheck]::WindowsOf($processId, '#32770', $true); if ($found.Count -gt 0) { $script:dialog = $found[0] }; $found.Count -gt 0 })
    if ($script:dialog -eq [IntPtr]::Zero) { return $false }
    $question = [SettingsCheck]::Text([SettingsCheck]::GetDlgItem($script:dialog, 0xFFFF))
    [void][SettingsCheck]::SendMessageW($script:dialog, 0x0111, [IntPtr]$button, [IntPtr]::Zero)
    [void](Until { [SettingsCheck]::WindowsOf($processId, '#32770', $true).Count -eq 0 })
    return ($question -match '^Remove ')
}

function Test-StartupChecked {
    [SettingsCheck]::SendMessageW((Ctl $ID.Startup), 0x00F0, [IntPtr]::Zero, [IntPtr]::Zero) -eq [IntPtr]1  # BM_GETCHECK
}
function Invoke-StartupClick {
    [void][SettingsCheck]::SendMessageW((Ctl $ID.Startup), 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)  # BM_CLICK
}
function Test-StartupWindow([string]$config, [scriptblock]$check) {
    $proc = Start-Process -FilePath $settings -ArgumentList '--config-dir', "`"$config`"" -WindowStyle Hidden -PassThru
    try {
        if (!(FindWindowOf ([uint32]$proc.Id) $false) -or !(Until { (Ctl $ID.Startup) -ne [IntPtr]::Zero })) {
            throw 'No startup checkbox in the settings window'
        }
        # A hidden window can appear in EnumWindows before WM_CREATE finishes.
        [void][SettingsCheck]::SendMessageW($script:window, 0, [IntPtr]::Zero, [IntPtr]::Zero)
        & $check
        Command $ID.Cancel
        if (!$proc.WaitForExit(5000)) { throw 'Cannot close the startup test window' }
    } finally {
        if (!$proc.HasExited) { Stop-Process -Id $proc.Id -Force }
    }
}

# I redirect both the configuration and the Start menu before starting the process.
$oldRoaming = $env:APPDATA
$profileRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("pulsa startup " + [guid]::NewGuid())
$config = Join-Path $profileRoot 'pulsa'
$shortcut = Join-Path $profileRoot 'Microsoft\Windows\Start Menu\Programs\Startup\Pulsa.lnk'
$shell = New-Object -ComObject WScript.Shell
try {
    $env:APPDATA = $profileRoot
    Test-StartupWindow $config {
        Expect 'startup is initially off' ([SettingsCheck]::IsWindowEnabled((Ctl $ID.Startup)) -and !(Test-StartupChecked))
        SetText $ID.Name 'unsaved'
        Invoke-StartupClick
        $link = $shell.CreateShortcut($shortcut)
        Expect 'startup launches the sibling tray with no arguments' ((Test-StartupChecked) -and $link.TargetPath -eq (Resolve-Path $tray).Path -and !$link.Arguments) (Text $ID.StartupStatus)
        Expect 'startup leaves the form alone' ((Text $ID.Name) -eq 'unsaved' -and !(Test-Path (Join-Path $config 'sites.yaml')))
    }
    Test-StartupWindow $config {
        Expect 'the startup shortcut survives reopening' (Test-StartupChecked) (Text $ID.StartupStatus)
        (Get-Item -LiteralPath $shortcut).IsReadOnly = $true
        Invoke-StartupClick
        Expect 'a failed removal restores the check and reports the error' ((Test-StartupChecked) -and (Text $ID.StartupStatus) -match 'Cannot remove')
        (Get-Item -LiteralPath $shortcut).IsReadOnly = $false
        Invoke-StartupClick
        Expect 'unchecking removes the shortcut' (!(Test-StartupChecked) -and !(Test-Path $shortcut))
    }
    $link = $shell.CreateShortcut($shortcut)
    $link.TargetPath = (Resolve-Path $tray).Path
    $link.WorkingDirectory = Split-Path $link.TargetPath
    $link.Save()
    Test-StartupWindow $config {
        Expect 'the installer shortcut is recognized' (Test-StartupChecked)
        $link.Arguments = '--config-dir other'
        $link.Save()
        Invoke-StartupClick
        Expect 'a changed shortcut stays intact and the conflict is visible' ((Text $ID.StartupStatus) -match 'Pulsa.lnk' -and $shell.CreateShortcut($shortcut).Arguments -eq '--config-dir other')
    }
    $link.TargetPath = (Resolve-Path $settings).Path
    $link.Arguments = ''
    $link.Save()
    Test-StartupWindow $config {
        Expect 'another shortcut disables startup changes' (![SettingsCheck]::IsWindowEnabled((Ctl $ID.Startup)) -and (Text $ID.StartupStatus) -match 'Pulsa.lnk')
    }
    [System.IO.File]::WriteAllText($shortcut, 'unrelated')
    Test-StartupWindow $config {
        Expect 'a malformed shortcut stays intact' (![SettingsCheck]::IsWindowEnabled((Ctl $ID.Startup)) -and (Read $shortcut) -eq 'unrelated')
    }
    Test-StartupWindow (Join-Path $profileRoot 'custom') {
        Expect 'a custom profile cannot configure default startup' (![SettingsCheck]::IsWindowEnabled((Ctl $ID.Startup)) -and (Text $ID.StartupStatus) -match 'default')
    }
} finally {
    $env:APPDATA = $oldRoaming
    Restore-WindowPlace
    Remove-Item -LiteralPath $profileRoot -Recurse -Force -ErrorAction SilentlyContinue
}
if ($StartupOnly) {
    Write-Output ("{0} passed, {1} failed" -f $script:pass, $script:fail)
    exit [int]($script:fail -gt 0)
}

Remove-ItemProperty -Path $placeKey -Name $placeValue -ErrorAction SilentlyContinue
# A hand-written site the window must not change, and room for its own sites. Invented values only.
$folder = Join-Path ([System.IO.Path]::GetTempPath()) ("pulsa-settings-check-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force $folder | Out-Null
$hand = Join-Path $folder 'pulsa.yaml'
$own = Join-Path $folder 'sites.yaml'
$handText = "version: 1`n# written by hand`nsites:`n  - name: `"home`"`n    host: `"192.0.2.20`"`n    open: [`"47201/udp`"]`n"
[System.IO.File]::WriteAllText($hand, $handText, (New-Object System.Text.UTF8Encoding($false)))

# The stand-in for gh: example-user is signed in and reads one site; nothing reaches the network.
$ghFolder = Join-Path ([System.IO.Path]::GetTempPath()) ("pulsa-settings-gh-" + [guid]::NewGuid())
New-Item -ItemType Directory -Force $ghFolder | Out-Null
$utf8 = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText((Join-Path $ghFolder 'served.yaml'), "version: 1`nsites:`n  - name: `"far`"`n    host: `"192.0.2.30`"`n    open: [`"7201/udp`"]`n", $utf8)
[System.IO.File]::WriteAllText((Join-Path $ghFolder 'fake-gh.conf'), "version=2.63.0`ntoken.example-user=tok-example-5`napi.token=tok-example-5`napi.sha=sha-1`napi.file=$((Join-Path $ghFolder 'served.yaml') -replace '\\','/')`n", $utf8)
$env:GH_PATH = $fakeGh
$env:GH_CONFIG_DIR = $ghFolder
function SourceItems() { [SettingsCheck]::ListItems((Ctl $ID.Sources)) }

Write-Output '== the settings program by itself'
$proc = Start-Process -FilePath $settings -ArgumentList '--config-dir', "`"$folder`"" -PassThru
try {
    Expect 'its window appears' (FindWindowOf ([uint32]$proc.Id))
    Expect 'it lists the hand-written site, marked' (((Items) -join ',') -eq 'home (pulsa.yaml)') ((Items) -join ',')

    $order = @(); $control = Ctl $ID.List
    for ($i = 0; $i -lt 18; $i++) {
        $order += [SettingsCheck]::GetDlgCtrlID($control)
        $control = [SettingsCheck]::GetNextDlgTabItem($script:window, $control, $false)
        if ($control -eq (Ctl $ID.List)) { break }
    }
    # Remove is disabled until a site is chosen, so Tab skips it.
    Expect 'the Tab key walks the form in reading order' (($order -join ',') -eq '100,101,110,111,112,113,114,115,1,2,140,141,130,131,132') ($order -join ',')

    SelectSite 'home (pulsa.yaml)'
    Expect 'a hand-written site fills the form' ((Text $ID.Name) -eq 'home' -and (Text $ID.Host) -eq '192.0.2.20')
    Expect 'and cannot be saved or removed here' (-not [SettingsCheck]::IsWindowEnabled((Ctl $ID.Save)) -and -not [SettingsCheck]::IsWindowEnabled((Ctl $ID.Remove)) -and (Text $ID.Status) -match 'pulsa\.yaml') (Text $ID.Status)
    $read = Text $ID.Open
    Expect 'a hidden sequence cannot be read from another process' ($read -eq '') "read $($read.Length) characters"
    [void][SettingsCheck]::SendMessageW((Ctl $ID.Show), 0x00F1, [IntPtr]1, [IntPtr]::Zero)  # BM_SETCHECK
    Command $ID.Show
    Expect 'the sequence shows when asked' ((Text $ID.Open) -eq '47201/udp')

    Command $ID.Add
    Expect 'Add empties the form and allows saving' ((Text $ID.Name) -eq '' -and (Text $ID.Open) -eq '' -and [SettingsCheck]::IsWindowEnabled((Ctl $ID.Save)))
    Fill 'lab' '192.0.2.10' '47101/udp,  47102/tcp' '' '22'
    Command $ID.Save
    Expect 'a new site is saved to sites.yaml' ((Text $ID.Status) -eq 'Saved.' -and (Read $own) -match 'name: "lab"') (Text $ID.Status)
    Expect 'the list follows, with the new site chosen' (((Items) -join ',') -eq 'home (pulsa.yaml),lab' -and (Text $ID.Name) -eq 'lab')
    Expect 'the sequence is hidden again' ((Text $ID.Open) -eq '')
    Expect 'pulsa.yaml is not touched' ((Read $hand) -eq $handText)

    $before = Read $own
    Command $ID.Add
    Fill 'home' '192.0.2.30' '47101/udp' '' ''
    Command $ID.Save
    Expect 'a name that exists is refused' ((Text $ID.Status) -match 'already exists') (Text $ID.Status)
    Fill 'Bad Name' '192.0.2.30' '47101/udp' '' ''
    Command $ID.Save
    Expect 'a name outside the allowed characters is refused' ((Text $ID.Status) -match '^Name: ') (Text $ID.Status)
    Fill 'other' '192.0.2.30' '47101/udp 47102' '' ''
    Command $ID.Save
    Expect 'a step without a protocol is refused, and the message names the step' ((Text $ID.Status) -match '^Open sequence, step 2: ') (Text $ID.Status)
    Fill 'other' '192.0.2.30' '47101/udp' '70000/udp' ''
    Command $ID.Save
    Expect 'a port out of range is refused' ((Text $ID.Status) -match '^Close sequence, step 1: ') (Text $ID.Status)
    Expect 'a refusal repeats no value of the form' ((Text $ID.Status) -notmatch '4710|70000|192\.0\.2')
    Expect 'a refused form changes nothing' ((Read $own) -eq $before)

    SelectSite 'lab'
    SetText $ID.Host '2001:db8::10'
    Key $ID.Host 0x0D   # Enter
    Expect 'Enter saves' (Until { (Read $own) -match '2001:db8::10' })

    $second = Start-Process -FilePath $settings -ArgumentList '--config-dir', "`"$folder`"" -PassThru
    Expect 'a second copy leaves' ($second.WaitForExit(5000) -and $second.ExitCode -eq 0)
    Expect 'and one window is left' ([SettingsCheck]::WindowsOf(0, 'PulsaSettings', $true).Count -eq 1)

    SelectSite 'lab'
    Expect 'Remove asks first, and No keeps the site' ((AnswerRemove ([uint32]$proc.Id) 7) -and (Read $own) -match 'name: "lab"')
    SelectSite 'lab'
    Expect 'Yes removes it' ((AnswerRemove ([uint32]$proc.Id) 6) -and (Until { (Read $own) -notmatch 'name: "lab"' }))
    # Sources: each save reads the file through gh at once and says how it went.
    Expect 'no source yet, and the fields ask for a new one' ((SourceItems).Count -eq 0 -and (Text $ID.SourceStatus) -match '^New source') (Text $ID.SourceStatus)
    SetText $ID.Account 'example-user'
    SetText $ID.Link 'https://github.com/example-org/conf'
    Command $ID.SaveSource
    Expect 'a link that names no file is refused, in words' (Until { (Text $ID.SourceStatus) -match 'does not name a file' }) (Text $ID.SourceStatus)
    Expect 'and nothing is written' ((Read $own) -notmatch 'sources:' -and (Text $ID.Account) -eq 'example-user')
    SetText $ID.Account 'example-nobody'
    SetText $ID.Link 'https://github.com/example-org/conf/blob/main/team.yaml'
    Command $ID.SaveSource
    Expect 'an account gh has no login for is named, with the step to take' (Until { (Text $ID.SourceStatus) -match '^gh is not signed in as example-nobody on github\.com\. Sign in with: gh auth login' }) (Text $ID.SourceStatus)
    SetText $ID.Account 'example-user'
    Key $ID.Link 0x0D   # Enter
    Expect 'Enter saves the source and says it connected' (Until { (Text $ID.SourceStatus) -eq 'Connected as example-user: 1 site from team.yaml.' }) (Text $ID.SourceStatus)
    Expect 'it is listed and chosen, its site is shown' (((SourceItems) -join ',') -eq 'team (as example-user)' -and ((Items) -join ',') -match 'far' -and (Read $own) -match 'account: "example-user"') (((SourceItems) -join ',') + ' / ' + ((Items) -join ','))
    Expect 'the source can be removed' ([SettingsCheck]::IsWindowEnabled((Ctl $ID.RemoveSource)))
    SetText $ID.Account 'example-nobody'
    Command $ID.SaveSource
    Expect 'a change that fails says why and changes nothing' ((Until { (Text $ID.SourceStatus) -match 'example-nobody' }) -and (Read $own) -match 'account: "example-user"') (Text $ID.SourceStatus)
    Expect 'Remove source asks first, and No keeps it' ((AnswerRemove ([uint32]$proc.Id) 7 $ID.RemoveSource) -and (Read $own) -match 'name: "team"')
    Expect 'Yes removes it with its site' ((AnswerRemove ([uint32]$proc.Id) 6 $ID.RemoveSource) -and (Until { (Read $own) -notmatch 'sources:' }) -and ((Items) -join ',') -notmatch 'far')
    Expect 'and says so' ((Text $ID.SourceStatus) -eq 'Removed the source team.') (Text $ID.SourceStatus)

    Expect 'no temporary file is left' (@(Get-ChildItem $folder | Where-Object { $_.Name -notin 'pulsa.yaml', 'sites.yaml', 'cache' }).Count -eq 0) ((Get-ChildItem $folder).Name -join ',')
    Expect 'and the cache keeps nothing of the removed source' (@(Get-ChildItem (Join-Path $folder 'cache') -ErrorAction SilentlyContinue).Count -eq 0)

    [SettingsCheck]::MoveTo($script:window, 210, 130)
    $moved = [SettingsCheck]::TopLeft($script:window)
    Key $ID.Host 0x1B   # Escape
    Expect 'Escape closes the window, and the program ends' ($proc.WaitForExit(5000) -and $proc.ExitCode -eq 0)
    $stored = (Get-ItemProperty -Path $placeKey -Name $placeValue -ErrorAction SilentlyContinue).$placeValue
    Expect 'closing it keeps where it was' ($moved -eq '210,130' -and $null -ne $stored -and $stored.Length -eq 8) "moved to $moved"
}
finally {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
}

Write-Output ''
Write-Output '== started from the tray'
$trayProc = Start-Process -FilePath $tray -ArgumentList '--config-dir', "`"$folder`"" -PassThru
try {
    $trayWindow = [IntPtr]::Zero
    [void](Until { $found = [SettingsCheck]::WindowsOf([uint32]$trayProc.Id, 'PulsaTray', $false); if ($found.Count -gt 0) { $script:trayWindow = $found[0] }; $found.Count -gt 0 })
    $trayWindow = $script:trayWindow
    function Popup() { $found = [SettingsCheck]::WindowsOf([uint32]$trayProc.Id, '#32768', $true); if ($found.Count -gt 0) { $found[0] } else { [IntPtr]::Zero } }
    function MenuNow() {
        [void][SettingsCheck]::PostMessageW($trayWindow, 0x8001, [IntPtr]::Zero, [IntPtr]0x401)  # the icon's callback, NIN_KEYSELECT
        if (-not (Until { (Popup) -ne [IntPtr]::Zero } 4000)) { return @() }
        Start-Sleep -Milliseconds 300
        return [SettingsCheck]::MenuItems([SettingsCheck]::SendMessageW((Popup), 0x01E1, [IntPtr]::Zero, [IntPtr]::Zero))  # MN_GETHMENU
    }
    function MenuKeys([int[]]$keys) {
        foreach ($key in $keys) {
            [void][SettingsCheck]::PostMessageW((Popup), 0x0100, [IntPtr]$key, [IntPtr]::Zero)
            [void][SettingsCheck]::PostMessageW((Popup), 0x0101, [IntPtr]$key, [IntPtr]::Zero)
            Start-Sleep -Milliseconds 200
        }
    }
    $items = MenuNow
    Expect 'the tray menu has a Settings entry before Reload and Quit' (($items[-3..-1] -join ',') -eq "Settings$([char]0x2026),Reload configuration,Quit") ($items -join ' / ')
    MenuKeys @(0x26, 0x26, 0x26, 0x0D)   # Up from nothing selects Quit, then Reload, then Settings; Enter
    $child = [IntPtr]::Zero
    [void](Until { $found = [SettingsCheck]::WindowsOf(0, 'PulsaSettings', $true); if ($found.Count -gt 0) { $script:child = $found[0] }; $found.Count -gt 0 })
    $script:window = $script:child
    $childPid = if ($script:window -ne [IntPtr]::Zero) { [SettingsCheck]::ProcessOf($script:window) } else { 0 }
    Expect 'choosing it starts the settings program as a process of its own' ($childPid -ne 0 -and $childPid -ne $trayProc.Id)
    Expect 'on the tray''s folder' (((Items) -join ',') -eq 'home (pulsa.yaml)') ((Items) -join ',')
    $opened = if ($script:window -ne [IntPtr]::Zero) { [SettingsCheck]::TopLeft($script:window) } else { '' }
    Expect 'it opens where it was last closed' ($opened -eq '210,130') "at $opened"

    Command $ID.Add
    Fill 'later' '192.0.2.40' '47301/udp' '' ''
    Command $ID.Save
    $menu = MenuNow
    MenuKeys @(0x1B)
    Expect 'the tray keeps working while the window is open, and shows no edit yet' ($menu.Count -gt 0 -and ($menu -join "`n") -notmatch 'later') ($menu -join ' / ')
    Command $ID.Cancel
    Expect 'the window closes' (Until { [SettingsCheck]::WindowsOf(0, 'PulsaSettings', $true).Count -eq 0 })
    $seen = $false
    [void](Until { $m = MenuNow; MenuKeys @(0x1B); [void](Until { (Popup) -eq [IntPtr]::Zero } 2000); $script:seen = ($m -join "`n") -match 'later'; $script:seen } 8000)
    Expect 'the tray reloads when it ends and shows the new site' $script:seen

    MenuNow | Out-Null
    MenuKeys @(0x26, 0x0D)   # Quit
    Expect 'Quit ends the tray' ($trayProc.WaitForExit(5000) -and $trayProc.ExitCode -eq 0)
}
finally {
    if (-not $trayProc.HasExited) { Stop-Process -Id $trayProc.Id -Force }
    Get-Process -Name 'pulsa-settings' -ErrorAction SilentlyContinue | Stop-Process -Force
    Remove-Item -Recurse -Force $folder -ErrorAction SilentlyContinue
    Remove-Item -Recurse -Force $ghFolder -ErrorAction SilentlyContinue
    Restore-WindowPlace
}

Write-Output ''
Write-Output ("{0} passed, {1} failed" -f $script:pass, $script:fail)
if ($script:fail -gt 0) { exit 1 }
