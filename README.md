# <img src="src/tray/linux/pulsa.svg" width="40" height="40" alt="" /> Pulsa

A port knocking client that lives in the system tray, for Windows, macOS and Linux.

Pulsa comes from the Latin _pulsare_, to knock on a door. In Spanish it is also the gesture of pressing an icon, which is all it should take to open a site: one click on the tray, and one more to close it.

## Status

Pulsa has an approved design and the code of its first phase: a core that loads the configuration, knocks and confirms with a probe, and a CLI over it. The tray runs on Windows, macOS and Linux, with a settings window that adds, edits and removes sites. Sites can also come from a file in a private GitHub repository, read through the `gh` session of the PC, with a cache for offline use and a review of any change to a known site.

[The founding brief](docs/brief.md) (in Spanish) says what the project is, and [the design document](docs/design.md) answers it. I approved it on 2026-12-19.

## Install

The commands below install the latest [signed release](https://github.com/LuisPalacios/pulsa/releases/latest).

The installers run as your user. Review the [Bash script](scripts/install.sh) or [PowerShell script](scripts/install.ps1) before running it. Each uses OpenSSH with `ssh-keygen -Y verify` to check the release signature and then checks the package hash before extraction.

### Windows x64

```powershell
irm https://raw.githubusercontent.com/LuisPalacios/pulsa/main/scripts/install.ps1 | iex
```

Open Pulsa from the Start menu. The programs live in `%LOCALAPPDATA%\Programs\Pulsa`.

### macOS on Apple silicon and Linux x86_64

```bash
bash <(curl -fsSL https://raw.githubusercontent.com/LuisPalacios/pulsa/main/scripts/install.sh)
```

On macOS, open Pulsa in Applications or your own Applications folder. On Linux, open Pulsa in the desktop menu. I test against Ubuntu 24.04 with libsystemd for the tray and GTK 4 for Settings. Add `~/.local/bin` to your shell's `PATH` for the CLI.

### Use the tray

Click the tray icon to see the installed version at the top of the panel. The Settings title shows it too. Choose **About…** for the version, copyright and a link to the project on GitHub.

Click the Pulsa icon, then click anywhere on a site's row to open or close it. On Windows and macOS the panel stays open. The switch is muted red when closed and green once a probe confirms access. It moves on a turquoise background while the row shows **Connecting…**, **Disconnecting…** or **Checking…**. Click outside the panel or press Escape to dismiss it.

On Linux the desktop controls the switch appearance and when the menu closes. Pulsa shows progress beside the site name. On all three systems a neutral switch means Pulsa has no confirmed result. A busy site, a pending source change or an open site without a close sequence disables the switch.

The white P stays in place. A red ring means all sites are closed. The turquoise centre animates while Pulsa works. A green dot means at least one site is open. A grey dash means the overall state is unknown.

Pulsa picks up local edits automatically. It refreshes GitHub sources at startup, when you close **Settings** and when you change the source definitions. To refresh on demand, run `pulsa source refresh`.

### Manage sites

Open **Settings** from the tray. Under **Sites**, a green dot means open, a muted red dot means closed and a light turquoise dot means work is in progress. A grey dot means there is no current confirmation. Settings reads the tray's state without sending another probe.

Choose **Import sites from GitHub**, enter the **gh Account** and paste the file page or raw URL in **Raw Link**. Select **Import**. Pulsa reads the file using that account's local `gh` session. Select an entry under **Saved imports** to update or remove it. Choose **New** to clear the fields or **Close** to return to your site edit. You can also use `pulsa source add <account> <link>`.

### Start at sign-in

The installer enables **Start Pulsa when I sign in** on a fresh install. To turn it off, open **Settings** from the tray and clear the checkbox. Settings applies your choice immediately, even with an unsaved site edit. A separate profile started with `--config-dir` hides this setting.

Running the installer again keeps your choice, including when you upgrade. Pass `--autostart` to explicitly turn it back on. A full uninstall followed by a new install starts with the checkbox selected again.

### Updates and manual downloads

Rerun the same install command to update. Save any edits and close Settings first. You can leave the tray running. The installer verifies the download, asks the installed tray to quit if it needs replacing, then restarts it if it was running. An unchanged installation keeps running. Your sites and sign-in choice stay in place.

If you started Pulsa with custom options, quit it first and restart it with those options after updating. With a saved script, pass `--version v1.2.3` to select a version or `--uninstall` alone to remove the programs and keep your configuration.

I sign the release manifest with SSH. The first builds have no Windows publisher certificate or Apple notarization. For a manual download, [verify the signature and checksums](docs/releasing.md#verify-a-download) first. On Windows, extract the ZIP and open `pulsa-tray.exe`. If SmartScreen warns, review the file under **More info** before choosing **Run anyway**. On macOS, move `Pulsa.app` to Applications and open it. If macOS blocks it, review the entry in **System Settings → Privacy & Security** before choosing **Open Anyway**.

## What it will do

I keep services behind firewalls that only open after a knock. Today that means a script per server and a terminal. I want the WireGuard and Tailscale experience instead: an icon in the tray, a list of sites, and "click to open/close" on each.

- A client in C++ with CMake, built as a core without an interface, a CLI and a thin tray layer on top.
- Sites described in YAML: host, ports, protocol, cadence and probe.
- Configuration loaded from a local file or from a URL, typically a private GitHub repository read with the `gh` session of the PC. The source names which `gh` account to use.
- "Open" is shown only after a probe confirms it, never because the knock was sent.
- It reacts to network changes and needs no administrator privileges.

The format is published as JSON Schema in [`schema/`](schema/), for editors and for a server that offers its users a file of sites. [The design document](docs/design.md), section 4.3, says how to use it.

The starting point is two kinds of server it must open: a native nftables knock (UDP datagrams in order, over IPv4 and IPv6) and a classic knockd sequence (TCP SYN packets), each followed by a TCP probe. An authenticated mode, on the letmein protocol, comes second.

## License

GPL-3.0-or-later. The [`LICENSE`](LICENSE) file holds the license's official text.

The JSON Schemas of the configuration format, in [`schema/`](schema/), are under the MIT License instead, in [`schema/LICENSE`](schema/LICENSE), so that any client or server can use the format.

## Working on this repository

The backlog is the [issue list](https://github.com/LuisPalacios/pulsa/issues). I work with AI coding agents, and the repository carries their instructions:

- `ai/` holds the only hand-edited agent guidance: the entry instructions, rules, on-demand context and skills.
- `uv run ai/scripts/sync.py sync` renders it for Claude Code (`.claude/`) and for Codex (`AGENTS.md`, `.codex/`, `.agents/skills/`). The rendered files are never edited by hand.
- `./scripts/health.sh` runs every check the repository has on this machine.
- `./scripts/gate.sh` is the gate a commit passes before it reaches `main`: the build and the tests on Windows, macOS and Linux, with the lab of reference servers in containers on Linux.

I build and test with CMake and each system's own C++23 compiler:

```bash
cmake -S . -B build/dev
cmake --build build/dev
ctest --test-dir build/dev -C Debug --output-on-failure
```

Set a clone up once:

```bash
git config core.hooksPath .githooks
```

The hooks reject any commit or push whose message credits an AI tool. Commits here are the author's own work.

The checks need `uv`, `pnpm`, `node` and `shellcheck` on the `PATH`.
