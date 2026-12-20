# macOS settings prototype

This is a prototype, not product code. It answers one question of [the design document](../../docs/design.md), section 3.8: can the window that manages sites be a program of its own, started from the menu bar item, with a native form and without privileges?

It is for Apple silicon only, as the tray prototype is. It sends no packet. Its sites are invented. Its file is a throwaway format, one site per line with tabs between the fields; it is not the YAML of section 4.3.

## What it does

- Shows one window with the list of sites and a form: name, host, sequence and probe. "Add" empties the form, "Save" writes the site, "Remove" asks first, in a sheet on the window.
- Checks a site with the rules a loader would apply, and says which field and which step is wrong. A refused form changes nothing.
- Writes the whole file beside the old one and then puts it in its place, so a reader never finds half a file.
- Keeps the sequence in the system's field for a secret until I ask to see it, and writes no host, port or sequence to its log.
- Leaves the layout to the system: a grid and three stacks, with no coordinate in the source.
- Makes Return the key of "Save" and Escape the key of "Close".
- Hands a validation message to the screen reader as an announcement.

The other half is in [the tray prototype](../tray-macos/README.md): its menu has a "Settings" entry that starts this program on the sites file, waits for it to end and loads the file again. The two share that file and nothing else.

## What comes with being a program of its own

- It is a regular application, in a bundle of its own. While its window is open it has an icon in the Dock and a menu bar; the tray prototype stays without either.
- The system runs one copy of a bundle. Asked again, it hands the request to the copy that runs. The prototype holds no lock of its own.
- It builds a small menu bar by hand, with an Edit menu, because cut, copy and paste in a text field are that menu's keys.
- The tray learns that it ended from a notification of the workspace. The prototype reads no exit status there.

## What it leaves out

- It does not ask before closing with changes that were not saved.
- It does not set the permissions of the file. The product does (section 3.6).
- Its form is in English only.

## Build and run

I build it with Apple's clang, from the folder of the prototype:

```bash
bash prototypes/settings-macos/build.sh
```

The result is `prototypes/settings-macos/build/PulsaSettingsPrototype.app`, which git ignores: a bundle for arm64, signed ad hoc. Start it on a file of invented sites:

```bash
open prototypes/settings-macos/build/PulsaSettingsPrototype.app --args --sites-file /tmp/pulsa-prototype-sites.txt --log /tmp/pulsa-settings-prototype.log
```

To start it from the menu bar, build both prototypes and give the tray the same file:

```bash
open prototypes/tray-macos/build/PulsaTrayPrototype.app --args --sites-file /tmp/pulsa-prototype-sites.txt --log /tmp/pulsa-tray-prototype.log
```

## Scripted checks

```bash
bash prototypes/settings-macos/check.sh
```

The script needs both prototypes built. It starts the program through LaunchServices and works its form through a command channel, a Unix socket. Working a form from another process needs the accessibility permission, which a person grants by hand, so the commands do from inside what a click or a key would do: they press the button itself and send the key to the window. A second part starts the settings program from the tray menu, edits the list and reads what the tray does when the window closes. It ends with a count of passed and failed checks.

The window really appears while the checks run, behind the application in use, and so does an icon in the Dock.

The script saves pictures of the form in `build/check/`, in the light and in the dark appearance. The window draws them itself, so nothing else on the screen is in them.

## Manual checks

A script cannot stand in for a person here. These checks wait for me at the Mac:

1. Start the tray prototype on a sites file, open its menu and choose "Settings". The window opens in front, and an icon appears in the Dock.
2. Add a site, with the mouse alone. The list shows it.
3. Press Tab from the first field to the last. With "Keyboard navigation" off in System Settings, the buttons and the checkbox are not stops; turn it on and they are.
4. Type in a field, then cut, copy and paste with the keyboard.
5. Type a sequence. It shows as dots until "Show the sequence" is ticked. Try to copy it while it is hidden.
6. Press Return in a field. The site is saved. Press Escape. The window closes and the Dock icon goes.
7. Choose "Remove" and read the sheet. Return keeps the site.
8. Choose "Settings" in the tray menu again while the window is open. The same window comes to the front; no second one opens.
9. Close the window and open the tray menu. It shows the edited list, and a site that was open is still open.
10. Switch the system to the dark appearance while the window is open. The form follows.
11. Turn VoiceOver on and walk the form. Each field is announced with its label, and a refused form is read out.
