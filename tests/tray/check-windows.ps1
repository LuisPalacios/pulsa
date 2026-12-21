# I start the real tray on a temporary loopback configuration. I read its icon through Explorer
# and its panel through the native controls. I send keys and clicks only to this test instance.
#
# It needs an interactive desktop session, so the gate does not run it. It cannot stand in for a
# person: a real click, a click elsewhere, an Explorer restart and a real network change stay manual.
param(
    [string]$Build = (Join-Path $PSScriptRoot '..\..\build\health')
)
$ErrorActionPreference = 'Stop'

Add-Type @'
using System;
using System.Collections.Generic;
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
    [DllImport("user32.dll")] public static extern bool IsWindowEnabled(IntPtr hwnd);
    [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hwnd, out RECT rect);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr FindWindowExW(IntPtr parent, IntPtr prev, string cls, string name);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern IntPtr SendMessageW(IntPtr hwnd, uint msg, IntPtr wparam, StringBuilder lparam);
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

    public static string Text(IntPtr hwnd) {
        var text = new StringBuilder(256);
        SendMessageW(hwnd, 0x000D, (IntPtr)text.Capacity, text);  // WM_GETTEXT
        return text.ToString();
    }

    public static string[] Labels(IntPtr panel) {
        var rows = new SortedDictionary<int, string>();
        if (panel != IntPtr.Zero) {
            IntPtr row = IntPtr.Zero;
            while ((row = FindWindowExW(panel, row, null, null)) != IntPtr.Zero) {
                RECT rect;
                string label = Text(row);
                if (IsWindowVisible(row) && label.Length > 0 && GetWindowRect(row, out rect)) {
                    rows.Add(rect.Top, label);
                }
            }
        }
        return new List<string>(rows.Values).ToArray();
    }

    public static IntPtr Button(IntPtr panel, string label) {
        if (panel == IntPtr.Zero || !IsWindowVisible(panel)) return IntPtr.Zero;
        IntPtr row = IntPtr.Zero;
        while ((row = FindWindowExW(panel, row, "Button", null)) != IntPtr.Zero) {
            if (IsWindowVisible(row) && Text(row) == label) return row;
        }
        return IntPtr.Zero;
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
$VK = @{ Down = 0x28; Up = 0x26; Enter = 0x0D; Escape = 0x1B }

function VisiblePanel() { [TrayCheck]::WindowOf([uint32]$proc.Id, 'PulsaPanel', $true) }
function OpenPanel() {
    [void][TrayCheck]::PostMessageW($script:hwnd, $WM_APP_TRAY, [IntPtr]::Zero, [IntPtr]$NIN_KEYSELECT)
    if (!(Until { (VisiblePanel) -ne [IntPtr]::Zero })) { throw 'the tray panel did not open' }
    VisiblePanel
}
function Keys([string[]]$names) {
    foreach ($name in $names) {
        [void][TrayCheck]::PostMessageW($panel, 0x0100, [IntPtr]$VK[$name], [IntPtr]::Zero)  # WM_KEYDOWN
        [void][TrayCheck]::PostMessageW($panel, 0x0101, [IntPtr]$VK[$name], [IntPtr]::Zero)  # WM_KEYUP
    }
}
function ClickSite([string]$label) {
    $button = [TrayCheck]::Button($panel, $label)
    if ($button -eq [IntPtr]::Zero) { throw "missing site button: $label" }
    [void][TrayCheck]::SendMessageW($button, 0x00F5, [IntPtr]::Zero, [IntPtr]::Zero)  # BM_CLICK
}
function WaitSite([string]$label, [bool]$enabled, [int]$timeoutMs = 8000) {
    Until {
        $button = [TrayCheck]::Button($panel, $label)
        $button -ne [IntPtr]::Zero -and [TrayCheck]::IsWindowEnabled($button) -eq $enabled -and (VisiblePanel) -eq $panel
    } $timeoutMs
}

# Two sites on loopback: one whose probe port listens, one whose probe port nothing listens on.
$folder = Join-Path ([System.IO.Path]::GetTempPath()) ("pulsa-tray-check-" + [guid]::NewGuid())
$listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$listener.Start()
$open = $listener.LocalEndpoint.Port
$knocks = [System.Net.Sockets.UdpClient]::new([System.Net.IPEndPoint]::new([System.Net.IPAddress]::Loopback, 0))
$port = $knocks.Client.LocalEndPoint.Port
$probe = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, 0)
$probe.Start(); $closed = $probe.LocalEndpoint.Port; $probe.Stop()
& $cli --config-dir $folder site add listening --host 127.0.0.1 --open "$port/udp" --close "$port/udp" --probe-port $open | Out-Null
& $cli --config-dir $folder site add silent --host 127.0.0.1 --open 47001/udp,47002/udp --probe-port $closed | Out-Null

$proc = Start-Process -FilePath $tray -ArgumentList '--config-dir', "`"$folder`"" -PassThru
try {
    $found = Until { ($script:hwnd = [TrayCheck]::WindowOf([uint32]$proc.Id, 'PulsaTray', $false)) -ne [IntPtr]::Zero }
    Expect 'starts and creates its window' $found
    Expect 'Explorer holds its icon' (Until { [TrayCheck]::IconThere($script:hwnd) })

    $second = Start-Process -FilePath $tray -ArgumentList '--config-dir', "`"$folder`"" -PassThru -Wait
    Expect 'a second copy leaves at once' ($second.ExitCode -eq 0 -and -not $proc.HasExited)

    $panel = OpenPanel
    Expect 'the first probe confirms the listening site' (WaitSite 'listening, open' $true)
    Expect 'the second probe finds its site closed' (WaitSite 'silent, closed' $true)
    $items = [TrayCheck]::Labels($panel)
    $version = (& $cli --version).Split(' ')[1]
    $expected = "Pulsa $version|listening, open|silent, closed|Settings…|About…|Quit"
    Expect 'the panel shows the CLI version, two sites, Settings, About and Quit' (($items -join '|') -ceq $expected) ($items -join ' / ')

    # Keep the original panel handle through all three actions. The listener follows the knock.
    $received = $knocks.ReceiveAsync()
    Keys @('Down', 'Enter')
    Expect 'Close disables the selected switch while disconnecting' (WaitSite 'listening, Disconnecting…' $false 1500)
    Expect 'one keyboard selection sends Close' ($received.Wait(3000))
    $listener.Stop()
    Expect 'the same panel shows the switch turn off' (WaitSite 'listening, closed' $true)

    $received = $knocks.ReceiveAsync()
    ClickSite 'listening, closed'
    Expect 'Open disables the selected switch while connecting' (WaitSite 'listening, Connecting…' $false 3000)
    Expect 'one click sends Open' ($received.Wait(5000))
    $listener = [System.Net.Sockets.TcpListener]::new([System.Net.IPAddress]::Loopback, $open)
    $listener.Start()
    Expect 'the same panel shows the switch turn on' (WaitSite 'listening, open' $true)

    ClickSite 'silent, closed'
    Expect 'the second switch reports progress' (WaitSite 'silent, Connecting…' $false)
    Expect 'the first switch stays available' (WaitSite 'listening, open' $true)
    Expect 'an unconfirmed open leaves the switch neutral' (WaitSite 'silent, unknown' $true 20000)

    & $cli --config-dir $folder site add later --host 127.0.0.1 --open 47003/udp --probe-port $closed | Out-Null
    Expect 'a new site appears automatically in the same panel' (WaitSite 'later, closed' $true)
    Keys @('Escape')
    Expect 'Escape dismisses the panel' (Until { (VisiblePanel) -eq [IntPtr]::Zero })

    $taskbar = [TrayCheck]::RegisterWindowMessageW('TaskbarCreated')
    [void][TrayCheck]::PostMessageW($script:hwnd, $taskbar, [IntPtr]::Zero, [IntPtr]::Zero)
    Start-Sleep -Milliseconds 500
    Expect 'TaskbarCreated keeps the icon (simulated)' (-not $proc.HasExited -and [TrayCheck]::IconThere($script:hwnd))

    $panel = OpenPanel
    Keys @('Up', 'Up', 'Enter')
    $script:about = [IntPtr]::Zero
    $visible = Until { ($script:about = [TrayCheck]::WindowOf([uint32]$proc.Id, '#32770', $true)) -ne [IntPtr]::Zero }
    Expect 'About opens its own dialog' ($visible -and [TrayCheck]::Text($script:about) -ceq 'About Pulsa')
    if ($visible) {
        Add-Type -AssemblyName UIAutomationClient
        $dialog = [System.Windows.Automation.AutomationElement]::FromHandle($script:about)
        $controls = $dialog.FindAll([System.Windows.Automation.TreeScope]::Descendants, [System.Windows.Automation.Condition]::TrueCondition)
        $names = @($controls | ForEach-Object { $_.Current.Name -split '\r?\n' })
        # A task dialog can expose the whole content as one link control.
        $links = $controls | Where-Object {
            $_.Current.ClassName -eq 'CCSysLink' -or $_.Current.ControlType -eq [System.Windows.Automation.ControlType]::Hyperlink
        } | ForEach-Object { $_.Current.Name -split '\r?\n' }
        Expect 'About shows the version and copyright' ($names -ccontains "Pulsa $version" -and $names -ccontains '(c) Luis Palacios')
        Expect 'About links to the project' ($links -ccontains 'https://github.com/LuisPalacios/pulsa')
        [void][TrayCheck]::PostMessageW($script:about, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero)
        Expect 'About closes without quitting' (Until { ![TrayCheck]::IsWindowVisible($script:about) -and !$proc.HasExited })
    }

    $panel = OpenPanel
    Keys @('Up', 'Enter')
    Expect 'Quit ends the program' ($proc.WaitForExit(5000) -and $proc.ExitCode -eq 0)
    Expect 'and takes its icon away' (-not [TrayCheck]::IconThere($script:hwnd))
}
finally {
    if (-not $proc.HasExited) { Stop-Process -Id $proc.Id -Force }
    $listener.Stop()
    $knocks.Dispose()
    Remove-Item -Recurse -Force $folder -ErrorAction SilentlyContinue
}

Write-Output ''
Write-Output ("{0} passed, {1} failed" -f $script:pass, $script:fail)
if ($script:fail -gt 0) { exit 1 }
