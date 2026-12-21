---
read-when: When locating a component or changing the repository structure.
---

# Repository layout

```text
README.md                 What Pulsa is, its status and how to work on it
.env.example              The keys of .env, which git ignores: the hosts of the gate's lanes
LICENSE                   The GNU General Public License, version 3, official text; Pulsa is GPL-3.0-or-later
NOTICE                    The third-party code compiled into Pulsa: origin, pinned commit and license text
allowed_signers           The public key for the pulsa-release SSH namespace
.github/workflows/release.yml  Hosted tag builds, manual rehearsals, queue times and draft creation
CMakeLists.txt            The build: C++23, static third-party code, the core, the CLI, the tray and the tests
cmake/
  PulsaWarnings.cmake     The warnings of Pulsa's own targets, as errors
  build-id.cpp.in         Keeps the version and full commit ID in each program
  PulsaVersion.cmake      Stamps the version and the commit into version.hpp
  PulsaDependencies.cmake Third-party code at its pinned commit: yaml-cpp
schema/
  pulsa-v1.schema.json    The configuration format, version 1, as JSON Schema 2020-12: a local file
  pulsa-v1-remote.schema.json  The same for a file a source points at; derived by tests/schema/check_schema.py
  LICENSE                 The MIT License of the schemas; the rest of Pulsa is GPL-3.0-or-later
src/
  core/                   pulsa-core, a static library with no interface code
    include/pulsa/        Its public headers: config.hpp (schema v1 and its loader), net.hpp (the Network interface),
                          engine.hpp (the knock engine and the state machine), store.hpp (the local
                          configuration and the site operations), service.hpp (the core's thread and its
                          snapshots), monitor.hpp (the network monitor), files.hpp (private files), paths.hpp,
                          process.hpp (a child process), gh.hpp (reading through gh), sources.hpp (the sources' cache)
    config.cpp            The loader: keys, values, limits and defaults of schema v1
    yaml_scan.cpp         The first pass over the YAML events: plain subset, depth and duplicate keys
    net.cpp               The system network: resolve, TCP and UDP knocks and the TCP probe, on Winsock or BSD sockets
    engine.cpp            The engine: probe first, the sequence at its pace, the probe retries, and the states
    monitor.cpp           The network monitor: the native event source of each system, the pause, the comparison and the resume
    service.cpp           The core's thread: queued commands, one per site, snapshots in order, the estimate and the network change
    site_state.cpp        site_state.hpp and the local shared memory that carries the tray's site indicators to Settings
    store.cpp             pulsa.yaml and sites.yaml together; add, edit and remove rewrite sites.yaml alone
    files.cpp             Files and folders the user alone can read: 0600 and 0700, or a protected ACL
    paths.cpp             The per-user configuration folder of each system
    process.cpp           A child process with an explicit environment, its output and a timeout, with no shell
    gh.cpp                GhFetcher: a file of a GitHub repository through gh, as the account a source names
    sources.cpp           The sources: refresh into the private cache, the held change, accept, and their sites for load_local
  cli/
    main.cpp              pulsa, the command-line program: list, status, open, close, check, site, source, network and version
  tray/                   The tray: pulsa-tray-model, shared and with no UI code, and the backend of each system
    include/pulsa/tray.hpp  The view (icon state, tooltip, menu model), the menu identifiers and TrayController
    model.cpp             build_view and parse_action: the view of a snapshot, a pure function
    controller.cpp        TrayController: the configuration folder, the Service and the network monitor
    icon.cpp              The shared colour tray icon and its animation frames
    windows/              pulsa-tray on Windows: main.cpp (Shell_NotifyIcon), panel.cpp and panel.hpp (site switches), the manifest, pulsa.rc and pulsa.ico
    macos/                pulsa-tray.app on macOS: main.mm (NSStatusItem, NSPopover, SIGHUP and SIGTERM) with Info.plist.in and pulsa.icns
    linux/                pulsa-tray on Linux: main.cpp (StatusNotifierItem and dbusmenu over sd-bus), pulsa.desktop and pulsa.svg
  settings/               The settings window: pulsa-settings-model, shared and with no UI code, and the window of each system
    include/pulsa/settings.hpp  The form as text, the list entries and the Editor over the core's site operations
    include/pulsa/startup.hpp  Reads and changes the tray's per-user login entry
    windows/startup.cpp   The Startup shortcut beside the installer's other Start menu entries
    startup_posix.*       The macOS LaunchAgent, Linux desktop entry and installer receipt
    model.cpp             The Editor: site fields, live indicators, validation, saving and GitHub imports
    windows/              pulsa-settings on Windows: main.cpp (a Win32 form) and its manifest
    macos/                pulsa-settings.app on macOS: main.mm (an AppKit window) and Info.plist.in
    linux/                pulsa-settings on Linux: main.cpp (a GTK 4 window)
tests/
  harness.hpp, .cpp       A small test harness of Pulsa's own, run by CTest
  test_config.cpp         The loader's tests
  test_engine.cpp         The state machine over a fake network
  test_net.cpp            The system network over loopback
  test_service.cpp        The core's thread over the fake network
  test_monitor.cpp        The network monitor with a state and a clock of its own, and the system's state and source
  test_tray.cpp           The tray logo, site switches, menu actions, controller and file watcher over a fake network
  tray/check-windows.ps1  Scripted checks of the real pulsa-tray on Windows, read from outside the process
  tray/check-macos.sh     Scripted checks of the real pulsa-tray.app on macOS, through its trace and signals
  tray/check-linux.sh     Scripted checks of the real pulsa-tray on Linux, over D-Bus with busctl as a host would
  tray/linux.sh           Runs the tray's and the settings window's Linux checks in a container (Containerfile.linux)
  tray/stand_in_watcher.cpp  A stand-in StatusNotifierWatcher for that private bus; test code only
  settings/check-windows.ps1  Scripted checks of the real pulsa-settings on Windows, and of its start from the tray
  settings/check-macos.sh  Scripted checks of the real pulsa-settings.app on macOS, through its trace, and of its start from the tray
  settings/check-linux.sh  Scripted checks of the real pulsa-settings on Linux, with real keys on a private display, and of its start from the tray
  fake_network.hpp        The fake Network of the engine and service tests
  test_store.cpp          The site operations and the private files, in a throwaway folder
  test_sources.cpp        Reading through gh with fake_gh, the cache, the held change and its acceptance
  fake_gh.cpp             fake-gh, a stand-in for gh driven by a file of its own; test code only
  cli_source_setup.cmake  Writes the folder and the fake-gh answers of the CLI's source tests
  data/                   Synthetic configurations: valid/ and invalid/; remote- is a remote file, loader-only- a rule no schema states
  schema/check_schema.py  Checks those configurations against the JSON Schema, and the remote schema against the local one
  lab/                    The lab: lab.sh, the reference servers in Containerfile.server and server.sh, Pulsa in Containerfile.client
  fuzz/                   fuzz.sh and its Containerfile: the unit tests under ASan and UBSan, and the libFuzzer target of the configuration with its seeds and dictionary
docs/
  brief.md                The founding brief, in Spanish: purpose, the two reference servers and what the design document must deliver
  releasing.md            Rehearsal, tag, local signature and recovery
  design.md               The design document, approved: sources, threat model, architecture, tray and schema, proof plan, phases and the decisions taken
prototypes/               Throwaway programs that answer a question of the design document; never product code
  build-matrix/           The build matrix of phase 0: one C++23 probe per feature, CMakeLists.txt, check.ps1 and check.sh, and yaml-cpp at a pinned commit in a Containerfile
  syn-capture/            The one-SYN capture: knock-client.cpp, and server.sh, a throwaway capture container on a Linux host with Docker
  tray-windows/           The Windows tray prototype: main.cpp, build.ps1, the scripted checks in check.ps1 and a README with the manual ones
  settings-windows/       The Windows settings prototype, started from the tray one: main.cpp, build.ps1, the scripted checks in check.ps1 and a README with the manual ones
  tray-macos/             The macOS tray prototype, for Apple silicon: main.mm, build.sh, the scripted checks in check.sh and a README with the manual ones
  settings-macos/         The macOS settings prototype, for Apple silicon, started from the tray one: main.mm, build.sh, the scripted checks in check.sh and a README with the manual ones
  tray-linux/             The Linux tray prototype, on sd-bus: main.cpp, build.sh, the scripted checks in check.sh and a README with the manual ones
  settings-linux/         The Linux settings prototype, on GTK 4, started from the tray one: main.cpp, build.sh, the scripted checks in check.sh, a Containerfile to run them with no desktop and a README with the manual ones
scripts/
  Containerfile.release   Pinned Linux release base and build tools
  release-linux.sh        Builds a committed archive in the release container
  package-*               Package checks for Windows, macOS and Linux
  draft-release.cjs       Assembles a draft from three workflow artifacts
  sign-release.sh         Checks the draft against the run, signs locally and publishes
  install.sh, install.ps1 Per-user installation after signature and checksum verification
  test-release.sh         Offline draft and signing checks
  test-install.*          Installer checks with disposable keys and temporary directories
  health.sh               Every checker the repository has, read-only
  gate.sh                 The local gate: the committed HEAD on the win, mac and linux lanes, and a marker when all pass
  gate-lane.sh            One lane, run inside a clean copy of the commit
  test-health-args.sh     Its argument checks: an invocation that would run nothing is refused
  gh-as-owner.sh          Runs one gh command as the owner of origin, without switching gh's active account
  test-gh-as-owner.sh     Its tests, with a fake gh: no network, no keyring
  test-githooks.sh        The hooks' tests, in throwaway repositories
.githooks/
  ai-attribution.sh       Finds AI attribution in a commit, tag or PR text
  commit-msg              Rejects a commit message that carries it
  pre-push                Rejects a pushed commit that carries it; on a branch push, verifies the rendered harness
ai/                       The only hand-edited agent guidance
  main.md                 Master of the entry files (.claude/CLAUDE.md and AGENTS.md)
  harness.yaml            The render map: which master goes where for each tool
  rules/                  Rules a tool reads before editing the paths they name
  context/                Documents read on demand
  skills/                 One folder per skill
  scripts/                sync.py, the renderer, and the harness test suites
.claude/                  Rendered for Claude Code; settings.json is hand-edited
AGENTS.md                 Rendered for Codex
.codex/                   Rendered for Codex; config.toml is hand-edited
.agents/skills/           Rendered for Codex
```

`prototypes/` is not product code, and `src/` never builds on it. The tray layers join `src/` in their phase. A build goes to `build/`, which git ignores.

## Outside the repository

- `~/.wt/pulsa/`: the worktrees `work-issue` creates, one per issue. `PULSA_WT_ROOT` replaces `~/.wt`.
- `<git-common-dir>/pulsa-coordination/`: the private registry and journals of `wu-coordinate-tasks` and the unpublished drafts of `wu-container`. Never tracked.
- Temporary clones of the projects under study live outside this repository and are deleted when the study ends.
