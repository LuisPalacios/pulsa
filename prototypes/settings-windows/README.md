# Windows settings prototype

This is a prototype, not product code. It answers one question of [the design document](../../docs/design.md), section 3.8: can the window that manages sites be a program of its own, started from the tray menu, with a native form, without elevation and without a third-party library?

It sends no packet. Its sites are invented. Its file is a throwaway format, one site per line with tabs between the fields; it is not the YAML of section 4.3.

## What it does

- Shows one window with the list of sites and a form: name, host, sequence and probe. "Add" empties the form, "Save" writes the site, "Remove" asks first.
- Checks a site with the rules a loader would apply, and says which field and which step is wrong. A refused form changes nothing.
- Writes the whole file beside the old one and then puts it in its place, so a reader never finds half a file.
- Hides the sequence until I ask to see it, and writes no host, port or sequence to its log.
- Lets one copy run. A second one brings the first to the front and leaves.
- Builds the form from standard controls, drawn with visual styles, and lays it out again when the scale of its monitor changes.
- Gives the form its keyboard: Tab, the Alt letters, Enter to save and Escape to close.
- Takes two commands from a second instance, so that a script can drive what it cannot reach otherwise.

The other half is in [the tray prototype](../tray-windows/README.md): its menu has a "Settings" entry that starts this program on the sites file, waits for it to end and loads the file again. The two share that file and nothing else.

## What it leaves out

- It does not ask before closing with changes that were not saved.
- It does not protect the file with an access list. The product does (section 3.6).
- Its form is in English only.

## Build and run

I build it with clang and the Windows SDK, from PowerShell:

```powershell
pwsh -NoProfile -File prototypes/settings-windows/build.ps1
```

The result is `prototypes/settings-windows/build/pulsa-settings-prototype.exe`, which git ignores. Start it on a file of invented sites:

```powershell
prototypes/settings-windows/build/pulsa-settings-prototype.exe --sites-file "$env:TEMP\pulsa-prototype-sites.txt" --log "$env:TEMP\pulsa-settings-prototype.log"
```

To start it from the tray, build both prototypes and give the tray the same file:

```powershell
prototypes/tray-windows/build/pulsa-tray-prototype.exe --sites-file "$env:TEMP\pulsa-prototype-sites.txt" --log "$env:TEMP\pulsa-tray-prototype.log"
```

## Scripted checks

```powershell
pwsh -NoProfile -File prototypes/settings-windows/check.ps1
```

The script needs both prototypes built. It works the form from outside the process, with the messages that clicks and keys would cause, and reads the form, the sites file and the logs. A second part starts the settings program from the tray menu, edits the list and reads what the tray does when the window closes. It ends with a count of passed and failed checks.

The window really appears while the checks run, without taking the focus. The confirmation dialog of "Remove" does take it, for an instant.

The script saves pictures of the form in `build/check/`. The window draws them itself, so nothing else on the screen is in them.

## Manual checks

A script cannot stand in for a person here. These checks wait for me at the machine:

1. Start the tray prototype on a sites file, open its menu and choose "Settings". The window opens in front.
2. Add a site, with the mouse alone. The list shows it.
3. Edit a site with the keyboard alone: Tab between the fields, an Alt letter to jump, Enter to save.
4. Type a sequence. It shows as dots until "Show the sequence" is ticked.
5. Choose "Settings" in the tray menu again. The same window comes to the front; no second one opens.
6. Close the window and open the tray menu. It shows the edited list, and a site that was open is still open.
7. Move the window to a monitor with another scale. The form stays sharp and nothing is cut.
8. Switch Windows to dark mode and to a high-contrast theme, and note what the form does in each.
9. Turn Narrator on and walk the form. Each field is announced with its label.
