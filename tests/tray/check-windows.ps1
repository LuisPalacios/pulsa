# Scripted checks of pulsa-tray on Windows. It starts the real program on a throwaway configuration
# folder whose sites point at loopback, then reads the result from outside the process: the icon as
# Explorer reports it, and the popup menu as the window manager holds it. Keys are posted to the
# menu's own queue, so no input reaches the desktop.
#
# It needs an interactive desktop session, so the gate does not run it. It cannot stand in for a
# person: a real click, a click elsewhere, an Explorer restart and a real network change stay manual.
param(
    [string]$Build = (Join-Path $PSScriptRoot '..\..\build\health')
)
$ErrorActionPreference = 'Stop'

Add-Type @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class TrayCheck {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
    [StructLayout(LayoutKind.Sequential)] public struct NOTIFYICONIDENTIFIER {
        public uint cbSize; public IntPtr hWnd; public uint uID; public Guid guidItem;
    }
    public delegate bool EnumProc(IntPtr hwnd, IntPtr lparam);

    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc proc, IntPtr lparam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassNameW(IntPtr hwnd, StringBuilder text, int max);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint pid);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll")] public static extern bool PostMessageW(IntPtr hwnd, uint msg, IntPtr wparam, IntPtr lparam);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern uint RegisterWindowMessageW(string name);
    [DllImport("user32.dll")] public static extern int GetMenuItemCount(IntPtr menu);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetMenuStringW(IntPtr menu, uint item, StringBuilder text, int max, uint flags);
    [DllImport("user32.dll")] public static extern IntPtr GetSubMenu(IntPtr menu, int pos);
    [DllImport("shell32.dll")] public static extern int Shell_NotifyIconGetRect(ref NOTIFYICONIDENTIFIER id, out RECT rect);

    // The first window of the process with this class; visible only when asked.
    public static IntPtr WindowOf(uint pid, string cls, bool visible) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((hwnd, l) => {
            uint owner; GetWindowThreadProcessId(hwnd, out owner);
            if (owner != pid || (visible && !IsWindowVisible(hwnd))) return true;
            var name = new StringBuilder(64); GetClassNameW(hwnd, name, 64);
            if (name.ToString() != cls) return true;
            found = hwnd; return false;
        }, IntPtr.Zero);
        return found;
    }

    public static bool IconThere(IntPtr hwnd) {
        var id = new NOTIFYICONIDENTIFIER();
        id.cbSize = (uint)Marshal.SizeOf(id); id.hWnd = hwnd; id.uID = 1;
        RECT rect;
        return Shell_NotifyIconGetRect(ref id, out rect) == 0 && rect.Right > rect.Left;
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

$tray = Join-Path $Build 'src\tray\Release\pulsa-tray.exe'
$cli = Join-Path $Build 'src\cli\Release\pulsa.exe'
foreach ($exe in $tray, $cli) { if (-not (Test-Path $exe)) { throw "build it first: $exe is missing" } }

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

# The window's own messages: the icon's callback with NIN_KEYSELECT, as the keyboard sends it.
$WM_APP_TRAY = 0x8001
$NIN_KEYSELECT = 0x401
$VK = @{ Down = 0x28; Up = 0x26; Right = 0x27; Enter = 0x0D; Escape = 0x1B }

function Popup() { [TrayCheck]::WindowOf([uint32]$proc.Id, '#32768', $true) }
function OpenMenu() {
    [void][TrayCheck]::PostMessageW($script:hwnd, $WM_APP_TRAY, [IntPtr]::Zero, [IntPtr]$NIN_KEYSELECT)
    if (-not (Until { (Popup) -ne [IntPtr]::Zero } 4000)) { return $null }
    Start-Sleep -Milliseconds 300
    $menu = [TrayCheck]::SendMessageW((Popup), 0x01E1, [IntPtr]::Zero, [IntPtr]::Zero)  # MN_GETHMENU
    return [TrayCheck]::Items($menu)
}
function Keys([string[]]$names) {
    foreach ($name in $names) {
        $popup = Popup
        if ($popup -eq [IntPtr]::Zero) { return }
        [void][TrayCheck]::PostMessageW($popup, 0x0100, [IntPtr]$VK[$name], [IntPtr]::Zero)  # WM_KEYDOWN
        [void][TrayCheck]::PostMessageW($popup, 0x0101, [IntPtr]$VK[$name], [IntPtr]::Zero)  # WM_KEYUP
        Start-Sleep -Milliseconds 200
    }
}
function MenuClosed() { Until { (Popup) -eq [IntPtr]::Zero } 3000 }
# Opens the menu until it shows what is wanted, since a probe takes its time.
function MenuShows([string]$pattern, [int]$timeoutMs = 8000) {
    $deadline = (Get-Date).AddMilliseconds($timeoutMs)
    do {
        $items = OpenMenu
        Keys @('Escape'); [void](MenuClosed)
        if ($null -ne $items -and (($items -join "`n") -match $pattern)) { return $items }
        Start-Sleep -Milliseconds 300
    } while ((Get-Date) -lt $deadline)
    return $items
}

# Two sites on loopback: one whose probe port listens, one whose probe port nothing listens on.
$folder = Join-Path ([System.IO.Path]::GetTempPath()) ("pulsa-tray-check-" + [guid]::NewGuid())
$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$listener.Start()
$open = $listener.LocalEndpoint.Port
$probe = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$probe.Start(); $closed = $probe.LocalEndpoint.Port; $probe.Stop()
& $cli --config-dir $folder site add listening --host 127.0.0.1 --open 47001/udp --probe-port $open | Out-Null
& $cli --config-dir $folder site add silent --host 127.0.0.1 --open 47001/udp,47002/udp --probe-port $closed | Out-Null

$proc = Start-Process -FilePath $tray -ArgumentList '--config-dir', "`"$folder`"" -PassThru
try {
    $found = Until { ($script:hwnd = [TrayCheck]::WindowOf([uint32]$proc.Id, 'PulsaTray', $false)) -ne [IntPtr]::Zero }
    Expect 'starts and creates its window' $found
    Expect 'Explorer holds its icon' (Until { [TrayCheck]::IconThere($script:hwnd) })

    $second = Start-Process -FilePath $tray -ArgumentList '--config-dir', "`"$folder`"" -PassThru -Wait
    Expect 'a second copy leaves at once' ($second.ExitCode -eq 0 -and -not $proc.HasExited)

    $items = MenuShows 'Pulsa: 1 open, 1 closed'
    $items | ForEach-Object { Write-Output "        $_" }
    $joined = $items -join "`n"
    Expect 'the check at start confirms the listening site' ($joined -match 'listening \| open > Knock again, Check now')
    Expect 'and finds the other closed' ($joined -match 'silent \| closed > Open, Check now')
    Expect 'Reload and Quit close the menu' ($items[-2] -eq 'Reload configuration' -and $items[-1] -eq 'Quit')

    # Down three times: past the summary and the first site to "silent", into its actions, and "Open".
    [void](OpenMenu)
    Keys @('Down', 'Down', 'Down', 'Right', 'Enter')
    Expect 'the keyboard chooses Open' (MenuClosed)
    $after = MenuShows 'silent \| failed' 20000
    Expect 'an open that the probe does not confirm fails, never shows open' (($after -join "`n") -match 'silent \| failed: probe (refused|timed out) > Open, Check now') ($after | Where-Object { $_ -match '^silent' })

    & $cli --config-dir $folder site add later --host 127.0.0.1 --open 47003/udp --probe-port $closed | Out-Null
    [void](OpenMenu)
    Keys @('Up', 'Up', 'Enter')  # Up from nothing selects the last entry: Quit, then Reload
    [void](MenuClosed)
    $reloaded = MenuShows 'later \| closed'
    Expect 'Reload configuration shows a site added meanwhile' (($reloaded -join "`n") -match 'later \| closed')

    $taskbar = [TrayCheck]::RegisterWindowMessageW('TaskbarCreated')
    [void][TrayCheck]::PostMessageW($script:hwnd, $taskbar, [IntPtr]::Zero, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 500
    Expect 'TaskbarCreated keeps the icon (simulated)' (-not $proc.HasExited -and [TrayCheck]::IconThere($script:hwnd))

    [void](OpenMenu)
    Keys @('Up', 'Enter')
    Expect 'Quit ends the program' ($proc.WaitForExit(5000) -and $proc.ExitCode -eq 0)
    Expect 'and takes its icon away' (-not [TrayCheck]::IconThere($script:hwnd))
}
finally {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
    $listener.Stop()
    Remove-Item -Recurse -Force $folder -ErrorAction SilentlyContinue
}

Write-Output ''
Write-Output ("{0} passed, {1} failed" -f $script:pass, $script:fail)
if ($script:fail -gt 0) { exit 1 }
