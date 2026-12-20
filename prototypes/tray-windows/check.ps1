# Scripted checks of the Windows tray prototype. It starts the prototype, drives it through its
# command channel and reads the result from outside the process: the log, the icon as Explorer
# reports it, and the popup menu as the window manager holds it.
#
# It cannot stand in for a person: clicks, the keyboard, an Explorer restart, a real network
# change and a resume from sleep are in the README as manual checks.
param(
    [string]$OutDir = (Join-Path $PSScriptRoot 'build\check')
)
$ErrorActionPreference = 'Stop'

Add-Type -AssemblyName System.Drawing
Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class TrayCheck {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lparam);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowW(string cls, string name);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc proc, IntPtr lparam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr hwnd, StringBuilder text, int max);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hwnd, uint msg, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr menu);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetMenuStringW(IntPtr menu, uint item, StringBuilder text, int max, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr menu, int pos);

    public static IntPtr PopupOf(uint pid) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((hwnd, l) => {
            uint owner; GetWindowThreadProcessId(hwnd, out owner);
            if (owner != pid || !IsWindowVisible(hwnd)) return true;
            var name = new StringBuilder(64); GetClassNameW(hwnd, name, 64);
            if (name.ToString() != "#32768") return true;
            found = hwnd; return false;
        }, IntPtr.Zero);
        return found;
    }

    public static string[] Items(IntPtr menu) {
        int count = GetMenuItemCount(menu);
        var items = new string[Math.Max(count, 0)];
        for (int i = 0; i < count; i++) {
            var text = new StringBuilder(256);
            GetMenuStringW(menu, (uint)i, text, 256, 0x400);
            string label = text.Length == 0 ? "---" : text.ToString().Replace("\t", " | ");
            IntPtr sub = GetSubMenu(menu, i);
            if (sub != IntPtr.Zero) label += " > " + string.Join(", ", Items(sub));
            items[i] = label;
        }
        return items;
    }
}
'@

$exe = Join-Path $PSScriptRoot 'build\pulsa-tray-prototype.exe'
if (-not (Test-Path $exe)) { throw "build it first: $exe is missing" }
New-Item -ItemType Directory -Force $OutDir | Out-Null
$log = Join-Path $OutDir 'prototype.log'
Set-Content -Path $log -Value '' -NoNewline

$script:pass = 0
$script:fail = 0
function Expect([string]$name, [bool]$ok, [string]$detail = '') {
    if ($ok) { $script:pass++; Write-Output ("PASS  {0}  {1}" -f $name, $detail) }
    else { $script:fail++; Write-Output ("FAIL  {0}  {1}" -f $name, $detail) }
}
function Send([string]$command) {
    $p = Start-Process -FilePath $exe -ArgumentList '--send', "`"$command`"" -Wait -PassThru
    if ($p.ExitCode -ne 0) { throw "command '$command' failed with exit code $($p.ExitCode)" }
}
function LogHas([string]$pattern, [int]$timeoutMs = 4000) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        if (Select-String -Path $log -Pattern $pattern -Quiet) { return $true }
        Start-Sleep -Milliseconds 100
    } while ((Get-Date) -lt $deadline)
    return $false
}
function LogCount([string]$pattern) { @(Select-String -Path $log -Pattern $pattern).Count }
function OpenMenu([string]$shot) {
    $before = LogCount 'menu: open'
    Send 'menu'
    $popup = [IntPtr]::Zero
    $deadline = (Get-Date).AddSeconds(4)
    while ($popup -eq [IntPtr]::Zero -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 100
        $popup = [TrayCheck]::PopupOf([uint32]$proc.Id)
    }
    if ($popup -eq [IntPtr]::Zero) { return $null }
    Start-Sleep -Milliseconds 300
    $menu = [TrayCheck]::SendMessageW($popup, 0x01E1, [IntPtr]::Zero, [IntPtr]::Zero)  # MN_GETHMENU
    $items = [TrayCheck]::Items($menu)
    $rect = New-Object TrayCheck+RECT
    [void][TrayCheck]::GetWindowRect($popup, [ref]$rect)
    $w = $rect.Right - $rect.Left; $h = $rect.Bottom - $rect.Top
    $captured = $false
    if ($w -gt 0 -and $h -gt 0) {
        # Only the menu's own rectangle is captured, never the rest of the desktop.
        # A locked or disconnected session has no screen to copy from: the check goes on without it.
        try {
            $bitmap = New-Object System.Drawing.Bitmap($w, $h)
            $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
            $graphics.CopyFromScreen($rect.Left, $rect.Top, 0, 0, $bitmap.Size)
            $bitmap.Save((Join-Path $OutDir $shot), [System.Drawing.Imaging.ImageFormat]::Png)
            $graphics.Dispose(); $bitmap.Dispose()
            $captured = $true
        } catch { $captured = $false }
    }
    return [pscustomobject]@{ Items = $items; Opened = ((LogCount 'menu: open') -gt $before); Size = "${w}x${h}"; Captured = $captured }
}
# Posts key presses to the menu's own queue: no input reaches the desktop.
function Keys([int[]]$keys) {
    foreach ($key in $keys) {
        $popup = [TrayCheck]::PopupOf([uint32]$proc.Id)
        if ($popup -eq [IntPtr]::Zero) { return }
        [void][TrayCheck]::PostMessageW($popup, 0x0100, [IntPtr]$key, [IntPtr]::Zero)  # WM_KEYDOWN
        [void][TrayCheck]::PostMessageW($popup, 0x0101, [IntPtr]$key, [IntPtr]::Zero)  # WM_KEYUP
        Start-Sleep -Milliseconds 200
    }
}
function MenuClosed([int]$before) {
    $deadline = (Get-Date).AddSeconds(3)
    while ((Get-Date) -lt $deadline) {
        if ([TrayCheck]::PopupOf([uint32]$proc.Id) -eq [IntPtr]::Zero -and (LogCount 'menu: closed') -gt $before) { return $true }
        Start-Sleep -Milliseconds 100
    }
    return $false
}
function CloseMenu() {
    $before = LogCount 'menu: closed'
    Keys @(0x1B)  # Escape
    return (MenuClosed $before)
}

$proc = Start-Process -FilePath $exe -ArgumentList '--log', "`"$log`"" -PassThru
try {
    Expect 'starts without elevation' (LogHas 'start: elevated=0 .*integrity=0x2000') ((Select-String -Path $log -Pattern 'start:').Line)
    Expect 'icon added with version 4' (LogHas 'icon: add reason=start added=1 modified=0 version4=1')
    Expect 'network and power monitors registered' (LogHas 'monitor: address=0 route=0 power=true')
    Expect 'address monitor delivers its first notification' (LogHas 'monitor: initial notification received')

    Expect 'Explorer locates the icon' (LogHas 'icon: rect hr=0x0 ') ((Select-String -Path $log -Pattern 'icon: rect' | Select-Object -First 1).Line)
    Expect 'icon drawn at the small-icon size of its monitor' (LogHas 'icon: drawn at 16x16 for 96 dpi') ((Select-String -Path $log -Pattern 'icon: drawn at' | Select-Object -Last 1).Line)

    $first = OpenMenu 'menu-1.png'
    Expect 'menu opens' ($null -ne $first -and $first.Opened) $(if ($null -ne $first) { "popup $($first.Size), screenshot=$($first.Captured)" })
    if ($null -ne $first) {
        $first.Items | ForEach-Object { Write-Output "        $_" }
        $sites = @($first.Items | Where-Object { $_ -match ' \| ' })
        Expect 'one entry per site, built at run time' ($sites.Count -eq 3) "$($sites.Count) site entries"
        Expect 'a site that is not open offers Open' (($first.Items -join "`n") -match 'home-ssh \| unknown > Open, Check now')
    }
    Expect 'Escape closes the menu' (CloseMenu)

    Send 'add extra'
    Send 'remove lab-vpn'
    $second = OpenMenu 'menu-2.png'
    Expect 'menu opens a second time' ($null -ne $second -and $second.Opened)
    if ($null -ne $second) {
        $joined = $second.Items -join "`n"
        Expect 'menu follows an added site' ($joined -match 'extra \| unknown')
        Expect 'menu follows a removed site' ($joined -notmatch 'lab-vpn')
    }
    Expect 'Escape closes it again' (CloseMenu)

    # Down, Down, Right, Enter: past the summary line to the first site, into its actions, and choose "Open".
    $third = OpenMenu 'menu-3.png'
    $closedBefore = LogCount 'menu: closed'
    Keys @(0x28, 0x28, 0x27, 0x0D)
    Expect 'the keyboard chooses an entry' ((MenuClosed $closedBefore) -and (LogHas 'menu: closed command=100')) ((Select-String -Path $log -Pattern 'menu: closed' | Select-Object -Last 1).Line)
    Expect 'icon state: busy' (LogHas 'icon: state=busy')
    Expect 'site reaches open through knocking and verifying' ((LogHas 'home-ssh -> knocking') -and (LogHas 'home-ssh -> verifying') -and (LogHas 'home-ssh -> open'))
    Expect 'icon state: open' (LogHas 'icon: state=open')
    $fourth = OpenMenu 'menu-4.png'
    if ($null -ne $fourth) {
        Expect 'an open site offers Close' (($fourth.Items -join "`n") -match 'home-ssh \| open > Close, Knock again, Check now')
        [void](CloseMenu)
    }
    Send 'close home-ssh'
    [void](LogHas 'home-ssh -> closed')
    Send 'check office'
    [void](LogHas 'office -> closed')
    Send 'check extra'
    Expect 'icon state: closed' (LogHas 'icon: state=closed')
    Send 'network'
    Expect 'icon state: unknown after a network change' (LogHas 'sites: all unknown, reason=simulated network change' ) ((Select-String -Path $log -Pattern 'icon: state=unknown' | Select-Object -Last 1).Line)

    Send 'dpi 144'
    Expect 'icon redrawn at 24 px for 150 %' (LogHas 'icon: drawn at 24x24 for 144 dpi')
    Send 'dpi 192'
    Expect 'icon redrawn at 32 px for 200 %' (LogHas 'icon: drawn at 32x32 for 192 dpi')
    Send 'dpi 0'

    Send 'taskbar'
    Expect 'TaskbarCreated handler puts the icon back (simulated)' (LogHas 'icon: add reason=TaskbarCreated added=0 modified=1 version4=1')

    Send 'quit'
    $exited = $proc.WaitForExit(4000)
    Expect 'quits and deletes its icon' ($exited -and (LogHas 'stop: icon deleted'))
}
finally {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
}

$sheet = Join-Path $OutDir 'icons.bmp'
$render = Start-Process -FilePath $exe -ArgumentList '--render', "`"$sheet`"" -Wait -PassThru
Expect 'icon sheet written' ($render.ExitCode -eq 0 -and (Test-Path $sheet)) $sheet

Write-Output ''
Write-Output ("{0} passed, {1} failed" -f $script:pass, $script:fail)
if ($script:fail -gt 0) { exit 1 }
