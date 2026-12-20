# Windows tray prototype

This is a prototype, not product code. It answers one question of [the design document](../../docs/design.md), section 4.2: does a thin native backend on `Shell_NotifyIcon` give Pulsa the tray it needs, without elevation and without a third-party library?

It sends no packet. Its sites are invented and their states are simulated with timers.

## What it does

- Adds a notification icon with `Shell_NotifyIcon` version 4, owned by a hidden top-level window and identified by window and identifier.
- Draws its four icons (unknown, closed, busy, open) at run time, at the small-icon size of the monitor that holds the icon. Each state has its own shape, so colour is never the only signal.
- Builds the menu from the list of sites every time it opens: one entry per site, with the actions its state allows.
- Opens the menu on a click, on the keyboard and on the context-menu request alike.
- Puts the icon back when Explorer announces `TaskbarCreated`.
- Listens for address and route changes and for suspend and resume, and folds a burst of network events into one after a quiet period of 1.5 s.
- Has a "Settings" entry that starts [the settings prototype](../settings-windows/README.md) as a program of its own, waits for it to end and loads the sites again. With `--sites-file` the sites come from the file the two share.
- Writes what happens to a log, and takes commands from a second instance so that a script can drive it.

## Build and run

I build it with clang and the Windows SDK, from PowerShell:

```powershell
pwsh -NoProfile -File prototypes/tray-windows/build.ps1
```

The result is `prototypes/tray-windows/build/pulsa-tray-prototype.exe`, which git ignores. Start it with a log file, and stop it from its menu:

```powershell
prototypes/tray-windows/build/pulsa-tray-prototype.exe --log "$env:TEMP\pulsa-tray-prototype.log"
```

Windows 11 puts a new icon in the overflow panel, behind the arrow next to the clock.

## Scripted checks

```powershell
pwsh -NoProfile -File prototypes/tray-windows/check.ps1
```

The script starts the prototype, drives it and reads the result from outside the process: the log, and the popup menu as the window manager holds it. It posts key presses to the menu's own queue, so nothing reaches the desktop. It ends with a count of passed and failed checks.

## Manual checks

A script cannot stand in for a person here. These checks wait for me at the machine, with the prototype running and its log open:

1. Click the icon. The menu opens, and the log shows `reason=click` and `foreground=1`.
2. Click anywhere else. The menu closes, and the log shows `command=0`.
3. Click the icon again. The menu opens a second time.
4. Press Win+B, move to the icon with the arrow keys and press Enter. The menu opens once, and the log shows `reason=keyboard`.
5. Right-click the icon. The menu opens, and the log shows `reason=context-menu`.
6. Restart Explorer from Task Manager. The icon returns by itself, and the log shows `reason=TaskbarCreated added=1`.
7. Set the display scale to 150 % and then to 200 %. The icon stays sharp, and the log shows 24 and 32 pixels.
8. Switch Wi-Fi network, unplug and plug the cable, and connect and disconnect a VPN. Each time the log shows one `network changed` line, whatever the number of raw events.
9. Put the machine to sleep and wake it. The log shows one `power: resume` line.
10. Repeat the list on Windows 10 and from a standard user account.
