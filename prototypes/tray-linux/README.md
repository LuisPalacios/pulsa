# Linux tray prototype

This is a prototype, not product code. It answers one question of [the design document](../../docs/design.md), section 4.2: can Pulsa speak StatusNotifierItem and dbusmenu directly over D-Bus, with sd-bus alone, without a tray library and without privileges?

It sends no packet. Its sites are invented and their states are simulated with timers.

## What it does

- Owns the bus name `org.kde.StatusNotifierItem-<pid>-1` and exports two objects: `/StatusNotifierItem` with the `org.kde.StatusNotifierItem` interface, and `/MenuBar` with `com.canonical.dbusmenu`.
- Registers with `org.kde.StatusNotifierWatcher`, and registers again when that name gets a new owner. Where no watcher exists it says so in the log and keeps running: the tray is optional on Linux.
- Offers its icon by both routes, one at a time: a pixmap drawn at run time in five sizes (ARGB32, network byte order), or a name from the icon theme. Each state has its own shape, so colour is never the only signal.
- Builds the menu from the list of sites every time a host asks for the layout: one entry per site, with the actions its state allows. A change raises the layout revision and emits `LayoutUpdated`. An entry whose label or enabled flag changed is also announced with `ItemsPropertiesUpdated`, because a host may keep the labels it already has.
- Declares `ItemIsMenu`, so that a host opens the menu on any click. The host draws the menu; the prototype only receives the `clicked` event of the chosen entry.
- Listens on a netlink route socket for link, address and route changes, and folds a burst into one after a quiet period of 1.5 s. A receive buffer overflow means "take a new snapshot".
- Listens for `PrepareForSleep` on the system bus.
- Runs one process with one sd-event loop for the two buses, the netlink socket, the timers and the command channel.
- Has a "Settings" entry that starts [the settings prototype](../settings-linux/README.md) as a program of its own, waits for it in the same event loop and loads the sites again when it ends. With `--sites-file` the sites come from the file the two share.
- Writes what happens to a log, and takes commands from a second instance over a Unix datagram socket so that a script can drive it.

A second mode, `--stand-in-watcher`, owns the watcher's name and records registrations. It is not a tray host and draws nothing: it exists so that the checks can make a watcher come and go on a private bus.

## Build and run

I build it with g++ and the sd-bus headers of libsystemd:

```bash
bash prototypes/tray-linux/build.sh
```

The result is `prototypes/tray-linux/build/pulsa-tray-prototype`, which git ignores. Start it inside a desktop session with a log file, and stop it from its menu:

```bash
prototypes/tray-linux/build/pulsa-tray-prototype --log /tmp/pulsa-tray-prototype.log --control /tmp/pulsa-tray-prototype.sock
```

A second instance sends it a command through that socket: `add <name>`, `remove <name>`, `open <name>`, `close <name>`, `check <name>`, `network`, `icons name`, `icons pixmap` or `quit`.

```bash
prototypes/tray-linux/build/pulsa-tray-prototype --control /tmp/pulsa-tray-prototype.sock --send "icons name"
```

## Scripted checks

```bash
bash prototypes/tray-linux/check.sh
```

The script starts the prototype, drives it and reads the result from outside the process with `busctl`. It has three parts and ends with a count of passed, failed and skipped checks.

- **On the session bus as it is.** The watcher lists the item, the properties and both icon routes read back, the layout has one entry per site and follows an added and a removed site, and a `clicked` event, which is what a host sends, walks a site to open. The four icon states are read from the pixmap itself.
- **On a private bus.** With no watcher the prototype stays up; when the stand-in watcher appears, goes away and returns, the prototype registers each time.
- **In a private network namespace.** The script adds and removes a dummy link with documentation addresses, and each burst of real kernel events becomes one network change. The prototype runs there with every capability removed.

A part whose tool is missing is skipped, not failed: `dbus-run-session` for the second, unprivileged user namespaces for the third.

## Manual checks

A script cannot stand in for a person here. These checks wait for me at the machine, with the prototype running and its log open:

1. Look at the panel. The icon is there, drawn from the pixmap, and its tooltip is the summary line.
2. Send `icons name` through the command channel. The icon changes to one from the theme.
3. Click the icon. The host opens the menu, and the log shows what the host called.
4. Choose "Open" on a site. The log shows `event=clicked` from the host, and the icon goes through busy to open. Open the menu again: the site and the summary line say open.
5. Right-click and middle-click the icon. The log shows what each host does with them.
6. Restart the panel. The icon returns by itself, and the log shows `reason=the watcher has a new owner`.
7. Unplug and plug the cable, switch Wi-Fi network, and connect and disconnect a VPN. Each time the log shows one `network changed` line.
8. Suspend the machine and wake it. The log shows `power: suspend` and one `power: resume`.
9. Repeat the list on Plasma, on Wayland and on X11.
10. Repeat it on GNOME with the AppIndicator extension. Without the extension the log must say that there is no tray, and the icon must appear once the extension is enabled. Note the shell's lists of enabled and disabled extensions first: disabling one makes GNOME Shell restart the others, and one of them may change those lists on its way back.
