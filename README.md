# Pulsa

A port knocking client that lives in the system tray, for Windows, macOS and Linux.

Pulsa comes from the Latin _pulsare_, to knock on a door. In Spanish it is also the gesture of pressing an icon, which is all it should take to open a site: one click on the tray, and one more to close it.

## Status

Pulsa has an approved design and the code of its first phase: a core that loads the configuration, knocks and confirms with a probe, and a CLI over it. The tray runs on Windows, macOS and Linux, with a settings window that adds, edits and removes sites. Sites can also come from a file in a private GitHub repository, read through the `gh` session of the PC, with a cache for offline use and a review of any change to a known site. Adding one takes the `gh` account and the link to the file: `pulsa source add <account> <link>`, or the Sources section of the settings window, which reads the file at once and says whether it worked. There are no releases yet, and nothing to install. [The founding brief](docs/brief.md) (in Spanish) says what the project is, and [the design document](docs/design.md) answers it; I approved it on 2026-12-19.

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
