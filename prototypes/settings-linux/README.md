# Linux settings prototype

This is a prototype, not product code. It answers one question of [the design document](../../docs/design.md), section 3.8: can the window that manages sites be a program of its own, started from the tray item, with a native form and without privileges?

On Linux "native" already means a toolkit. This prototype uses GTK 4, through its C interface and with no other library. The tray prototype stays as it was, on sd-bus alone.

It sends no packet. Its sites are invented. Its file is a throwaway format, one site per line with tabs between the fields; it is not the YAML of section 4.3.

## What it does

- Shows one window with the list of sites and a form: name, host, sequence and probe. "Add" empties the form, "Save" writes the site, "Remove" asks first.
- Checks a site with the rules a loader would apply, and says which field and which step is wrong. A refused form changes nothing.
- Writes the file with GLib's own call, which writes the whole file beside the old one and then puts it in its place.
- Keeps the sequence in the toolkit's field for a secret, which shows dots and refuses to copy its text, until I ask to see it.
- Writes no host, port or sequence to its log.
- Lets one copy run, through `GApplication`: a second one hands its command line to the first and leaves. The same road carries the commands of the scripted checks.
- Leaves the layout to the toolkit: the source holds no coordinate and no size but two minimums.
- Gives the form its keyboard: Tab, the Alt letters, Enter to save and Escape to close.

The other half is in [the tray prototype](../tray-linux/README.md): its menu has a "Settings" entry that starts this program on the sites file, waits for it to end and loads the file again. The two share that file and nothing else.

## What it leaves out

- It does not ask before closing with changes that were not saved.
- It does not correct the permissions of the file. A file that existed kept the ones it had; only a new one got the owner-only mode. The product sets them itself (section 3.6).
- Its form is in English only.
- It says nothing to a screen reader beyond what the toolkit does by itself.

## What to know about the toolkit

- The focus selects the row of the list it lands on. Walking into the list with Tab therefore loads a site into the form.
- From GTK 4.18 the list is one stop for the Tab key. Before that release Tab stops at every row: the call that changes it is marked as new in 4.18 in the toolkit's header.
- The question before a removal is a small window of the prototype's own, so that the same source builds against older GTK 4 releases. I built it against 4.18 only, and that program also ran on 4.22.

## Build and run

I build it with g++ and the development files of GTK 4:

```bash
bash prototypes/settings-linux/build.sh
```

The result is `prototypes/settings-linux/build/pulsa-settings-prototype`, which git ignores. Start it inside a desktop session on a file of invented sites:

```bash
prototypes/settings-linux/build/pulsa-settings-prototype --sites-file /tmp/pulsa-prototype-sites.txt --log /tmp/pulsa-settings-prototype.log
```

To start it from the tray, build both prototypes and give the tray the same file:

```bash
prototypes/tray-linux/build/pulsa-tray-prototype --sites-file /tmp/pulsa-prototype-sites.txt --log /tmp/pulsa-tray-prototype.log
```

## Scripted checks

```bash
bash prototypes/settings-linux/check.sh
```

The script needs both prototypes built. It runs on a private session bus, so it never meets a copy that is already running, and on the display of the session, where the window really appears. On a desktop with portals that private bus starts its own copies of the portal services for the length of the run; they end with it. It works the form through the program's command channel and reads the form, the sites file and the logs. A last part starts the settings program from the tray menu with the `clicked` event a tray host sends, edits the list and reads what the tray does when the window closes.

A machine with no desktop can run it too:

```bash
bash prototypes/settings-linux/check.sh headless
```

That needs `xvfb-run`, and for the real keys `openbox` and `xdotool`. On that private display the script also presses real keys: the Alt letters, Tab around the form, typing, copy and paste, Enter and Escape. It does not send keys to the display of a session, which belongs to whoever sits there.

The `Containerfile` beside this file builds a Debian image with all of it, and its default command builds both prototypes and runs the headless checks:

```bash
docker build -t pulsa-settings-check -f prototypes/settings-linux/Containerfile prototypes/settings-linux
docker run --rm -v "$PWD:/src:ro" pulsa-settings-check
```

The script saves pictures of the form in `build/check/`. The window draws them itself, so nothing else on the screen is in them.

## Manual checks

A script cannot stand in for a person here. These checks wait for me at a machine with a desktop:

1. Start the tray prototype on a sites file, open its menu and choose "Settings". The window opens in front.
2. Look at the window beside the other windows of the desktop: its title bar, its buttons and its font. Do it on GNOME, and on a desktop that is not built on GTK 4.
3. Add a site, with the mouse alone. The list shows it.
4. Edit a site with the keyboard alone: Tab between the fields, an Alt letter to jump, Enter to save.
5. Type a sequence. It shows as dots until "Show the sequence" is ticked.
6. Choose "Settings" in the tray menu again. The same window comes to the front; no second one opens. On Wayland, note whether it comes to the front or only asks for attention.
7. Close the window and open the tray menu. It shows the edited list, and a site that was open is still open.
8. Switch the desktop to its dark style. Note whether the form follows by itself.
9. Turn the screen reader on and walk the form. Each field is announced with its label.
