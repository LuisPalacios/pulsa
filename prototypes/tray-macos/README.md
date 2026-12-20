# macOS tray prototype

This is a prototype, not product code. It answers one question of [the design document](../../docs/design.md), section 4.2: does a thin native backend on `NSStatusItem` give Pulsa the menu bar item it needs, in one Objective-C++ file and without privileges?

It sends no packet. Its sites are invented and their states are simulated with timers. It builds for Apple silicon only.

## What it does

- Adds a status item with a menu attached, so any click on it opens the menu.
- Draws its four icons (unknown, closed, busy, open) at run time as template images. The system tints them for the light and the dark menu bar, so the states differ in shape only.
- Rebuilds the menu from the list of sites in `menuNeedsUpdate:`, every time it is about to open: one entry per site, with the actions its state allows.
- Runs as an accessory application: no Dock icon and no main menu.
- Watches the network in the two ways the design names, the path monitor of the Network framework and a routing socket, and folds a burst of events into one after a quiet period of 1.5 s.
- Observes sleep and wake.
- Has a "Settings" entry that starts [the settings prototype](../settings-macos/README.md) as an application of its own, hears from the workspace when it ends and loads the sites again. With `--sites-file` the sites come from the file the two share.
- Writes what happens to a log, and takes commands on a Unix socket so that a script can drive it.

## Build and run

I build it with Apple's clang, from the folder of the prototype:

```bash
bash prototypes/tray-macos/build.sh
```

The result is `prototypes/tray-macos/build/PulsaTrayPrototype.app`, which git ignores, signed ad hoc. A program started from a terminal or over ssh is outside the graphical session, so I start it through LaunchServices, and stop it from its menu:

```bash
open -n prototypes/tray-macos/build/PulsaTrayPrototype.app --args --log /tmp/pulsa-tray-prototype.log
```

## Scripted checks

```bash
bash prototypes/tray-macos/check.sh
```

The script starts the prototype under Xcode's Main Thread Checker, drives it and reads the log, the system's list of applications and the standard error stream. The menu really opens on the screen once, for an instant; nothing else is visible. It ends with a count of passed and failed checks.

It cannot read the menu from outside the process, because that needs the accessibility permission. The menu it reports is the one the prototype built, as the prototype describes it.

## Manual checks

A script cannot stand in for a person here. These checks wait for me at the Mac, with the prototype running and its log open:

1. Look at the menu bar. The item is there, and a menu bar manager has not hidden it.
2. Click the item. The menu opens with one entry per site, and the log shows `menu: open`.
3. Click anywhere else. The menu closes, and the log shows `menu: closed`.
4. Choose "Open" on a site. The icon changes shape while it works and again when it ends.
5. Reach the item with the keyboard (Control+F8, then the arrow keys) and open the menu with it.
6. Switch between light and dark appearance. The icon reads in both.
7. Switch Wi-Fi network, unplug and plug the cable, and connect and disconnect a VPN. Each time the log shows one `network changed` line, whatever the number of raw events.
8. Put the Mac to sleep and wake it. The log shows one `power: resume` line.
9. Repeat the list on the previous release of macOS.
