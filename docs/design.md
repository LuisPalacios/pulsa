# Pulsa design document

- I approved the twelve decisions in section 6.2 on 2026-12-19 and revised decision 8 and section 6.3 on 2026-12-21.
- I consulted the original sources on 2026-12-19. I give the date for later sources where I cite them. Section 1.5 names the page I could not read.
- The design covers the six points in [the brief](brief.md).

## How to read this document

- A citation such as `[knock] src/knock.c:158` points into a repository at the commit listed in section 1.1. A URL is a web source.
- **Proposal** marks a recommendation that waits for my decision.
- **Decided** marks a proposal that a decision of section 6.2 settled.
- **Inference** marks a reading of the sources that no source states in so many words.
- **Observed** marks what the container lab of section 1.11 or a prototype of section 4.2 measured.
- **Not verified** marks what could not be checked in a source. Section 7 collects all of it.
- Third-party code was read, never built. Two packaged programs ran, and only inside containers: Debian's knockd and its `knock` client (section 1.11). The clones lived outside this repository and were deleted when the study ended.
- Every example uses documentation addresses (`192.0.2.0/24`, `2001:db8::/32`, `example.org`) and invented ports.

## 1. Sources and prior art

### 1.1 Repositories studied

All clones were shallow, so "last commit" is the date of the newest commit only.

| Key      | Repository                                                  | Commit                                     | Last commit | License, read in the repository                                                                |
| -------- | ----------------------------------------------------------- | ------------------------------------------ | ----------- | ---------------------------------------------------------------------------------------------- |
| knock    | `github.com/jvinet/knock`                                   | `cb163f1509f57698c40a1bd8d1d6891af608a18b` | 2021-04-28  | GPL-2.0-or-later: `COPYING` is GPL v2, headers add "any later version" (`src/knock.c:8-9`)     |
| knockr   | `github.com/mwyvr/knockr`                                   | `2a32321762f5f388513a25029b7108192bfdcc7c` | 2026-08-06  | MIT (`LICENSE:1-3`)                                                                            |
| knockles | `github.com/eeriedusk/knockles`                             | `821d5c7e48a24d6f98a77fda1cc7f4ccad307e4a` | 2023-08-23  | Apache-2.0 (`LICENSE:1-3`); the eBPF file declares "Dual BSD/GPL"                              |
| fwknop   | `github.com/mrash/fwknop`                                   | `0edd33841771a73ff178b334c48e1f4389d656ac` | 2026-06-01  | GPL-2.0-or-later: `COPYING` is GPL v2, headers add "any later version" (`lib/fko.h:14-17`)     |
| letmein  | `github.com/mbuesch/letmein`                                | `e121d98835d0617ab20530dece2269f08fd9341a` | 2026-12-11  | MIT OR Apache-2.0 (`Cargo.toml:21`, `LICENSE-MIT`, `LICENSE-APACHE`)                           |
| openspa  | `github.com/greenstatic/openspa`                            | `edc748cfbcd34acb2865e24fdd1430c941bed0e5` | 2023-01-25  | MIT (`LICENSE:1-4`); the server-only eBPF program is GPL-2.0                                   |
| wg       | `github.com/WireGuard/wireguard-windows`                    | `6ece77bc487c8aa697e3c092197621c4f3e5ccb8` | 2026-09-22  | MIT (`COPYING:1-20`)                                                                           |
| ts       | `github.com/tailscale/tailscale`                            | `6f3a7a0da92249fbf42880a18bb4649567fda9cb` | 2026-12-18  | BSD-3-Clause (`LICENSE:1-3`)                                                                   |
| fyne     | `github.com/fyne-io/systray`                                | `c258127a252a5876a7f754aaf4f3bf49fe26eecd` | 2026-12-06  | Apache-2.0 (`LICENSE:1-3`)                                                                     |
| sdl      | `github.com/libsdl-org/SDL`                                 | `40c03e4a9150d1d69095b2f90fe55bdea2193d45` | 2026-12-18  | zlib (`LICENSE.txt:1-17`)                                                                      |
| aya      | `github.com/AyatanaIndicators/libayatana-appindicator`      | `836356daa20c833cbc051c77c6b4f97c94de5e61` | 2026-10-12  | LGPL-2.1 or LGPL-3 for the library (`src/app-indicator.c:13-19`)                               |
| ayag     | `github.com/AyatanaIndicators/libayatana-appindicator-glib` | `4fa65d8ce1a7f1a1f22cefe3d5bdd47667f188d0` | 2026-06-14  | GPL-3 (`src/ayatana-appindicator.c:6-8`)                                                       |
| gse      | `github.com/ubuntu/gnome-shell-extension-appindicator`      | `fbc758a467d816ad5d6e9a81148ee7b6b7ba1287` | 2026-10-05  | GPL-2.0-or-later: `LICENSE` is GPL v2, headers add "any later version" (`appIndicator.js:5-6`) |
| ksni     | `github.com/KDE/kstatusnotifieritem`                        | `0887ca895480c6925254d9792bf16e3473a6173b` | 2026-12-19  | LGPL-2.0-or-later (`LICENSES/LGPL-2.0-or-later.txt`)                                           |
| zs       | `github.com/zserge/tray`                                    | `8dd1358b92562faf7c032cf5362fa97cbc7e13e9` | 2018-07-31  | MIT (`LICENSE:1-3`)                                                                            |
| tpp      | `github.com/Soundux/traypp`                                 | `698db7d58dd450cc9e30dc12d3bd0c5ca4d6a5b1` | 2022-04-04  | MIT (`LICENSE:1-3`)                                                                            |
| dm       | `github.com/dmikushin/tray`                                 | `9db55bd7a8130b931025b8485c7887e1a989dd56` | 2024-08-31  | MIT (`LICENSE:1-3`)                                                                            |
| lb       | `github.com/LizardByte/tray`                                | `a571e6c1507cc1480c4802e26684061a08695f32` | 2026-12-13  | MIT (`LICENSE:1-3`)                                                                            |
| yaml-cpp | `github.com/jbeder/yaml-cpp`                                | `fce6a3c2ead8ac4146e7f6345f8e34b63f989311` | 2026-12-14  | MIT (`LICENSE`)                                                                                |
| ryml     | `github.com/biojppm/rapidyaml`                              | `111ce2354645dbce29aee191d7f1d38135e30a92` | 2026-12-18  | MIT (`LICENSE.txt`)                                                                            |
| libyaml  | `github.com/yaml/libyaml`                                   | `1ebd83d894d4fc476a23977e85a2164c28aadf6b` | 2026-11-23  | MIT (`License`)                                                                                |
| libfyaml | `github.com/pantoniou/libfyaml`                             | `b39cd5a09f0ef2c5fc9421f47f79f185db4ff98e` | 2026-12-09  | MIT (`LICENSE`)                                                                                |

### 1.2 The knock family

**knock and knockd** are the reference pair of classic port knocking, in C. The project is dormant: no commit on its main branch since April 2021.

- The client sends a TCP knock with a non-blocking `connect()` followed at once by `close()`, and no raw socket (`[knock] src/knock.c:143-164`).
- A UDP knock carries one NUL byte; it is not empty (`[knock] src/knock.c:158`).
- The client resolves the host again for every port and uses only the first result (`[knock] src/knock.c:127`). A host with several records can have its sequence split across addresses. **Inference.**
- The server captures with libpcap, so the knock ports stay closed (`[knock] doc/knockd.1.in:7-14`, `src/knockd.c:244`).
- `seq_timeout` covers the whole sequence, counted from the first knock (`[knock] src/knockd.c:1761`, `:1866`).
- A hit on one of the door's ports that is not the expected one invalidates the attempt (`[knock] src/knockd.c:1825-1830`). A retransmitted SYN can therefore break a knock. **Observed:** one retransmission was enough (section 1.11).
- A TCP packet whose flags do not match `tcpflags` is ignored (`[knock] src/knockd.c:1821-1824`).
- The UDP payload is never inspected (`[knock] src/knockd.c:1677-1682`).

Its configuration is an INI file. The shipped example (`[knock] knockd.conf:1-8`):

```ini
[openSSH]
    sequence    = 7000,8000,9000
    seq_timeout = 5
    command     = /usr/sbin/iptables -A INPUT -s %IP% -p tcp --dport 22 -j ACCEPT
    tcpflags    = syn
```

A sequence can mix protocols per port, as in `2222:udp,3333:tcp,4444:udp` (`[knock] doc/knockd.1.in:89-95`).

**knockr** is a maintained Go client with no server.

- A TCP knock is a blocking dial with a one-second timeout (`[knockr] knockr.go:332-345`).
- A UDP knock carries four fixed bytes (`[knockr] knockr.go:52`).
- It resolves the host once and pins one address, because a host with several records "could round-robin between knocks and break the sequence" (`[knockr] knockr.go:265-310`).
- One protocol covers the whole sequence; it cannot mix TCP and UDP (`[knockr] knockr.go:98`, `:321`).
- It has named profiles in `~/.ssh/knockr.conf`, refuses a profile file that group or others can read, and can verify a port after the knock (`[knockr] profile.go:16-48`, `knockr.go:168-203`).

**knockles** is a self-declared demonstration, not a tool (`[knockles] README.md:1-2`). Its client forges one SYN with scapy and hides an HMAC-MD5 time code in the IP ID, the sequence number and the window (`[knockles] src/knuckknock.py:16-30`). An unprivileged process cannot set those fields, so Pulsa cannot speak it. **Inference.**

### 1.3 The SPA family

**fwknop** is the original single packet authorization: a client, a daemon and the `libfko` library, in C. Its upstream is slow: the changelog shows one release since 2018 (`[fwknop] ChangeLog:1`, `:23`).

- One UDP datagram to port 62201, never acknowledged (`[fwknop] client/fwknop.8.in:66`, `doc/fwknop.man.asciidoc:1047-1050`).
- AES-256-CBC with a key derived by a single-pass MD5 chain (`[fwknop] lib/cipher_funcs.c:176-198`), and an HMAC that is still optional (`[fwknop] README.md:30-31`).
- Replay protection is a persistent digest cache plus a 120-second clock window (`[fwknop] README.md:115-117`, `doc/fwknopd.man.asciidoc:281-293`).
- The address to open travels inside the packet, or the server takes the packet source. It is IPv4 only (`[fwknop] lib/fko_message.c:67`).
- The server supports iptables, firewalld, pf and ipfw. nftables works only through custom scripts (`[fwknop] README.md:12-15`).
- The wire details needed to interoperate (prefix stripping, the exact key derivation, what the HMAC covers) are only in GPL source, not in a specification. **Inference** from reading the manual beside the code.
- On Windows, `libfko` seeds `rand()` from the clock for salts and generated keys (`[fwknop] lib/cipher_funcs.c:61-73`). Linking it unmodified there would be unsafe. **Inference.**

**letmein** is an actively maintained Rust project: a client, a network-facing daemon and a root firewall daemon.

- It is not a single packet. Four 56-byte messages form a challenge-response: knock, challenge, response, come in (`[letmein] doc/PROTOCOL.md:3-12`, `:71-78`).
- Authentication is HMAC-SHA3-256 with a 256-bit shared key and no encryption (`[letmein] doc/PROTOCOL.md:207-215`).
- The server's random challenge gives replay protection without clocks and without a persistent cache (`[letmein] doc/PROTOCOL.md:140-141`).
- The server opens the port for the peer address of the connection (`[letmein] letmeind/src/protocol.rs:228`).
- It "defaults to TCP port 5800, but it can be configured to any TCP or UDP port" (`[letmein] README.md:21`), and the client knocks over IPv4 and IPv6 (`[letmein] letmein/src/command/knock.rs:259-266`).
- A `revoke` operation closes the port early (`[letmein] doc/PROTOCOL.md:80-87`).
- The server is Linux and nftables only (`[letmein] README.md:15-16`, `:138`).
- The protocol has a written specification (`[letmein] doc/PROTOCOL.md`), and the repository carries exact test vectors (`[letmein] letmein-proto/src/lib.rs:459-520`).
- Its own security notes state two weaknesses: behind a NAT "the port will be opened for the whole NATed network", and an active attacker can relay the exchange because the HMAC does not include the peer address (`[letmein] SECURITY.md:103-109`).

**OpenSPA** is dormant and calls itself unstable: "We WILL break it during development" (`[openspa] README.md:13-15`). Its README lists replay attack prevention as planned (`[openspa] README.md:66`), and its protocol document is out of step with its code: it shows as reserved the header bytes where the code puts a proof (`[openspa] docs/protocol.md:11-13`, `pkg/openspalib/header.go:42-48`). I take ideas from it and nothing else.

### 1.4 What each project gives Pulsa

An idea, a design or a format can be taken freely. Code that is copied or linked carries its license and goes into `NOTICE`.

| Project       | Code to incorporate                      | Library to link                                    | Protocol to interoperate with          | Real server for tests              | Ideas                                                                                         |
| ------------- | ---------------------------------------- | -------------------------------------------------- | -------------------------------------- | ---------------------------------- | --------------------------------------------------------------------------------------------- |
| knock, knockd | No: GPL, and about 200 POSIX-only lines  | No library exists                                  | **Yes**, the classic reference         | **Yes**, knockd in a container     | `port[:proto]`, delay in milliseconds, connect then close                                     |
| knockr        | No: Go                                   | No                                                 | Nothing new                            | No                                 | Named profiles, secret-file permission check, pinned resolution, verification after the knock |
| knockles      | No                                       | No                                                 | No: needs raw sockets                  | No                                 | None; it marks the boundary of what an unprivileged client can do                             |
| fwknop        | No: GPL                                  | `libfko`, at the price of GPL for the whole client | Possible, as a native reimplementation | Yes, `fwknopd` in a container      | Named stanzas, key generation into the profile, explicit / resolved / source address          |
| letmein       | Permitted by the license, but it is Rust | Not as shipped: no C interface                     | **Yes**, the cheapest to implement     | Yes, Linux container with nftables | Abstract user and resource identifiers, `revoke`, a hook that knocks before `ssh` connects    |
| OpenSPA       | No                                       | No                                                 | No                                     | Experiments only                   | One profile file per server, a response that carries the granted duration                     |

### 1.5 The nftables port knocking example

The wiki page `https://wiki.nftables.org/wiki-nftables/index.php/Port_knocking_example` sits behind a proof-of-work bot check. I did not work around it, so **the wiki text itself is not verified**. This section rests on four other sources:

- the nftables project's own test case `tests/shell/testcases/nft-f/0032pknock_0`, read at `https://sources.debian.org/src/nftables/latest/tests/shell/testcases/nft-f/0032pknock_0/`;
- two netfilter mailing-list messages that quote the wiki, `https://www.spinics.net/lists/netfilter/msg60651.html` and `https://www.spinics.net/lists/netfilter/msg60671.html`;
- the kernel source `https://raw.githubusercontent.com/torvalds/linux/master/net/netfilter/nft_dynset.c`;
- the manual page `https://manpages.debian.org/unstable/nftables/nft.8.en.html`.

The test case works with two sets that have `flags timeout`: `clients_ipv4` holds allowed addresses, and `candidates_ipv4` holds the pair "source address . next expected port".

```nft
tcp dport 10001 add @candidates_ipv4 {ip saddr . 10002 timeout 1s}
tcp dport 10002 ip saddr . tcp dport @candidates_ipv4 add @candidates_ipv4 {ip saddr . 10003 timeout 1s}
tcp dport 10005 ip saddr . tcp dport @candidates_ipv4 add @clients_ipv4 {ip saddr timeout 600s}
tcp dport $guarded_ports ip saddr @clients_ipv4 counter accept
```

Four properties follow, and each one shapes the client:

- **The window is per step.** Each candidate element has its own timeout. knockd instead has one window for the whole sequence.
- **An out-of-order knock is ignored**, not punished. Nothing is deleted and nothing resets. knockd instead invalidates the attempt. **Observed** in both servers (section 1.11).
- **Any segment counts.** The rules match on the destination port only, so the server does not require a SYN, and a UDP variant does not read the payload.
- **Sets are per family.** IPv4 and IPv6 need a pair of sets each, and every knock rule is written twice.

The first reference server of the brief (UDP, a window per step, a long allowance and a port that closes) fits this pattern with `udp dport`, longer timeouts, `update` in place of `add` so that a new knock restarts the allowance, and a `delete @clients { ip saddr }` rule for the close port. The kernel supports deletion from the packet path (`nft_dynset.c`). That variant is **my extrapolation**. It loads and behaves as described in a container (section 1.11). It is still not the wiki's text.

### 1.6 Other clients

A web survey found no desktop port knocking client with a tray or menu bar mode. The desktop clients found are command-line tools or plain windows: `ericfinger/connection` (AGPL-3, TOML presets), `jp-bennett/fwknop-gui` (GPL-3, wxWidgets), `SeppPenner/PortKnocker` (MIT) and others. The pinned interfaces found are mobile apps, such as `impalex/knockonports` (Apache-2.0), and one browser extension. Each of those licenses was read in the project's license file, through the GitHub API.

One daemon deserves a note: `loic-rosset-ltd/knock-daemon` (Apache-2.0 file read) is a Rust replacement for knockd that reads knockd configuration files and tolerates retransmitted knocks.

The survey came from a handful of searches. A tray client may exist that they did not surface.

### 1.7 Tray specifications

**Windows.** `Shell_NotifyIcon` and `NOTIFYICONDATA` (`https://learn.microsoft.com/en-us/windows/win32/api/shellapi/nf-shellapi-shell_notifyiconw`, `https://learn.microsoft.com/en-us/windows/win32/api/shellapi/ns-shellapi-notifyicondataw`).

- `NIM_ADD` adds the icon, `NIM_MODIFY` changes icon and tooltip, and `NIM_SETVERSION` "must be called every time a notification area icon is added".
- Microsoft recommends `NOTIFYICON_VERSION_4`.
- A GUID can identify the icon, but "the path of the binary file is included in the registration of the icon's GUID and cannot be changed", unless the binaries are Authenticode-signed by the same company.
- The taskbar broadcasts the registered message `TaskbarCreated` when Explorer restarts, and the application must add its icons again (`https://learn.microsoft.com/en-us/windows/win32/shell/taskbar`).
- A message-only window "does not receive broadcast messages" (`https://learn.microsoft.com/en-us/windows/win32/winmsg/window-features`). The hidden window must therefore be an ordinary top-level window. **Inference.**
- The window must be the foreground window before `TrackPopupMenu`, or the menu does not close when the user clicks elsewhere (`https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-trackpopupmenu`).
- None of these pages states a privilege requirement. That a standard user can own a tray icon is an **inference** from that absence.

**macOS.** `NSStatusBar`, `NSStatusItem` and `NSMenu` (`https://developer.apple.com/documentation/appkit/nsstatusitem`).

- `statusItem(withLength:)` creates the item and adds it to the menu bar. Its `button` holds the image and its `menu` holds the pull-down menu.
- A template image, "only black and clear colors", follows the light and dark menu bar (`https://developer.apple.com/documentation/appkit/nsimage/istemplate`).
- `LSUIElement` makes an agent app that "doesn't appear in the Dock" (`https://developer.apple.com/documentation/bundleresources/information-property-list/lsuielement`).
- AppKit views belong to the main thread, so every callback from the core must hop to it. **Inference** from Apple's thread-safety summary.
- Apple's pages came through a tool that summarizes. The two quoted fragments need a second reading before anyone relies on their wording.
- AppKit is an Objective-C API, so this backend is one Objective-C++ file. CMake compiles `.mm` files since 3.16 (`https://cmake.org/cmake/help/latest/release/3.16.html`).

**Linux.** StatusNotifierItem (`https://wiki.freedesktop.org/Specifications/StatusNotifierItem/`) with the `com.canonical.dbusmenu` menu interface.

- The wiki names the buses `org.freedesktop.StatusNotifier*`, but every implementation read uses `org.kde.StatusNotifierWatcher` and `org.kde.StatusNotifierItem` (`[aya] src/dbus-shared.h:34-39`, `[fyne] systray_unix.go:301`, `[sdl] src/tray/unix/SDL_dbustray.c:78-83`). Pulsa must use the `org.kde.*` names. **Inference.**
- KDE Plasma hosts items natively: it ships the watcher, and KDE's own client class "implements the Status notifier Item D-Bus specification" (`[ksni] src/kstatusnotifieritem.h:31`).
- GNOME Shell shows no status icons by default since 3.26 (`https://blogs.gnome.org/aday/2017/08/31/status-icons-and-gnome/`). An extension fills the gap (`[gse] README.md:2`). No library can remove this limit, since the host is missing. **Inference.**
- In that extension a click opens the menu (`[gse] README.md:8-9`), while the specification has a left click call `Activate`. The only interaction that behaves the same everywhere is "any click opens the menu". **Inference.**
- `libayatana-appindicator` is deprecated upstream (`[aya] NEWS:24-25`). Its successor is GPL-3 and exports `org.gtk.Menus` in place of dbusmenu (`[ayag] README.md:38-41`).

### 1.8 WireGuard for Windows and Tailscale

**WireGuard for Windows** (Go, on a fork of `lxn/walk`).

- The tray keeps a map from tunnel name to menu entry, inserts entries in sorted order and moves them into a submenu above ten (`[wg] ui/tray.go:127-253`).
- One aggregate state drives the icon, the tooltip and a status line (`[wg] ui/tray.go:283-325`).
- Every change from a background thread is marshalled onto the UI thread (`[wg] ui/tray.go:132`).
- Its user interface runs elevated, behind a manager service that runs as Local System (`[wg] docs/attacksurface.md:26-41`). All of that exists because WireGuard creates network adapters. A client that only sends packets needs none of it and can be one per-user process. **Inference.**

**Tailscale.**

- The Windows and macOS interfaces are closed: "The GUI wrappers on non-open source platforms are themselves not open source" (`[ts] README.md:33-36`). Only the Linux tray is in the repository.
- That tray uses `fyne.io/systray`, which speaks StatusNotifierItem and dbusmenu directly over D-Bus, without GTK (`[fyne] systray_unix.go:19-24`, `:301`).
- Its network monitor is the model for Pulsa (`[ts] net/netmon/`). It listens to `NotifyUnicastIpAddressChange`, `NotifyRouteChange2` and `NotifyIpInterfaceChange` on Windows, an `AF_ROUTE` socket on macOS, and netlink address and route groups on Linux (`netmon_windows.go:69-83`, `netmon_darwin.go:35`, `netmon_linux.go:69-77`). Where netlink fails it polls every ten seconds (`netmon_linux.go:78-82`, `polling.go:60`).
- It discards the content of each event and compares full interface snapshots (`netmon.go:613-660`).
- It debounces with a one-slot wake-up and a one-second pause, because docking or roaming "will often generate multiple events in quick succession" (`netmon.go:629-636`).
- A change is major when the default interface, the routable addresses or IPv4/IPv6 availability changed. The list also has the first snapshot, a cheaper link and a proxy change (`netmon.go:202-210`).
- It detects sleep by a jump in wall-clock time, checked every 15 seconds; a jump of ten minutes or more is major on its own (`netmon.go:28-42`, `:717-749`).

### 1.9 The gh manual

Sources: `https://cli.github.com/manual/` (`gh api`, `gh auth token`, `gh auth status`, `gh auth switch`, `gh help environment`), the gh source at `https://github.com/cli/cli`, and `https://docs.github.com/en/rest/repos/contents`.

- gh supports several accounts per host since 2.40.0 (`https://github.com/cli/cli/blob/trunk/docs/multiple-accounts.md`). Each host has one active account.
- `gh api` has no flag that selects an account.
- The supported way to act as a non-active account is the one gh's own document shows: `GH_TOKEN=$(gh auth token --user <u>) gh api …`. `GH_TOKEN` "takes precedence over previously stored credentials".
- `gh auth switch` changes the active account for every terminal and for git. Pulsa never calls it.
- `gh auth token --hostname <h> --user <u>` prints the token on standard output. For an unknown account it prints `no oauth token found for <host> account <user>` and exits 1.
- Recent versions may refresh an expiring credential, and the manual warns: "do not kill this command after a short timeout".
- The file comes from `GET /repos/{owner}/{repo}/contents/{path}?ref=<ref>`. The default JSON answer carries `sha`, `size` and base64 `content` for files up to 1 MB. `ref` accepts a commit SHA, which pins the file.
- The raw media type has a trap: from gh 2.97.0, text that contains escape bytes is refused unless a flag is passed, and older versions reject that flag. The JSON form avoids it.
- The classic `repo` scope is read and write: no read-only classic scope exists for private repositories. The token that gh hands out is therefore powerful.
- gh stores tokens in the system keyring by default, and falls back to a plain-text file. On Linux the keyring needs the D-Bus Secret Service.

Nothing was tested against a private repository. All of the above comes from the manual and the source.

### 1.10 Is the name free?

A 404 never proves that a name is free. This is what the searches show:

- **No exact-name package** in PyPI, npm, crates.io, Homebrew (formulae and casks), winget, Chocolatey, Scoop, AUR, Arch, Debian, Ubuntu, Flathub or Snapcraft.
- **No port knocking tool** of that name surfaced. Ten GitHub repositories are named exactly `pulsa`, all with one or two stars and none of them a networking tool.
- **The GitHub handle `pulsa` is taken** by a personal account, so an organization of that name is not available. The project lives under my own account, so this does not block it.
- **Trade marks exist.** The WIPO Global Brand Database (`https://branddb.wipo.int/`, exact match, 59 records) shows PULSA registered in Nice classes 9 and 42, the software classes, in the European Union (017919283), the United Kingdom and the United States (5687319). The EU and UK holder is an operating company that sells tank telemetry and has an iOS app of that name. More filings in classes 9 and 42 are pending in France and Spain.
- **Noise.** In Indonesian and Malay, "pulsa" is prepaid phone credit, and it dominates app-store results. "Pulsar" is one letter away and heavily used.

Whether a registered mark in those classes conflicts with a free port knocking client is a legal question that this document does not answer. EUIPO, USPTO and national registers were not searched directly, and no goods-and-services text was read. The name is decision 2 in section 6.2.

### 1.11 What a container lab showed

On 2026-12-19 I ran both kinds of reference server in containers, to replace the inferences above with observations. The lab is not Pulsa code and is not in this repository.

- **Setup.** Three containers on one bridge network with IPv4 and IPv6: a server, a client and a bystander with its own address. Debian 13 on a Linux 6.18 kernel, nftables 1.1.3, tcpdump 4.99.5 and Debian's package of knockd 0.8, which is not the commit of section 1.1.
- **Client.** A throwaway script of some seventy lines that uses ordinary sockets. It ran as a normal user with every capability dropped, and that was enough for every result below.
- **Kernel settings.** `tcp_syn_retries` was 6 and `tcp_syn_linear_timeouts` was 4, the defaults of that kernel.
- **Limits.** One kernel, no packet loss, both ends on the same bridge. Nothing here speaks for Windows or macOS.

**The nftables UDP variant.** Three knocks open (ports 10001, 10002, 10003) and three close (10001, 10002, 10004). The step window was 5 s and the allowance 12 h, except where the table says otherwise.

| Check                                                               | Result                                                                                                             |
| ------------------------------------------------------------------- | ------------------------------------------------------------------------------------------------------------------ |
| `update` and `delete` on sets declared with `flags timeout`         | The ruleset loads; nft lists the sets back as `flags dynamic,timeout`                                              |
| Before any knock                                                    | The probe times out                                                                                                |
| The open sequence                                                   | The client's probe succeeds, the bystander's times out, and the set holds the client's address with a 12 h timeout |
| The close sequence                                                  | The address leaves the set and a new connection times out                                                          |
| A live connection across the close                                  | It dies when no rule accepts established connections, and survives when one does                                   |
| Knocks out of order (second, first, third)                          | Stays closed                                                                                                       |
| A step 6 s after the one before                                     | Stays closed                                                                                                       |
| A stray knock inside a right sequence (first, third, second, third) | Opens: the stray knock is ignored                                                                                  |
| Empty datagrams, and four-byte datagrams                            | Opens either way                                                                                                   |
| A knock over IPv6                                                   | Opens IPv6 only; IPv4 stays closed                                                                                 |
| A second knock 4 s into a 6 s allowance                             | With `update` the door is still open 8 s after the first knock; with `add` it is closed                            |
| The third open knock alone, right after a close                     | Reopens for the client while the step window lasts; not after it, and never for the bystander                      |
| The TCP rules of the project's test case, one SYN per step          | Opens for the client only                                                                                          |

The last UDP row is a property of an open and a close sequence that share their first knocks: the second knock arms both endings, so a close leaves the door one datagram from open for one step window.

**One SYN per knock.** The server captured while it dropped every segment to the knock ports.

| What the client did                             | SYN segments on the wire                                  |
| ----------------------------------------------- | --------------------------------------------------------- |
| Non-blocking connect, close at once             | 1                                                         |
| Close after 0.3, 0.5, 0.8 or 0.95 s             | 1                                                         |
| Close after 1.05 s or 1.5 s                     | 2                                                         |
| Socket held 6.5 s                               | 6, one second apart                                       |
| `TCP_SYNCNT` set to 1, socket held 6 s          | 3                                                         |
| Blocking connect with a 1 s timeout             | 1 in each of five runs, on the edge of the retransmission |
| Debian's `knock` client                         | 1                                                         |
| A port that answers with a reset, close at once | 1, and the reset                                          |
| Three knocks 0.2 s apart                        | 3, in order, 0.2 s apart                                  |

No run that closed in time sent anything after its SYN. A UDP knock was one datagram of one byte, from the script and from Debian's `knock` alike.

**knockd.** One door of three TCP ports with `tcpflags = syn` and `seq_timeout = 15`, and a fresh daemon for each case.

| Case                                                                          | Times the door opened                        |
| ----------------------------------------------------------------------------- | -------------------------------------------- |
| Debian's `knock` client                                                       | 1                                            |
| The script, one SYN per knock                                                 | 1                                            |
| Knocks at 0, 0.4 and 1.2 s, one SYN each                                      | 1                                            |
| The same knocks, sockets closed late: the first SYN is retransmitted at 1.0 s | 0                                            |
| The same knocks, sockets held 4 s                                             | 0                                            |
| Knocks at 0, 0.4 and 2.0 s, sockets held 3 s                                  | 2: the retransmissions replayed the sequence |
| A full knock right after a two-knock attempt                                  | 0, and the next full knock opens             |
| The bystander hits the third port during the client's knock                   | 1                                            |
| The third knock 15 s late                                                     | 0                                            |

Three results change the design, and section 3.2 takes them in:

- One retransmitted SYN breaks a knock against knockd, and a run of them can open the door more than once. `TCP_SYNCNT` does not prevent either; closing the socket does.
- The knock that follows a broken attempt fails too, because its first packet only clears the old attempt.
- A socket may stay open for most of a second on Linux, but nothing is gained by waiting.

## 2. Threat model

### 2.1 What a knock protects

A knock hides a service from scans and from the background noise of the internet. A port that drops every packet until the right sequence arrives does not show up in a scan, cannot be fingerprinted and receives no password guessing.

That is all it does. The knock is an extra layer in front of a service that authenticates on its own, such as SSH with keys or a VPN. It never replaces that authentication.

### 2.2 What a knock does not protect

- **Replay.** A sequence is a static secret that travels in clear. Whoever can see the packets (the Wi-Fi operator, the access network, any router on the path) can repeat them. Neither knockd nor the nftables pattern can tell a replay from the original.
- **Shared NAT.** The server allows a source address, not a person. Behind a NAT or a carrier-grade NAT, everyone who shares the public address is allowed for as long as the allowance lasts.
- **Forged sources.** A UDP knock has no handshake, so a party that knows the sequence can open the port for an address it chooses.
- **Denial.** Against knockd, an attacker who forges packets from my address to a door's ports can keep invalidating my attempts (section 1.2). The nftables pattern ignores stray knocks and does not have this weakness. A stray packet from another address harms neither (section 1.11).
- **Exposure on send.** Every knock shows the sequence to the local network. A client that knocks again on its own after a network change would hand the secret to each new network it joins.
- **Open sessions.** When the allowance ends, the server may keep established connections alive. Closing the port does not always cut them: it depends on whether the ruleset accepts established connections (section 1.11).

Three rules for the client follow:

- Pulsa never presents a knock as authentication. Its documentation says what the list above says.
- Pulsa does not knock again on its own by default (section 3.5).
- Pulsa offers a second mode that resists replay (section 2.5).

### 2.3 The YAML as a secret

The sequence is a shared secret, and so is the file that holds it. The second mode adds key material to that file.

- **At rest, local.** The configuration file belongs to the user and nobody else can read it: mode `0600` on macOS and Linux, a user-only ACL on Windows. Pulsa refuses to load a file that others can read, as knockr and ssh do, and says how to fix it.
- **At rest, cached.** A configuration loaded from a URL is cached so that Pulsa works offline. Section 3.6 says where the cache lives.
- **In transit.** A remote configuration travels only over HTTPS inside `gh`.
- **In use.** Pulsa never writes a port, a sequence or a key to a log, a notification, a tooltip or a crash report. Logs name sites and steps ("knock 2 of 3 sent").
- **In the repository that holds it.** A private repository protects the file only as well as the accounts that can read it. Section 2.4 covers what that implies.

### 2.4 Trust in a remote configuration

Whoever can write to the source can make Pulsa send packets, so a remote configuration is only as trustworthy as the least protected account with write access to it.

What a hostile configuration could do, and the limit that contains it:

- **Aim the client at a third party.** A knock is a packet to a host and a port that the file chooses. The limit is the schema: a site sends a bounded number of packets (section 4.3), only when I click, and never in a loop. A remote file cannot ask for a knock on a network change (section 4.3).
- **Swap a host.** An edited file could point a known site name at another server, so that my next real connection goes there. The service's own authentication (the SSH host key) is the real defence. Pulsa adds a second one: when a refresh changes the host, the sequence or the probe of a known site, the site is held until I accept the change.
- **Run code.** It cannot. The schema has no command hook, no script and no path to execute, and that is deliberate. Some of the clients studied run a command after the knock; Pulsa does not.
- **Break the parser.** A remote file is hostile input. The loader bounds size, depth and aliases, and rejects unknown keys (section 4.3).

Three more rules:

- **The source can be pinned.** `ref` accepts a branch, a tag or a commit SHA. A SHA makes the content immutable until I change the pin.
- **The account is named.** The source says which `gh` account reads it, because a PC can have several. Pulsa never falls back to another account without saying so.
- **The token is not Pulsa's.** Pulsa takes the token from `gh` only to hand it to one `gh` process (section 3.6). It never stores it, logs it or puts it on a command line.

### 2.5 The second mode

**Decided: letmein is the second mode** (decision 4 in section 6.2). The client is my own implementation of its specification. This was the recommendation and its cost.

Why letmein:

- **It answers the main weakness.** The server's random challenge makes a captured exchange useless, with no clock and no cache to maintain.
- **It can be proved.** The protocol has a written specification and exact test vectors, so Pulsa's implementation can be checked against published values and against the reference client, without trusting me.
- **It matches the servers.** Its server is nftables only, which is what the first reference server already runs. fwknop has no native nftables backend.
- **It covers IPv6**, and fwknop does not.
- **It is small.** One primitive (HMAC-SHA3-256), a 56-byte message and four steps over an ordinary socket, with no administrator rights.
- **Its license is permissive and its upstream is active.**

What it demands on the server:

- Linux with an nftables firewall, and the chains that letmein manages added to the ruleset.
- Two daemons: `letmeind` facing the network as an unprivileged user, and `letmeinfwd` as root.
- A control port open to the internet, 5800 by default, over TCP or UDP.
- One 256-bit key per user and the list of resources (ports) that each user may open. The client holds the same identifiers.

The main arguments against it:

- **It is not a single packet.** It is a four-message exchange, and the control port answers. Over TCP a scan sees that port. Over UDP with its `basic-auth` policy the service stays silent to unauthenticated packets, and that is the configuration I would use.
- **The whole NAT is still admitted**, and an active attacker on the path can relay the exchange. Its own security notes say so.
- **The wire protocol has no versioning** (`[letmein] SECURITY.md:133`), and the project lists a single author (`[letmein] Cargo.toml:22`).

**The alternative is fwknop**, reimplemented natively and never linked. It is truly one silent packet, binds the allowed address inside the encrypted message and supports more firewalls. It costs dated cryptography, IPv4 only, a clock dependency, no native nftables, and wire details that live only in GPL source, which makes a clean reimplementation delicate.

Either choice needs cryptographic primitives, and where they come from is decision 6. The mode interface is the same for both: send, optionally wait for replies, report a result. A third mode can be added later without touching the state machine.

## 3. Architecture

### 3.1 Three layers

- **Core** (`pulsa-core`, a static library). It holds the configuration, the resolver, the knock engine, the probe, the state machine, the network monitor and the configuration sources. It links no UI code and includes no UI header.
- **CLI** (`pulsa`). A thin program over the core: `list`, `status`, `open <site>`, `close <site>`, `check` (validate a configuration) and `reload`. `open` exits 0 only when the probe confirms the site. A site without a probe ends in `sent`, with an exit code of its own that is neither success nor failure.
- **Tray** (`pulsa-tray`). A thin program over the same core: it turns state snapshots into an icon and a menu, and clicks into commands.

The core owns its worker thread. The layers above call it without blocking and receive immutable state snapshots through one observer callback. The tray hops to its UI thread before it touches a widget.

In the code of phase 1 this is `pulsa::Service`. Commands run one at a time, in order. A site takes one command at a time, and a command for a busy site is refused, so the tray can grey its entries while one runs. A stop ends an operation between two steps, which bounds the wait to one probe's timeout. **Proposal.** ThreadSanitizer runs over its tests on the gate's mac lane.

There is one process per user and no service, no helper and no IPC. The CLI and the tray can run at the same time because they share nothing but the configuration files: the state is recomputed from probes and never trusted from disk.

### 3.2 The knock engine

An unprivileged process has two packets at its disposal, and they are enough for both reference servers.

**TCP knock.** A non-blocking `connect()` emits the SYN (`https://www.rfc-editor.org/rfc/rfc9293.txt` section 3.10.1), and closing the socket in SYN-SENT deletes the connection state with no further segment specified (section 3.10.4).

- The requirement is **exactly one SYN per knock, with no retransmission**, because knockd invalidates an attempt on a stray hit (section 1.2).
- The first retransmission comes one second after the SYN on Linux (`TCP_TIMEOUT_INIT`, `https://raw.githubusercontent.com/torvalds/linux/master/include/net/tcp.h`), and the lab saw it there. The capture below saw the same second on Windows and macOS; no vendor document states it.
- Linux cannot ask for zero retransmissions: `TCP_SYNCNT` accepts 1 to 127 (`https://raw.githubusercontent.com/torvalds/linux/master/net/ipv4/tcp.c`), and with 1 the lab still saw three SYN segments. Windows 8 and later can, with `SIO_TCP_INITIAL_RTO` and `TCP_INITIAL_RTO_NO_SYN_RETRANSMISSIONS` (`https://learn.microsoft.com/en-us/windows/win32/api/mstcpip/ns-mstcpip-tcp_initial_rto_parameters`). macOS offers only `TCP_CONNECTIONTIMEOUT`, a timeout in seconds (`https://raw.githubusercontent.com/apple-oss-distributions/xnu/main/bsd/man/man4/tcp.4`).
- The portable rule is therefore: connect, then close well before one second. The reference client closes at once (`[knock] src/knock.c:161-164`).
- **Observed** on Linux: connect and close leaves exactly one SYN and nothing after it (section 1.11).
- **Observed** on Windows 11 and on macOS 27.2, on 2026-12-19, with the prototype in `prototypes/syn-capture/`. A small client sent knocks the engine's way, a non-blocking `connect()`, a wait and a `close()`, across the local network to a Linux machine. There, a throwaway container published the knock ports, dropped every segment to them so that nothing answered, and captured what arrived. It needed no administrator rights on any machine.

| What the client did                             | Windows 11: SYN segments       | macOS 27.2: SYN segments   |
| ----------------------------------------------- | ------------------------------ | -------------------------- |
| Three knocks, closed after 100 ms, 400 ms apart | 1 each                         | 1 each                     |
| Three knocks, closed at once                    | 1 each                         | 1 each                     |
| Closed after 800 ms                             | 1                              | 1                          |
| Closed after 1,200 ms                           | 2: the retransmission at 1.0 s | 2                          |
| Held 7 s, the positive control                  | 3: at 0, 1.0 and 3.0 s         | 6: at 0, then every second |

- No run sent anything after its SYN segments: no RST and no FIN. Closing in SYN-SENT emits nothing more on the three systems.
- The first retransmission comes after one second on Windows and macOS too, as on Linux. A knock closed within 800 ms stays one SYN everywhere, and the engine closes well before that.
- **macOS marks its first SYN for ECN**, with the ECE and CWR flags set beside SYN, and drops the marks on a retransmission. **Observed** on 2026-12-19 in the lab of phase 1 (section 5): Debian's knockd with `tcpflags = syn` opens for such segments. A Linux client with `net.ipv4.tcp_ecn=1` sent the three knocks as `[SEW]`, and the door opened. The Mac itself did not take part.
- A blocking connect with a short timeout is not a substitute. It gave one SYN in the lab, but its timeout races the retransmission.

**UDP knock.** One datagram from a fresh socket that is never read and is closed at once.

- A fresh socket per knock keeps an ICMP "port unreachable" caused by one knock from surfacing as an error of the next one (`https://man7.org/linux/man-pages/man7/udp.7.html`).
- The payload is one zero byte by default, as the reference client sends, and a site can change it. Neither reference server reads it. A zero-length datagram is also legal, and the nftables variant accepted it in the lab.
- An ICMP answer is never a signal of success or failure.

**Resolution.** Pulsa resolves the host once and pins the result for the whole operation, as knockr does. It does not race addresses: Happy Eyeballs picks the first connection that succeeds, and a knock never succeeds (`https://www.rfc-editor.org/rfc/rfc8305.txt` section 5).

- The server allows the source address it saw, per family. A knock over IPv6 does not open the door for a later connection over IPv4.
- A site therefore states its family: `ipv4`, `ipv6` or `auto`. With `auto`, Pulsa runs the complete sequence against the first address of each family the host has, one family after the other, and probes each. **Proposal;** the lab in section 5 tests it.
- The knock, the probe and the status line all name the address in use.

**Source.** A site can name a source address. Pulsa binds each knock and probe socket to it with port 0, which needs no privilege (`https://man7.org/linux/man-pages/man2/bind.2.html`). Without it the system chooses, and Pulsa reports the choice.

**Repeating a knock.** Pulsa does not repeat a sequence on its own. Against knockd, the knock that follows a broken attempt fails too, since its first packet only clears the old attempt (section 1.11). The `failed` message therefore says that a second try is worth making. **Proposal.**

**Pace.** A site sets the delay between knocks. It must stay below the server's window and above the jitter of the path, since nothing else keeps the packets in order.

### 3.3 The state machine

Each site and family has one state.

| State       | Meaning                                         | How a site gets there                                              |
| ----------- | ----------------------------------------------- | ------------------------------------------------------------------ |
| `unknown`   | No valid probe result                           | Start, network change, resume, expiry of the estimate              |
| `closed`    | The last probe found it unreachable             | A probe that was refused or timed out                              |
| `checking`  | A probe is running and nothing was sent         | A command, startup, a reload or a network change                   |
| `knocking`  | The sequence is going out                       | An `open` or `close` command                                       |
| `verifying` | The sequence went out, the probe is running     | End of the sequence                                                |
| `open`      | **A probe confirmed it**                        | A successful probe, and nothing else                               |
| `sent`      | The sequence went out and the site has no probe | End of the sequence on a site without a probe                      |
| `failed`    | The operation ended without a confirmation      | An error before or during the sequence, or probe retries exhausted |

The rules that the code and its tests must keep:

- **Only a successful probe leads to `open`.** No other transition enters that state, and the type system should make the wrong one impossible to write.
- **A site without a probe never shows as open.** The CLI reports `sent` after a knock. The tray switch stays neutral.
- **`open` means "reachable from here, now".** A probe can succeed because someone else behind my NAT knocked, or because the port was never closed. That is still the fact I need before I connect.
- **A confirmation expires.** When a site declares `open_for`, Pulsa uses the confirming probe's time to schedule a new check at the estimated expiry.
- **A command probes first.** Opening a site that already answers confirms it and sends nothing. I can renew the allowance explicitly with `pulsa open <site> --again` in the CLI.
- **Closing is confirmed too.** `close` sends the close sequence and then expects the probe to fail.
- **Failures say where.** `failed` names the step: resolution, send, probe refused, probe timed out. Only the last two mean that the sequence went out.

### 3.4 The probe

The first probe type is `tcp`: a normal connection to a port of the site, from the same source and to the same pinned address as the knock. A completed handshake means open. A refusal or a timeout means not open.

- After a knock the probe retries a few times over a couple of seconds, because the firewall rule may not be in place yet.
- A probe completes a handshake with the real service and closes it, which leaves a line in that service's log. A site can probe another port that the same rule opens.
- The probe is the only evidence of state. Pulsa never infers state from the fact that a send call returned.

### 3.5 Reacting to a network change

The core carries a network monitor built on the design of Tailscale's (section 1.8): an event source per system, a full snapshot of the interfaces, a comparison and a one-second pause.

- **Sources.** `NotifyUnicastIpAddressChange` and `NotifyRouteChange2` on Windows. A netlink route socket on Linux, where an overflow means "take a new snapshot". On macOS either an `AF_ROUTE` socket or `nw_path_monitor`. **Observed** in the prototype: both work for a normal user, and neither is usable raw (section 4.2). The routing socket is full of messages that are no network change, and the path monitor can repeat a path it already reported.
- **Sleep.** A jump in wall-clock time between two periodic checks counts as a resume.
- **What counts.** A change of default route, of routable addresses or of IPv4/IPv6 availability. Flag and MTU changes do not.

On such a change, every site goes to `unknown` and is probed once after the pause. The address the server sees has probably changed, so the old confirmation is void.

In the code of phase 1 this is `pulsa::NetworkMonitor`, with `pulsa network --watch` to see it work. **Proposal:**

- The state is the set of routable addresses of the interfaces that are up, and per family the source address the default route would use. That source comes from a UDP socket connected to a documentation address, which chooses a route and sends nothing.
- The pause runs from the first event, so a burst costs one read. On macOS only address, interface and gateway-route messages wake the monitor, which leaves out the neighbour entries.
- The periodic check runs every 30 seconds. A move of the wall clock beyond twice the tick and the pause counts as a resume, and is reported even when the state is the same.
- Virtual adapters count: a VPN or a hypervisor that brings up an interface makes a change. That costs a probe, and a knock only for a site that asked for it.

**Observed** on 2026-12-19:

- In the lab, a normal user with no capability heard the client's netlink socket. An address added and then taken away made exactly one change each.
- On Windows 11 the two notifications registered unelevated.
- On macOS 27.2 the routing socket opened without root and, in six seconds of its usual traffic, reported no change.
- A real change on Windows and macOS, and a real sleep on them, need a person at the machine.

**Observed** on 2026-12-20, on a laptop with GNOME Shell 50 on Wayland and Wi-Fi under NetworkManager, with the product's tray, two sites on loopback and a witness that logged each probe and each datagram to the knock ports:

- Wi-Fi turned off: one probe 1.5 seconds later. Turned on again: two probes, one second apart, after the link came up. The second one is most likely a later address or route of the same reconnection, **not verified**.
- A suspend of three minutes: the tray lived through it, and on resume probed four times in seven seconds, while the Wi-Fi came back.
- No knock was sent at any moment: the sites keep the default, `probe`.

**Pulsa does not knock again on its own.** A new network is exactly where I do not want the sequence sent without my click (section 2.2). A site can opt in with `on_network_change: knock`; the default is `probe`.

### 3.6 Loading the configuration

The configuration lives in the per-user configuration folder: `%APPDATA%\pulsa\` on Windows, `~/Library/Application Support/pulsa/` on macOS and `$XDG_CONFIG_HOME/pulsa/` on Linux. **Proposal.**

A local file holds sites and sources. A source is another local file or a file in a GitHub repository. A remote file holds sites only: it cannot name further sources, so there are no chains.

Reading a GitHub source takes two short `gh` processes and changes nothing global:

1. Find `gh`: `GH_PATH`, then `PATH`. Parse `gh --version` and require 2.40.0.
2. Run `gh auth token --hostname <host> --user <account>` and read the token from its standard output. Give it time: the manual warns against killing it, and its keyring wrapper waits up to 60 seconds before it gives up (`https://github.com/cli/cli/blob/trunk/internal/keyring/keyring.go`).
3. Run `gh api "repos/<owner>/<repo>/contents/<path>?ref=<ref>"` with the token in `GH_TOKEN` of that child's environment only (`GH_ENTERPRISE_TOKEN` for an Enterprise Server host). The `--jq` flag selects `sha`, `size` and `content`, so the core needs no JSON parser.
4. Check `size` against the limit, decode the base64 content, and pass it to the loader.

- The child environment is built explicitly, so a stray `GH_TOKEN` in the session cannot change the identity. Prompts and the update notice are disabled.
- The blob `sha` tells whether the file changed.
- Pulsa keeps the last good copy for offline use. If a refresh fails, a line in the menu names the source and explains why Pulsa is using the saved copy.
- Pulsa refreshes at start and on request. It does not poll.
- Each failure has its own message: `gh` missing, too old, account not logged in, no access to the repository, file too large, invalid file.

**Implemented** in phase 3, in `src/core/gh.cpp`, `src/core/sources.cpp` and `src/core/process.cpp`:

- Each `gh` runs with no shell, an argument vector and the environment above. On Windows it runs in a job that ends it with Pulsa, on macOS and Linux in a process group of its own. The version check has 15 seconds, the token 90 and the API call 60; past them the process is stopped and the failure says so.
- The cache is the folder `cache/` beside the configuration, created private: the accepted copy `<source>.yaml`, a held one `<source>.pending.yaml`, and `<source>.state` with the blob `sha`, the time of the last reading, the last error and its kind. A file that does not pass the loader never reaches it.
- The first reading of a source is trusted, and so is a site that a later reading adds; a removed site goes. Only a change to the host, the open or close sequence or the probe of a known site holds the whole new copy until I accept it. I decided this on 2026-12-20: whoever adds a source already trusts it.
- A rename does not slip past that. A new site that keeps the host, the open sequence or the close sequence of a site gone in the same reading is that site renamed, and it is held under its old name, with `name` among the fields that changed. A site that shares none of them with the one that went is new. This closes the obvious path, a rename that also moves the host, and leaves one open on purpose: a rename that changes the host and both sequences at once looks like a new site, and its new name is what I would have to click.
- A full refresh removes from the cache what belongs to a source that `pulsa.yaml` no longer names, as after a rename of the source. A refresh of one source never cleans.
- I use `pulsa source list`, `pulsa source refresh [<name>]` and `pulsa source accept <name>` in the CLI. The tray refreshes GitHub sources in the background at startup, when Settings closes and when the configured GitHub sources change. A cache write alone never requests another download.
- A held site has a disabled switch. “Accept changes from <source>…” asks for confirmation and lists only site names and changed fields. Windows uses a message box, macOS an alert and Linux a separate `pulsa-settings --accept <source>` window.
- The settings window lists a source's sites read-only, labelled with the source.
- A source of type `file` is read where it is, relative to the configuration folder, and cannot name sources either.
- **Adding a source takes an account and a link.** I accept a file page at `https://<host>/<owner>/<repo>/blob/<ref>/<path>`. For GitHub.com I also accept `https://raw.githubusercontent.com/<owner>/<repo>/<ref>/<path>` and the repository's `/raw/` form, including `refs/heads/` and `refs/tags/`. I discard the query and fragment and use the repository coordinates with `gh`. I store the source in `sites.yaml` and show a file page when I reopen it.
- A branch may contain slashes. `pulsa source add <account> <link>` tries each reading while GitHub answers "not found" and saves the source only after a successful read. `pulsa source edit <name> --account <account> --link <link>` replaces the source and its cache the same way. `pulsa source remove <name>` removes both. A source written by hand in `pulsa.yaml` stays read-only.
- **Import sites from GitHub** opens a separate view in Settings. The account and link fields and the import action come first. **Import** or Enter in **gh Account** or **Raw Link** reads the file in the background. The window shows the result and updates the list of sites. Below the form, **Saved imports** lets me select a source to check its status, update it or remove it after confirmation. **New** clears the fields. **Close** or Escape returns to my site draft.
- **Failures read in plain words.** Each failure of `gh` has a short reason for a menu line, such as "gh is not signed in as <account>", and a full one for the settings window and the CLI that says what to do: the `gh auth login` command for the host and the account, the file and the repository the account cannot open, where to install `gh`. The tray shows "Source <name>: <short reason>. See Settings." and never cuts a line.
- **The tray follows the folder.** Every two seconds it checks the size and modification time of `pulsa.yaml`, `sites.yaml`, each local file source and the files in `cache/`. Edits appear while Settings stays open. The interface, the source reader and this watcher take turns reloading the configuration.

**Observed** on 2026-12-20, with a stand-in for `gh` built with the tests (`tests/fake_gh.cpp`): the token reaches the API call in its environment and never in its arguments, and a stray `GH_TOKEN`, `GITHUB_TOKEN` or other variable of the session does not reach it. Allowing them makes the test fail, which proves the check. A held change blocks `open` in the CLI and in the tray until it is accepted.

**Where secrets rest.** In phases 1 to 3 the local file and the cache are files that only the user can read. On macOS and Linux they are created with mode `0600` through `O_CREAT|O_EXCL|O_NOFOLLOW` and a rename (`https://man7.org/linux/man-pages/man2/open.2.html`). On Windows they get a protected ACL with the user's SID alone, and not the inherited one.

System keystores (DPAPI or the Credential Manager, the Keychain, the Secret Service) are a later and optional step for the keys of the second mode. Each of them can block on a prompt, and each fails in its own way without a desktop session, so they do not belong in the first version. **Proposal.**

### 3.7 No administrator privileges

| Mechanism        | Why it needs no privilege                                                                                                                                                                                                                                 |
| ---------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| TCP knock, probe | An ordinary `connect()`. The destination port can be below 1024; only binding a low local port is privileged (`https://man7.org/linux/man-pages/man7/ip.7.html`)                                                                                          |
| UDP knock        | An ordinary `sendto()` on a datagram socket                                                                                                                                                                                                               |
| Source address   | `bind()` to a local address with port 0                                                                                                                                                                                                                   |
| Tray icon        | User-session APIs on the three systems. On Windows the prototype owned one from a process that was not elevated (section 4.2)                                                                                                                             |
| Network monitor  | Notification APIs on Windows and netlink route groups on Linux, both read without a stated privilege, and on Windows the prototype registered them unelevated. On macOS the prototype opened the routing socket and ran the path monitor as a normal user |
| Configuration    | Per-user folders, and `gh` running as the user                                                                                                                                                                                                            |

What this rules out, on purpose: raw sockets need `CAP_NET_RAW` on Linux, the Administrators group on Windows and root on macOS (`https://man7.org/linux/man-pages/man7/raw.7.html`, `https://learn.microsoft.com/en-us/windows/win32/winsock/tcp-ip-raw-sockets-2`). So Pulsa cannot send TCP flags other than a plain SYN, data inside a SYN, ICMP knocks or a forged source. If a server ever needs one of those, the answer is a separate optional helper, and it would be put to me first.

### 3.8 Managing sites from the application

**Requirement, added on 2026-12-19.** I want to add, edit and remove sites from the application itself. A YAML file that I write by hand, on disk or behind a URL, stays a way to bring sites in, but it is no longer the only one.

The requirement is fixed. Decision 12 settled the shape below: a file the application owns, and a native window in a program of its own.

- **The core does the writing.** Add, edit and remove are operations of the core, and they validate with the loader's own rules, so a site made in a form and a site read from a file cannot differ. The CLI gets them as `pulsa site add`, `edit` and `remove`, and the tray calls the same operations.
- **The application writes one file of its own.** It sits in the configuration folder as `sites.yaml`, beside `pulsa.yaml`, the file I write by hand. **Proposal**, in the code of phase 1. It uses the schema of section 4.3, holds the sites and the sources added from the application, and is rewritten whole, through the same create-and-rename as the cache (section 3.6). A file I write by hand is never rewritten, because a rewrite would lose its comments and its layout. The core writes `sites.yaml` itself, every value quoted, and reads the text back with the loader before it replaces the file, so yaml-cpp's emitter plays no part.
- **A site from a source is read-only.** The source is the truth, and the next refresh would undo an edit. The application says where the site comes from and offers to copy it into its own file under another name.
- **A name is unique.** A name that already exists is refused, whichever file holds it.
- **The form is a new place where the secret is on screen.** The sequence stays hidden until I ask to see it, and the rule of section 2.3 holds: nothing typed in the form reaches a log, a notification or a crash report.

**It needs a window, and the tray proposal has none.** A menu cannot take a host, a sequence and a probe. Section 4.1 compares the options for one icon and one menu; a form changes that comparison, and it has not been redone. The ways I see:

- **A native form per system.** A Win32 dialog, an AppKit window, and a toolkit on Linux, where the backend proposed today links libsystemd and nothing else. Three forms to write and to keep alike.
- **One toolkit for the window on the three systems,** with the trays native or not. The objections of section 4.1 were written for a tray alone. The one to wxWidgets, in particular, is about its Linux tray and says nothing of its windows.
- **No window in the first version.** The CLI manages sites, and the tray's "Add a site" opens the application's file in my editor and validates it when I save. Cheap, and less than what I asked for.
- **A page served on loopback.** One interface for the three systems, at the price of an HTTP listener that takes secrets, in a program whose purpose is to keep ports closed. I would not take it.

**Decided: the window is a program of its own.** The tray menu gets a "Settings" entry that starts `pulsa-settings`, a third thin program over the core, beside the CLI and the tray of section 3.1. The first two ways above stay open inside it; what this settles is where the window lives.

- **The tray stays as the prototypes are.** It links no toolkit, on Linux above all, and decision 3 is not reopened. Whatever draws the form is linked by the program that shows it, and loaded only while it is open.
- **Nothing new joins them.** The three programs share the configuration files and nothing else, as section 3.1 already says of the CLI and the tray. The tray reloads the configuration when the settings program ends.
- **What it costs.** One more binary to build, ship and sign, and a rule so that two copies never edit the same file at once.

**What the Windows prototype showed.** It lives in `prototypes/settings-windows/`: one source file of about 570 lines with no third-party code, and a "Settings" entry in the tray prototype that starts it. I ran both on 2026-12-19 on Windows 11, build 26300, at 100 % scale. The script works the form from outside the process with the messages that clicks and keys cause. Every row is **observed** unless it says otherwise.

| Check                      | Result                                                                                                                                                                                                    |
| -------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Started from the tray menu | The entry, chosen with the keyboard, starts the program as a process of its own. The tray keeps working while the window is open                                                                          |
| What the two share         | The sites file and nothing else. The tray waits on the process and loads the file again when it ends: an added and a removed site show in its menu, and a site that stayed keeps its state                |
| When an edit shows         | When the window closes, not when the site is saved. To show it at once the tray would have to watch the file, or be told                                                                                  |
| One copy                   | A second start hands over to the first and leaves. Asked twice, the tray gets one window                                                                                                                  |
| No elevation               | Medium integrity, as the tray                                                                                                                                                                             |
| The form                   | Standard controls drawn with visual styles, laid out again for 150 %. Tab walks it in reading order, Enter saves and Escape closes. I saw it in a picture that the window drew of itself, not on a screen |
| Validation                 | A name that exists, a step without a protocol, a port out of range and a probe that is not TCP are refused. The message names the field and the step, and the file does not change                        |
| Writing                    | The file is replaced whole, and no temporary file is left                                                                                                                                                 |
| The secret on screen       | The sequence is hidden until asked for. While it is hidden, another process of the same user reads nothing from the field with `WM_GETTEXT`. That is no boundary: the same user can read the file         |
| The secret in the log      | The logs of both programs name sites and count steps. They hold no host and no port                                                                                                                       |

Nobody has used it with a mouse, a real keyboard or a screen reader, and I did not look at it in dark mode or in a high-contrast theme. The prototype's `README.md` lists those checks.

**What the Linux prototype showed.** It lives in `prototypes/settings-linux/`: one source file of about 630 lines on GTK 4, with no other library, and a "Settings" entry in the Linux tray prototype that starts it. I ran both on 2026-12-19 in three places. First in a container, on Debian 13 with GTK 4.18.6 and g++ 14.2: a private X display with a small window manager, and a private session bus. Then on the two desktops of the tray prototype, with the program built in the container: Xfce on X11 with GTK 4.18.6, and GNOME on Wayland with GTK 4.22.4. Both machines carry the GTK 4 libraries and not its development files. On the desktops the script sent no key, and nobody was looking. Every row is **observed** in the three places unless it says otherwise.

| Check                      | Result                                                                                                                                                                                                                                                 |
| -------------------------- | ------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------ |
| What "native" means        | A toolkit. The tray prototype links sd-bus alone and stays as it was; the settings program links GTK 4. On a desktop built on another toolkit its window is a guest: **not verified** how it looks there                                               |
| Started from the tray menu | The `clicked` event a tray host sends starts the program as a process of its own. The tray waits for it in its event loop and keeps working meanwhile                                                                                                  |
| What the two share         | The sites file and nothing else, as on Windows. The tray reads the exit status and loads the file again: an added and a removed site show in its menu, and a site that stayed keeps its state                                                          |
| One copy                   | The toolkit does it, over the session bus: a second copy hands its command line to the first and leaves. Asked twice, the tray gets one window                                                                                                         |
| The form                   | The toolkit lays it out: the source holds no coordinate. A light and a dark picture of it came from one setting                                                                                                                                        |
| Real keys                  | On the private display, pressed from outside the program: an Alt letter jumps to its field, Tab walks the form in reading order, typing lands in the field, Enter saves, Escape closes                                                                 |
| The list and the Tab key   | One stop from GTK 4.18, with a call that the toolkit's header marks as new in that release; it was one stop in the three places. Without the call, in the container, Tab stopped at each of the three rows. The focus also selects the row it lands on |
| Validation                 | The same refusals as on Windows, with the same messages, and the file does not change                                                                                                                                                                  |
| Writing                    | One GLib call replaces the file whole. In the container, a file that existed kept its permissions, wide ones included, and a new one got the owner-only mode the call was given. So the product sets them itself (section 3.6)                         |
| The secret on screen       | The toolkit's field for a secret shows dots and refused to copy its text, while a copy from the field beside it worked                                                                                                                                 |
| The secret in the log      | The logs of both programs name sites and count steps. They hold no host and no port                                                                                                                                                                    |
| No privileges              | A normal user in the three places                                                                                                                                                                                                                      |

**What the macOS prototype showed.** It lives in `prototypes/settings-macos/`: one Objective-C++ file of about 720 lines on AppKit, with no third-party code, and a "Settings" entry in the macOS tray prototype that starts it. I ran both on 2026-12-19 on macOS 27.2 on Apple silicon, built with Apple clang 21 for arm64 only. I started them over ssh, with the window kept behind the application in use. Every row is **observed** unless it says otherwise.

| Check                          | Result                                                                                                                                                                                                                                              |
| ------------------------------ | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Started from the menu bar item | The entry starts the program through the workspace, as an application of its own. The tray keeps working while the window is open                                                                                                                   |
| What the two share             | The sites file and nothing else, as on the other two. The tray hears that the program ended from a notification of the workspace and loads the file again. The prototype reads no exit status there, and whether one can be had is **not verified** |
| One copy                       | The system does it for a bundle: asked again, it hands the request to the copy that runs, and one process is left. The prototype holds no lock                                                                                                      |
| What kind of program it is     | A regular application: the system lists it as a foreground one, with a Dock icon and a menu bar while its window is open. The tray stays an accessory, without either                                                                               |
| The menu bar                   | Built by hand, with an Edit menu for cut, copy and paste. That a field loses those keys without it is what I expect of AppKit and is **not verified** here                                                                                          |
| The form                       | The system lays it out, from a grid and three stacks with no coordinate. A light and a dark picture of it came from one setting                                                                                                                     |
| The Tab key                    | It stops at the list and the four fields and skips the buttons and the checkbox. That is this Mac's setting, "Keyboard navigation" off, which the script read from the application                                                                  |
| Return and Escape              | Sent to the window from inside the program, they reach "Save" and "Close". No real key was pressed                                                                                                                                                  |
| Worked from outside            | Not possible without the accessibility permission, which a person grants by hand. The script works the form through a command channel in the program                                                                                                |
| Validation                     | The same refusals as on the other two, with the same messages, and the file does not change                                                                                                                                                         |
| Writing                        | The file is replaced whole, and no temporary file is left                                                                                                                                                                                           |
| The secret on screen           | The system's field for a secret shows dots, and a plain field takes its place when asked. Whether another process can read it is **not verified**                                                                                                   |
| The secret in the log          | The logs of both programs name sites and count steps. They hold no host and no port                                                                                                                                                                 |
| No privileges                  | Not root, and the Main Thread Checker reported nothing                                                                                                                                                                                              |

What the three say about the cost: a native form is six to seven hundred lines on each system, and the three share no line. The rules that check a site are written three times, once per program, which is what the core is for. The systems differ in what the work is. On Windows the layout, the focus and the scaling are done by hand. On Linux the toolkit does them, and the work goes into its habits, such as a list whose Tab behaviour depends on the release. On macOS the system does them too, and the work goes into being an application: a bundle, a menu bar, a place in the Dock. Each form follows its own desktop, down to the order of the buttons and to what the Tab key reaches.

What the three have in common is the shape the proposal needs: a program of its own, started from the tray menu, that shares one file with the tray and nothing else. On the three, one copy runs, the tray keeps working while the window is open, and an edit shows in the tray when the window closes.

The order I propose: the write path and the CLI commands in phase 1, where they cost little, and the window after a prototype of its own, as the tray had. It is decision 12 of section 6.2.

**The product's settings window, phase 2.** `pulsa-settings` is built on `pulsa-settings-model`, a shared part with no UI code: the list, the form as text, and an editor that checks a site with `build_site` and writes through `add_site`, `replace_site` and `remove_site`. The rules that check a site are written once, in the core, and the three windows take the core's message. The form, the list and the three windows follow the prototypes; the throwaway file is gone. **Proposal:**

- **Sites** lists each site with a dot on the right. Green means verified open, muted red means closed, light turquoise means busy and grey means unknown. The list ends beside the bottom of **Probe port**. Add and Remove align with Save and Close.
- I share the tray's current state with Settings through a local memory mapping for the configuration folder. Each row pairs a fingerprint of the site definition with its state. Settings samples it every 400 ms and leaves a row grey if the tray is absent or the entry has changed. It sends no probes or knocks and writes no status file.
- I used [Windows named shared memory](https://learn.microsoft.com/en-us/windows/win32/memory/creating-named-shared-memory), [Apple's shm_open](https://developer.apple.com/library/archive/documentation/System/Conceptual/ManPages_iPhoneOS/man2/shm_open.2.html) and [Linux shm_open](https://man7.org/linux/man-pages/man3/shm_open.3.html), read on 2026-12-21.
- The form holds the name, the host, the open and the close sequence, and the probe port. An edit keeps every field the form does not show, such as the delay or the time a site stays open. A step is written as `7000/udp`, with spaces or commas between steps.
- A site of `pulsa.yaml` is listed with the file's name after it, and the form shows it read-only, with a line that says where to change it.
- A refusal names the field and the step in the form's words, such as "Open sequence, step 2", and puts the focus on that field. It never repeats a value.
- The sequences stay hidden until "Show the sequences" is ticked, and are hidden again when another site is chosen or one is saved.
- The tray menu ends with “Settings…”, “About…” and “Quit”. The tray starts Settings on the same configuration folder and reloads when it ends. On macOS and Linux `SIGUSR1` opens Settings too.
- The window opens where it was last closed, at the size its form needs. On Windows its position is a value of `HKCU\Software\Pulsa`, and Windows brings it back on screen when that place is on no monitor any more. On macOS AppKit keeps its frame in the program's defaults, under the window's name. On Linux the desktop places it: GTK 4 removed the calls that move a window, `gtk_window_move()` among them, as X11-specific, and gives no replacement (GTK 4 migration guide, section "Adapt to GtkWindow API changes", <https://docs.gtk.org/gtk4/migrating-3to4.html>, read on 2026-12-20). The position is not part of the configuration and never goes into its files.
- The program keeps no log. On macOS and Linux `--trace FILE` writes the list, the status line and the window's state for the scripted checks; it holds names and status lines and never a value of the form.
- **Start Pulsa when I sign in** controls the current user's tray at the next desktop login. I read the login entry when Settings opens and apply a change immediately. The checkbox stays independent of unsaved edits and YAML. I hide it for a custom configuration folder so it cannot start the wrong profile.
- I use the installer's Windows Startup shortcut, macOS LaunchAgent or Linux XDG autostart entry. I check the target or ownership before removal. On macOS and Linux I also update the installer receipt when present. I keep an unrelated file and report the conflict. A desktop policy can still prevent startup.

I checked [Windows shell links](https://learn.microsoft.com/en-us/windows/win32/shell/links), [Apple's user agents](https://developer.apple.com/library/archive/documentation/MacOSX/Conceptual/BPSystemStartup/Chapters/CreatingLaunchdJobs.html), [XDG autostart](https://specifications.freedesktop.org/autostart/latest/) and [desktop command quoting](https://specifications.freedesktop.org/desktop-entry/latest/exec-variables.html) on 2026-12-21.

**Observed** on 2026-12-19, on a throwaway folder with a hand-written site and invented values:

- On Windows 11, build 26300, with `tests/settings/check-windows.ps1`, worked from outside the process with the messages that clicks and keys cause: the list with the hand-written site marked and read-only; Tab in reading order; a hidden sequence that `WM_GETTEXT` from another process reads as empty; a new site saved to `sites.yaml` while `pulsa.yaml` stayed as it was; the refusals of a name that exists, a bad name, a step without a protocol and a port out of range, each naming its place and none changing the file; Enter saves; a second copy leaves and one window is left; Remove asks, and No keeps the site; no temporary file left; Escape ends the program. From the tray, chosen with the keyboard, the program started as a process of its own on the tray's folder, the tray kept working and showed no edit until the window closed, and then showed the new site. 32 checks.
- On macOS 27.2 on Apple silicon, with `tests/settings/check-macos.sh` over ssh, under the Main Thread Checker: the bundle started through LaunchServices as a regular, foreground application, not root, and listed both files; asked again, LaunchServices handed the request to the copy that runs; from the tray, by `SIGUSR1`, it started as an application of its own on the tray's folder, and the tray read the configuration again when the workspace said it ended. The checker reported nothing. 18 checks. The script cannot type in the form without the accessibility permission, so saving, refusing and removing were not exercised there.
- On Linux, with `tests/settings/check-linux.sh`. In a Debian 13 container, as a normal user with no capability, on a private display with a small window manager: real keys from outside the program, with xdotool, started a site with Alt+A, filled it, saved it with Enter, had a step without a protocol refused by its place with no value repeated and the file unchanged, saved it once fixed, and removed it after asking, with Escape keeping it first; a second copy handed over to the first; from the tray, a `clicked` on "Settings…" started the program as a child of the tray on its folder, and when it ended the tray read the configuration again. On GNOME Shell 50 on Wayland with GTK 4.22, where xdotool sends no key, the same checks without the keys passed. 27 and 14 checks.

**Observed** on 2026-12-20, for the window's position: on Windows, the check moved the window, closed it, and the tray's "Settings…" opened it at the same place, with the person's own value put back at the end; 34 checks. On macOS, a frame left in the defaults 40 and 60 points from the screen's corner was where the window opened; 19 checks.

Nobody has used the three windows with a mouse, a real keyboard or a screen reader, and nobody has looked at them; the manual checks of the prototypes still wait.

## 4. Tray technology and configuration schema

### 4.1 Tray options

| Option                                                                             | For                                                                                                                           | Against                                                                                                                                                                                                     |
| ---------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Native thin backends: Win32, one Objective-C++ file, StatusNotifierItem over D-Bus | No third-party tray code, nothing to ship beside the binary, full control of a dynamic menu, the thinnest layer over the core | Three backends to own; the Linux one has real protocol surface                                                                                                                                              |
| Qt (`QSystemTrayIcon`)                                                             | Tracks the quirks of Linux hosts; one API                                                                                     | LGPL-3 obligations on every binary that bundles it, a large runtime on two systems, and its own event loop, for one icon and one menu                                                                       |
| wxWidgets (`wxTaskBarIcon`)                                                        | Permissive for binaries                                                                                                       | Its own documentation says, as I read it through a summary, that the Linux tray may not work and should be optional; that path leans on the deprecated appindicator library                                 |
| Small tray libraries                                                               | Little code                                                                                                                   | `zserge/tray` (2018) and `Soundux/traypp` (2022, no macOS) are stale and tied to appindicator; `dmikushin/tray` and `LizardByte/tray` have become Qt wrappers (`[dm] README.md:34-38`, `[lb] README.md:35`) |
| SDL 3 tray                                                                         | Maintained, zlib, speaks StatusNotifierItem directly                                                                          | That backend is on the development branch (`[sdl] src/tray/unix/SDL_dbustray.c:78-83`), the 3.2 release branch still loads appindicator, and it brings all of SDL                                           |

Sources: section 1.7, `https://doc.qt.io/qt-6/qsystemtrayicon.html`, `https://www.qt.io/licensing/open-source-lgpl-obligations`, `https://raw.githubusercontent.com/wxWidgets/wxWidgets/master/interface/wx/taskbar.h`, `https://raw.githubusercontent.com/libsdl-org/SDL/release-3.2.x/src/tray/unix/SDL_tray.c`.

### 4.2 Proposal and prototype

**Native thin backends behind one small C++ interface** (decision 3). The interface takes an icon state, a tooltip and a flat list of menu items. Each item has an identifier, a label, a switch state, a progress label and flags for availability and separators. The backend returns the identifier chosen. The core never sees a UI type.

- **Windows.** `Shell_NotifyIcon` version 4, a hidden top-level window, the icon added again on `TaskbarCreated`, and a popup panel with owner-drawn buttons. The icon is identified by window and identifier, not by GUID, until there is a signed installer with a fixed path.
- **macOS.** Pulsa uses an `NSStatusItem` with a colour image and `LSUIElement`. A transient `NSPopover` anchored to the status item holds the site buttons.
- **Linux.** Pulsa speaks StatusNotifierItem and dbusmenu directly through sd-bus, with the `org.kde.*` names and registration repeated when the watcher restarts.
- **One interaction everywhere.** The menu title shows Pulsa and its version. The tooltip reads “Pulsa”. Each site has one switch. Clicking anywhere on its row requests the action shown. The controller rejects an action that no longer matches an enabled row.
- **The tray is optional on Linux.** Where no host exists, Pulsa says so and stays usable from the CLI.
- **Fallback.** If the Linux prototype fails its checks, the Linux backend alone moves to Qt, linked dynamically against the system's Qt.

A typical menu has three sites and three commands.

```text
Pulsa v1.2.3
-----------------
home-ssh    [  ●]
lab-vpn     [●  ]
office      [ – ]
-----------------
Settings…
About…
Quit
```

The panel, the Settings title and About use the same build version as `pulsa --version`. A local build without a release version shows “development”. About shows the version, copyright and a link to the project on GitHub. On Linux the GTK helper opens About separately so closing it does not refresh sites.

An off or unconfirmed switch requests Open. An on switch requests Close if the site has a close sequence. After a failed attempt or an unverified send the switch stays neutral. A pending source change disables the affected switches until review.

On Windows and macOS I keep the panel open across clicks and update the row in place. A closed site has a muted red switch and an open site has a green one. A busy switch turns turquoise, moves and rejects further clicks. The row shows “Connecting…” or “Disconnecting…” as soon as the service accepts the command, even when another site is busy. A probe on its own shows “Checking…”. Escape or a click outside dismisses the panel.

On Linux I send the progress label and a checkmark with state 0, 1 or −1 for off, on or indeterminate. The desktop controls how the switch looks and when the menu closes.

I used [Windows button styles](https://learn.microsoft.com/en-us/windows/win32/controls/button-styles), [WM_DRAWITEM](https://learn.microsoft.com/en-us/windows/win32/controls/wm-drawitem), [AppKit transient popovers](https://developer.apple.com/documentation/appkit/nspopover/behavior-swift.enum/transient) and [dbusmenu XML at 57befc9](https://cgit.arctica-project.org/libdbusmenu/tree/libdbusmenu-glib/dbus-menu.xml?id=57befc99feb45329551f956beeb594df3b541835#n513), read on 2026-12-21.

**The application icon.** I chose the enclosing P (01P) with its centre at 100%. In the 128-unit [SVG](../src/tray/linux/pulsa.svg), the turquoise disc has a radius of 20 and a 90° opening facing right. Both Windows executables with a window or tray embed `pulsa.ico`. The two macOS bundles include `pulsa.icns`. The Linux desktop entry uses the SVG.

**The tray icon.** The three backends share `src/tray/icon.cpp`. The P stays white against a navy background. While any site is busy the turquoise disc opens and closes over eight frames at 100 ms per frame. The timer stops when work ends. A green dot requires at least one confirmed open site. A red ring requires every site to be closed. A grey dash covers the remaining cases, including an empty configuration.

**The three prototypes are built.** The brief asks for the tray technology to be decided with a prototype on the three systems. Each one exists, in a `prototypes/` folder apart from product code, and passes its scripted checks. Only the Linux one has been under a person's hands, on GNOME, and Plasma has not been tried. The decision stands only when each passes this list, and the tables below say how far each got:

- **All three.** A standard user starts it with no elevation prompt. The menu shows one entry per site, built at run time, and follows sites that are added and removed while it runs. The icon moves through four states. The network monitor reports one coalesced event for a Wi-Fi switch, a cable and a VPN, and one resume event after sleep.
- **Windows 10 and 11.** The menu closes on a click elsewhere and opens correctly a second time. The keyboard reaches it. The icon returns by itself after Explorer restarts. It stays sharp at 150 % and 200 %.
- **macOS, current and previous release.** No Dock icon. The template icon reads in light and dark mode. The main-thread checker reports nothing. The route socket opens without root, or `nw_path_monitor` replaces it.
- **Linux.** Plasma on Wayland and X11. GNOME with the extension. GNOME without it, where Pulsa must report the absence and show its icon once the extension is enabled. One more host, such as Waybar or Xfce. Both icon routes (name and pixmap) on each host. No capabilities.

**What the Windows prototype showed.** It lives in `prototypes/tray-windows/`: one source file of about 900 lines with no third-party code, built with clang 23 against the Windows SDK. I ran it on 2026-12-19 on Windows 11, build 26300. The session had no screen that a program could read, so a script drove the prototype through a command channel and read the menu from outside the process. Every row is **observed** unless it says otherwise.

| Check                                      | Result                                                                                                                               |
| ------------------------------------------ | ------------------------------------------------------------------------------------------------------------------------------------ |
| Start without elevation                    | The token was not elevated and had medium integrity, with no prompt. It was an administrator's limited token, not a standard account |
| The icon                                   | Explorer accepted it with version 4 and reported its place                                                                           |
| One menu entry per site, built at run time | Three sites, three entries, each with the actions its state allows                                                                   |
| Sites added and removed while it runs      | The next menu shows the new site and drops the removed one                                                                           |
| A second opening                           | The menu opened and closed four times in a row                                                                                       |
| The keyboard                               | Escape closed the menu; arrows and Enter chose "Open" on a site. The keys were posted to the menu, not typed                         |
| Four icon states                           | The icon went through unknown, busy, open and closed. The four shapes read at 16, 24 and 32 pixels on a dark and a light background  |
| `TaskbarCreated`                           | The handler put the icon back when the message was simulated. Explorer was not restarted                                             |
| Network and power monitors                 | Both network registrations and the power registration succeeded, and the first address notification arrived. No real change happened |

The checks that need a person at the machine are not done: a real click, a click elsewhere, Win+B, an Explorer restart, a real change of scale, real network changes, a resume from sleep, Windows 10 and a standard account. The prototype's `README.md` lists them. Nothing in the run argues against the proposal for Windows.

**The product's tray, phase 2.** In `pulsa-tray-model`, `build_view` turns a snapshot into the icon state, tooltip and menu. `TrayController` owns the configuration folder, the core's `Service` and the network monitor.

- The tray probes every site at startup and when Settings closes. A file change triggers checks only for new or changed sites. These checks never knock.
- A configuration error gets its own menu line. The tray keeps the sites from the previous successful load.

**Observed** on 2026-12-19, on Windows 11 build 26300, with `tests/tray/check-windows.ps1` and two sites on loopback: the icon reached Explorer; a second copy left at once; the check at start showed the listening site open and the other closed; the keyboard chose "Open" on the closed one, which ended failed, never open; "Reload configuration" showed a site added meanwhile; a simulated `TaskbarCreated` kept the icon; "Quit" ended the program and took the icon away. The manual checks of the prototype still apply to the product, and the settings window is not wired yet.

The macOS backend runs as `pulsa-tray.app`, with an ad hoc signature and a full-colour image at 18 and 36 pixels. `SIGHUP` reloads the configuration, `SIGTERM` quits and `--trace FILE` records the menu for scripted checks.

**Observed** on 2026-12-19, on macOS 27.2 on Apple silicon, with `tests/tray/check-macos.sh` and two sites on loopback, started over ssh through LaunchServices: the program ran as the user and the system listed it as a UI element; the icon was a template image; the check at start showed one site open and one closed; `SIGHUP` showed a site added meanwhile; `SIGTERM` removed the item and ended the program; the Main Thread Checker was loaded and reported nothing. A menu entry chosen through AppKit was not exercised: the controller's tests cover what it does, and a person must click it.

The Linux backend is the prototype's StatusNotifierItem and dbusmenu over sd-bus, on the same model, with libsystemd its only library; where libsystemd is missing the build leaves the tray out and keeps the CLI. One sd-event loop serves the session bus, the signals and an eventfd that brings each view from the core's thread. The network monitor of the core replaces the prototype's own netlink socket. **Proposal:**

- A menu entry keeps its dbusmenu id while it means the same thing, such as "the site lab" or "Open on lab", so `ItemsPropertiesUpdated` can name it when only its label changed.
- The icon goes by pixmap alone, in five sizes. The name route of the prototype is left out.
- `SIGHUP` reloads the configuration and `SIGINT` and `SIGTERM` quit, as on macOS.

**Observed** on 2026-12-19, with `tests/tray/check-linux.sh` and two sites on loopback, the script speaking to the program as a host does: it reads the properties and the layout and sends `clicked`.

- In a Debian 13 container, as a normal user with no capability, on a private bus: with no watcher the program said so and kept running; it registered when a stand-in watcher appeared and again when it returned; the check at start showed one site open and one closed; `clicked` on "Open" ended in failed, never open; `SIGHUP` showed a site added meanwhile; "Quit" ended the program and released its name. 17 checks.
- On GNOME Shell 50 on Wayland with the AppIndicator extension, on the session bus: the shell listed the item, and the same checks of the item, the menu, `clicked`, the reload and "Quit" passed. 14 checks. Nobody looked at the panel.

**What the macOS prototype showed.** It lives in `prototypes/tray-macos/`: one Objective-C++ file of about 700 lines with no third-party code, built with Apple clang 21 for arm64 only and signed ad hoc. I ran it on 2026-12-19 on macOS 27.2 on Apple silicon. I started it over ssh while the Mac was in use, so the script kept to one brief opening of the menu. Every row is **observed** unless it says otherwise.

| Check                                   | Result                                                                                                                                                                                  |
| --------------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Start without privileges                | Not root. An ssh session is outside the graphical session, so the prototype starts through LaunchServices, from a small bundle                                                          |
| No Dock icon                            | The system lists the process as a UI element                                                                                                                                            |
| The status item                         | It has a window on a screen, at scale 2. Whether a person sees it was not checked: a menu bar manager can hide it                                                                       |
| Template icon                           | The image is a template. The four shapes read at 1x and 2x on a light and a dark background, drawn to a file. The real menu bar in dark mode was not looked at                          |
| The menu, rebuilt in `menuNeedsUpdate:` | One entry per site, on the main thread, and it follows an added and a removed site. This is the prototype's own account: reading a menu from outside needs the accessibility permission |
| A click                                 | The button's own click opened the menu, and it closed                                                                                                                                   |
| A menu entry                            | "Open" reached its action, and the site walked through knocking and verifying to open                                                                                                   |
| Main Thread Checker                     | It was loaded into the process and reported nothing                                                                                                                                     |
| Routing socket                          | It opens without root. In three seconds it delivered 27 messages that were neither an address nor an interface change                                                                   |
| Path monitor                            | It delivers a first update. In one run of four a second one followed half a second later, with the same status and families                                                             |
| Sleep and wake                          | The observers are registered. No sleep happened                                                                                                                                         |

The checks that need a person at the Mac are not done: the item seen in the menu bar, a real click, the keyboard, dark mode, real network changes, a wake from sleep and the previous release of macOS. The prototype's `README.md` lists them. Nothing in the run argues against the proposal for macOS.

**What the Linux prototype showed.** It lives in `prototypes/tray-linux/`: one source file of about 1100 lines that links libsystemd and nothing else, with no tray library. One sd-event loop serves the session bus, the system bus, the netlink socket, the timers and the command channel. I ran it on 2026-12-19 on two machines: Xfce 4.20 on X11 (Debian 13, g++ 14.2, libsystemd 257) and GNOME Shell 50.1 on Wayland with the AppIndicator extension (an Ubuntu-based distribution, g++ 15.2, libsystemd 259). The script reads the result from outside the process with `busctl`. Every row is **observed** unless it says otherwise.

| Check                               | Result                                                                                                                                                                                                                                                                                                                                                                                        |
| ----------------------------------- | --------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| Start without privileges            | A normal user with no capability, also inside the network namespace of the checks                                                                                                                                                                                                                                                                                                             |
| Registration                        | The watcher of each desktop lists the item and drops it when the prototype quits. On Xfce the watcher is the panel, on GNOME it is the shell with the extension                                                                                                                                                                                                                               |
| A host adopts the item              | Both hosts read the sixteen item properties at once, the pixmap among them, and asked for the menu layout without a click. On GNOME I saw the icon in the panel, drawn from the pixmap in its own colours, in three of its four shapes. On Xfce nobody looked: that machine has no screenshot tool, and I installed none                                                                      |
| What the hosts ask                  | Xfce asks for six properties per entry and repeats the layout call after every `LayoutUpdated`, with a `GetGroupProperties` call per submenu. GNOME asks for two, and called `AboutToShow` on the root once                                                                                                                                                                                   |
| Both icon routes                    | The pixmap route offers five sizes in ARGB32, and the four states read back from the pixel data. The name route offers a theme icon and an empty pixmap. Both read back on both hosts; how each host draws them was not seen                                                                                                                                                                  |
| The menu                            | One entry per site with the actions its state allows; it follows an added and a removed site, and the revision grows                                                                                                                                                                                                                                                                          |
| A click                             | On GNOME a left click on the icon opened the menu, with the submenus unfolding inside it, and choosing "Open" sent a `clicked` event from the shell that walked the site through knocking and verifying to open. On Xfce the event came from `busctl`: nobody clicked                                                                                                                         |
| Labels that change                  | GNOME reads the structure again after `LayoutUpdated` but keeps the label of an entry it already knows: the menu showed a site as unknown beside the actions of an open site. The prototype now announces each entry whose label or enabled flag changed with `ItemsPropertiesUpdated`, and the menu follows. No scripted check could see it, because Xfce and `busctl` read everything again |
| No watcher                          | On a private bus the registration fails, the prototype says there is no tray and keeps running                                                                                                                                                                                                                                                                                                |
| A watcher that comes and goes       | With a stand-in watcher on the private bus, the prototype registers when it appears and again when it returns. A real panel restart was not done                                                                                                                                                                                                                                              |
| GNOME without the extension         | With the extension disabled the session has no watcher: the prototype says there is no tray, keeps running and still answers on the bus, and the rest of the session part passes. When the extension is enabled again the prototype registers by itself, and the shell reads the icon and asks for the menu layout                                                                            |
| Netlink monitor                     | It opens without privilege. In a private network namespace a dummy link with documentation addresses made a burst of link, address and route events, which became one change; removing it made one more. Xfce machine only                                                                                                                                                                    |
| The namespace on the second machine | Skipped: that distribution does not let a normal user create a user namespace. Every other check passed there                                                                                                                                                                                                                                                                                 |
| Suspend and resume                  | The match on `PrepareForSleep` is accepted on the system bus without privilege. No suspend happened                                                                                                                                                                                                                                                                                           |

Three things came out of the build. The sd-event timer accuracy defaults to 250 ms, which stretched a short timer far past its period until I set it. The sd-bus vtable macros need two warnings silenced locally under `-Wpedantic -Wextra` in C++. And a design that relies on `AboutToShow` to refresh the menu would fail on Xfce, which never called it: the menu must be current whenever a host asks for the layout.

The checks that need a person or another desktop are done in part. On GNOME I saw the icon, opened the menu with a click and chose an entry, and that run found the stale labels of the table. Not done: the same on Xfce, the right and the middle button, a panel restart, real network changes outside a namespace, a real suspend, and Plasma on Wayland and X11. The prototype's `README.md` lists them. Nothing in the run argues against the proposal for Linux, and sd-bus was enough.

### 4.3 The YAML schema, version 1

**Decided** (decision 5). A local file:

```yaml
version: 1

sources:
  - name: personal
    type: github
    host: github.com
    account: example-user
    repo: example-user/knock-config
    path: sites.yaml
    ref: main

defaults:
  delay: 200ms
  family: auto

sites:
  - name: home-ssh
    host: gateway.example.org
    open:
      - 7000/udp
      - 8000/tcp
      - 9000/udp
      - 7500/udp
    close:
      - 9100/udp
      - 9200/udp
    delay: 300ms
    open_for: 8h
    probe:
      type: tcp
      port: 2222
      timeout: 2s

  - name: lab
    host: 192.0.2.10
    family: ipv4
    open:
      - 7000/tcp
      - 8000/tcp
      - 9000/tcp
    delay: 100ms
    probe:
      type: tcp
      port: 22
```

The keys of a site:

| Key                 | Required | Meaning                                                               |
| ------------------- | -------- | --------------------------------------------------------------------- |
| `name`              | Yes      | Unique in its file. Sites from a source show as `source/name`         |
| `host`              | Yes      | A name or a literal address                                           |
| `mode`              | No       | `knock`, the default. The second mode adds its own value and keys     |
| `open`              | Yes      | The sequence that opens, as `port/protocol`, with 1 to 32 steps       |
| `close`             | No       | The sequence that closes. Without it the menu offers no "Close"       |
| `delay`             | No       | The pause between knocks                                              |
| `family`            | No       | `auto`, `ipv4` or `ipv6`                                              |
| `source_address`    | No       | The local address to send from                                        |
| `payload`           | No       | The UDP payload in hexadecimal; one zero byte by default              |
| `open_for`          | No       | How long the server keeps the allowance, for the countdown            |
| `on_network_change` | No       | `probe`, the default, or `knock`                                      |
| `probe`             | No       | `type`, `port` and `timeout`. Without it the site never shows as open |

The rules of the format:

- **`version` is an integer, required and checked first.** A file with a higher version is refused with a message that says so. Pulsa never guesses at a newer format.
- **Unknown keys are errors.** A typo such as `prot: udp` must not knock with the wrong protocol in silence. Keys that start with `x-` are the one tolerated exception.
- **The protocol is always written.** `7000/udp` or `7000/tcp`, with no default.
- **Durations carry a unit:** `ms`, `s`, `m` or `h`.
- **Pulsa converts every scalar itself.** The YAML library hands over strings, so `no`, `on` and `off` never turn into booleans.
- **A plain subset.** No anchors, aliases, merge keys, tags or multiple documents.
- **Hard limits,** enforced before and after parsing: 256 KiB per file, 8 levels of depth, 256 sites, 32 steps per sequence, and bounded delays and timeouts.
- **Errors name the place:** file, line, column and key.
- **No commands.** Nothing in the schema runs a program (section 2.4).
- **A remote file cannot contain `sources` or `on_network_change`.** Its sites are always probed, never knocked, when the network changes.

**The JSON Schema, for editors and for whoever offers a file.** The format is published as JSON Schema, draft 2020-12, the current version (`https://json-schema.org/specification`, read 2026-12-20). A YAML file is checked as the data it holds, so any validator of that standard checks a Pulsa file. There are two schemas in `schema/`:

- `pulsa-v1.schema.json` describes a local file, `pulsa.yaml` or a file a source of type `file` points at.
- `pulsa-v1-remote.schema.json` describes a file a source points at, such as one a server offers to its users behind authentication. It has no `sources` and no `on_network_change`, and is derived from the first by `tests/schema/check_schema.py --write`.

A file names its schema in a comment, which Pulsa's loader never reads, so the format needs no new key:

```yaml
# yaml-language-server: $schema=https://raw.githubusercontent.com/LuisPalacios/pulsa/main/schema/pulsa-v1-remote.schema.json
version: 1
```

That line is the modeline of the YAML language server, which validates against draft 2020-12 and reads YAML 1.2 (`https://github.com/redhat-developer/yaml-language-server/blob/main/README.md`, read 2026-12-20). From the command line, `check-jsonschema --schemafile <schema> <file>` validates YAML files as they are (`https://check-jsonschema.readthedocs.io/en/stable/usage.html`, read 2026-12-20). The `raw.githubusercontent.com` address answers once the repository is published.

The schema is the public contract, and the loader stays the judge. The loader validates by hand, to give better messages that never repeat a value and to avoid a dependency. What a schema cannot say stays in the loader alone: unique names, the bounds of each duration, the size and depth limits, and the plain subset of YAML. The schema is stricter in one way: a value that YAML would read as a number, such as a payload of digits, must be quoted, while the loader takes it either way.

The two agree on the same fixtures, in `tests/data/valid/` and `tests/data/invalid/`. `test_config.cpp` loads them, and `tests/schema/check_schema.py` checks them against the schemas; a fixture named `loader-only-` breaks one of the rules a schema cannot state, and the check makes sure the schema still accepts it, so that the list above stays true.

**Library: yaml-cpp** (MIT), **decided**. It is built from its source at a pinned commit and linked statically (decision 7). It rejects duplicate keys (`[yaml-cpp] src/nodebuilder.cpp:136-144`), bounds depth with a guard of 500 (`src/singledocparser.cpp:55`), reports line and column, and has a project in OSS-Fuzz (`https://github.com/google/oss-fuzz/tree/master/projects/yaml-cpp`).

Its weak points are known and contained by the rules above. Its boolean conversion accepts the YAML 1.1 words (`src/convert.cpp:41-73`). It had three stack-exhaustion CVEs in versions 0.5.3 to 0.6.2 (CVE-2017-5950, CVE-2018-20573, CVE-2019-6285, read at `https://cveawg.mitre.org/api/cve/`). Its releases are years apart.

- rapidyaml (MIT) has a non-recursive parser, but its default error handler calls `abort()` unless it is built otherwise (`[ryml] CMakeLists.txt:19`), and it accepts duplicate keys by default (`doc/sphinx_yaml_standard.rst:30-68`).
- libyaml (MIT) is a small C event parser that also has a project in OSS-Fuzz, but its depth limit arrived only in 0.2.6 (`[libyaml] Changes:6-9`).
- libfyaml (MIT) has no stable 1.0 yet (`[libfyaml] CHANGELOG.md:8`), and I found no port of it in vcpkg or Conan Center.

### 4.4 Compared with the formats studied

| Format               | Shape                                   | What Pulsa takes                                                    | What Pulsa leaves                         |
| -------------------- | --------------------------------------- | ------------------------------------------------------------------- | ----------------------------------------- |
| `knock` command line | `host port[:proto] ...`                 | A protocol per port, a delay in milliseconds                        | No profiles                               |
| `knockd.conf`        | INI, a section per door                 | Open and close as separate sequences                                | It is a server format, with commands      |
| knockr profiles      | `ssh_config` style, two fields per line | Named sites, the permission check, a verification port, strict keys | One protocol for the whole sequence       |
| `.fwknoprc`          | Named stanzas of `KEY value`            | A stanza per server, keys inside the profile                        | Options that mirror command-line flags    |
| `letmein.conf`       | INI with user and resource identifiers  | Abstract identifiers for the second mode                            | A system-wide default location            |
| OpenSPA file         | YAML with a `version` string            | A version key, one self-contained file                              | A version that the loader does not act on |
| `connection` presets | TOML, with a command to run afterwards  | Named presets                                                       | The command hook                          |

### 4.5 The build matrix

Decision 7 fixes C++23 on each system's own compiler, trimmed to what the three support. The prototype in `prototypes/build-matrix/` measures that trim: 27 small programs, one per feature the design may use, each its own CMake target, built and run with C++23 and no compiler extensions. I ran it on 2026-12-19. Every row is **observed**.

| Row                       | Compiler and library                                | CMake                        | Passed   |
| ------------------------- | --------------------------------------------------- | ---------------------------- | -------- |
| Windows 11                | MSVC 19.51 (Build Tools 2026), its STL 202604       | 4.4, Visual Studio generator | 27 of 27 |
| macOS 27.2, Apple silicon | Apple Clang 21, libc++ 22.1, deployment target 14.0 | 4.5, Ninja                   | 20 of 27 |
| Ubuntu, x86_64            | GCC 15.2, libstdc++                                 | 4.2, Makefiles               | 26 of 27 |
| Debian 13, in a container | GCC 14.2, libstdc++                                 | 3.31, Ninja                  | 24 of 27 |

Seventeen features pass in all four rows: `std::expected` with its monadic operations, `std::print`, `std::format` of durations and time points, `std::ranges::to`, the views `zip`, `join_with` and `split`, `ranges::contains` and `fold_left`, `string::contains`, `std::byteswap`, `std::to_underlying` and `std::unreachable`, `std::jthread` with a stop token, `std::source_location`, `to_chars` for a floating-point number, and the language features deducing `this`, `if consteval`, a static `operator()`, a subscript with two arguments, `[[assume]]` and `auto(x)` with the `uz` suffix.

Ten do not, and the product does without them:

| Feature                                                                                            | Missing on                                      | What the product uses instead                                                        |
| -------------------------------------------------------------------------------------------------- | ----------------------------------------------- | ------------------------------------------------------------------------------------ |
| `std::generator`, `std::move_only_function`, `std::stacktrace`, `views::chunk`, `views::enumerate` | Apple's libc++                                  | Plain loops and `std::function`; no stack trace in the first version                 |
| `std::chrono::current_zone`                                                                        | Apple's libc++                                  | The system's local-time call, behind the core's clock                                |
| `from_chars` for a floating-point number                                                           | macOS before 26, at a deployment target of 14.0 | Durations are integers with a unit (section 4.3), read with the integer `from_chars` |
| `std::flat_map`, formatting a range                                                                | GCC 14                                          | `std::map` and an explicit loop                                                      |
| `ranges::starts_with`                                                                              | GCC 14 and 15                                   | `ranges::mismatch` or a comparison of the prefix                                     |

Three more facts for the build:

- **MSVC has no stable C++23 switch.** CMake asks for `-std:c++latest`, and without `/Zc:__cplusplus` the macro `__cplusplus` still reads 199711. Code tests `_MSVC_LANG` or a feature macro, never `__cplusplus`.
- **The deployment target is a choice with a cost.** At 14.0, Apple's library hides what it added later, such as the floating-point `from_chars`. A higher target would gain them and lose the Macs that run older systems.
- **No warning** came from any probe, with `/W4 /permissive-` on MSVC and `-Wall -Wextra -Wpedantic` elsewhere.

**yaml-cpp, built from source.** In the Debian container only, as third-party code is never run on the host, CMake fetched yaml-cpp at the commit of section 1.1, built it as a static library with no warning, and linked it into a check program of about 360 KiB that needs no shared library of yaml-cpp. On synthetic input it showed:

- It loads the example of section 4.3, and a node knows its line and column.
- A scalar such as `no` reads back as the text `no`.
- A duplicate key is refused, but the error points at the start of the map, not at the second key. The loader names the key itself.
- 200 levels of nesting load, and 2,000 are refused with an exception, not a crash.
- Its event parser reports anchors, aliases, explicit tags and a second document, so the loader can refuse the plain subset's exclusions before it builds a node.
- A broken file is refused with a line and a column.

The Windows and macOS builds of yaml-cpp wait for the product build, which brings it in through the same pinned commit.

## 5. Proving that it works

The author's word is not evidence. Each claim below is checked by something anyone can run again.

- **Reference servers in containers.** The lab is a small container network with three roles: a server, the client under test and a bystander with a second address. The server role runs, in turn, knockd, the nftables rulesets of section 1.5 (the TCP example and the UDP variant with a close port) and, for the second mode, letmein. Third-party servers run only inside containers.
- **Firewall state.** Each test reads the server's own state before and after: the nftables set with the client's address and its timeout, or the rule that knockd added. "Open" in Pulsa must match an entry on the server, and "closed" its absence.
- **A probe from a second address.** While the client shows `open`, the bystander's probe must fail. This proves that the allowance is per source, and that the probe is not true for trivial reasons.
- **Capture compared with the reference client.** The lab captures on the server side while Pulsa knocks, and again while the `knock` client sends the same sequence. It compares order, protocol, destination ports, flags, payload length and gaps within a tolerance. The assertion that matters most: one SYN per TCP knock and zero retransmissions.
- **Negative tests.** With `tc netem` on the client's interface: a lost knock, reordered knocks and a delay beyond the server's window. Also a wrong sequence, an expired allowance, a probe port that stays closed and a close sequence. In every case Pulsa must end in `failed`, `closed` or `unknown`, and never in `open`.
- **Hostile configuration.** A corpus of bad files: deep nesting, aliases, duplicate keys, oversized input, unknown keys, a higher version, a remote file with `sources`. The loader runs under a fuzzer and sanitizers.
- **`gh` failures.** A stand-in `gh` executable plays each case: missing, too old, unknown account, no access, slow keyring. No test touches a real account or a private repository.
- **No privileges.** The client container runs as a normal user with every capability dropped. A developer's account is often an administrator, so this needs its own test, and on Windows and macOS a run as a standard user on a real machine.
- **A gate on three systems.** I run the local gate of section 6.3 before merging. Its Linux lane runs the lab in containers. Windows and macOS build and run the unit and loopback tests on my machines. The release workflow checks the packages separately.
- **A stated gap.** The one-SYN proof on Windows and macOS does not come from the gate's loopback tests. It comes from captures on real machines, as in phase 0 (section 3.2), and again before each release with the release's own engine.
- **Signed releases on clean machines.** On each system I install the release on a machine that never saw the build. I also verify the signature over the tag and checksum manifest by hand with `ssh-keygen -Y verify` and the repository's `allowed_signers`, then check the package with `sha256sum --check` (section 6.3). If I adopt paid signing, I will also run `signtool verify /pa /all /tw /v` on Windows and `codesign -vvv --deep --strict` with `spctl -vvv --assess --type exec` on macOS.

The evidence of a run (captures with the lab's invented ports, set dumps, logs) is kept as an artifact of that run.

A first lab of this shape already ran by hand (section 1.11). It used a throwaway client, so it proves how the servers behave and that the technique works without privileges on Linux.

The lab of phase 1 lives in `tests/lab/` and runs Pulsa itself, built from the tree, on any machine with Docker. **Observed** on 2026-12-19, with Docker Desktop on Windows and with Docker on Debian 13, 55 checks each, and 58 on Docker Desktop with the network monitor:

- The nftables UDP variant, its TCP form and knockd open and close, each confirmed by the probe and by the server's set; the bystander's probe fails meanwhile.
- A site that answers gets nothing; a wrong order ends in `failed` with the server closed; IPv6 opens IPv6 alone and `auto` opens both; a site without a probe ends in `sent`.
- Each TCP knock is one SYN on the server's capture, with nothing else on the knock ports.
- On a network shaped with `tc netem` from a helper that joins the client's namespace: a lost knock ends in `failed` with a hint to try again, and the retry opens; a first knock held back 400 ms past the others breaks the order and fails, while a site whose delay exceeds the hold-up opens; 150 ms on every segment still confirms.
- An allowance of 4 s runs out and `status` shows `closed`, as the server's set does. A probe at the wrong port ends in `failed` although the server let the client in: Pulsa never shows `open` without the probe.
- The `knock` client of the knockd package, in a container of its own, opens knockd, and the server's capture shows the same destination ports and flags, in the same order, for it and for Pulsa. Payload lengths and gaps are not compared yet.

The hostile configuration lives in `tests/fuzz/`, also in a container. The unit tests run built by GCC with AddressSanitizer and UndefinedBehaviorSanitizer, yaml-cpp included. A libFuzzer target built by Clang with the same sanitizers feeds the loader any text, as a remote and as a local file, and checks that a local file that loads, written back as `sites.yaml`, loads to the same sites. **Observed** on 2026-12-19: no finding in about 400,000 inputs over 120 s. A deliberately broken writer was found within seconds, which shows the check can fail. The gate's Linux lane fuzzes for one minute; a longer run is `bash tests/fuzz/fuzz.sh -t <seconds>`.

## 6. Plan and decisions

### 6.1 Phases

Each phase is a work unit with its task issues, and each ends with `./scripts/health.sh` clean and its documents updated.

- **Phase 0: decisions and prototypes.** The decisions of section 6.2, taken on 2026-12-19. The build matrix, done (section 4.5). The three tray prototypes with the network monitor: all three are built and pass their scripted checks, and they wait for their manual checks and for Plasma (section 4.2). The one-SYN capture, done on Linux, Windows and macOS (sections 1.11 and 3.2), and the nftables variant (section 1.11). It ends when the prototypes pass and the decisions are taken.
- **Phase 1: core and CLI.** Configuration schema and loader, knock engine, probe, state machine and the CLI, with the commands that add, edit and remove a site (section 3.8). The lab with knockd and nftables. The local gate on the three systems (section 6.3).
- **Phase 2: tray.** The three backends on the chosen technology and the network monitor, wired to the core. The window that manages sites, in the form decision 12 gives it.
- **Phase 3: remote configuration.** GitHub sources through `gh`, the cache, the review of changes. Built (section 3.6); a real reading of a private repository waits for its manual check.
- **Phase 4: second mode.** The protocol chosen in decision 4, checked against its published test vectors and its reference server.
- **Phase 5. Releases.** Section 6.3 covers the workflow, packages, local signature and installers. I still need to rehearse on hosted runners, measure queue times and check each installation on a clean machine.

### 6.2 Decisions that are mine

I made these decisions on 2026-12-19 and revised decision 8 on 2026-12-21. Each decision points to the reasoning behind it.

**1. The project license: GPL-3.0-or-later. Decided.** The design copies no third-party code: it takes ideas, formats and protocols, and it runs the reference servers only in containers. So the choice was about what I want others to be able to do with Pulsa, and about what I may want to copy later. This was the comparison:

| Option           | Code Pulsa could copy, with attribution                                                                                 | Code that stays out of reach                               | What it asks of others                                            |
| ---------------- | ----------------------------------------------------------------------------------------------------------------------- | ---------------------------------------------------------- | ----------------------------------------------------------------- |
| MIT              | letmein, knockr, OpenSPA, WireGuard for Windows, Tailscale, SDL, `fyne-io/systray`, yaml-cpp                            | knock and knockd, `libfko`, `libayatana-appindicator-glib` | Keep the notice                                                   |
| Apache-2.0       | The same                                                                                                                | The same                                                   | Keep the notices, state changes; it adds an explicit patent grant |
| GPL-3.0-or-later | All of the above, plus knock and knockd and `libfko` (both GPL-2.0-or-later) and `libayatana-appindicator-glib` (GPL-3) | Nothing that was studied                                   | Every distributed derivative is GPL too, with its source          |

- I proposed a permissive license, and I chose the copyleft one: whoever distributes a changed Pulsa gives its source too.
- The Qt fallback of decision 3 links the system's Qt dynamically, which GPL-3 allows, with the LGPL-3 duties of section 4.1.
- The GPL row assumes that GPL-3 accepts Apache-2.0 code. I did not read that in a source for this document (section 7). The MIT code of the table does not depend on it.
- The `LICENSE` file carries the license's official text. Third-party code enters the repository only with its `NOTICE` entry.

**The schemas of the format are MIT. Decided** on 2026-12-20. The JSON Schemas in `schema/` are under the MIT License, in `schema/LICENSE`, and say so in their `$comment`. A format is free to implement in any case; the license covers copying the schema files themselves, so that a server or another client can ship them with no condition beyond the notice. The rest of Pulsa stays GPL-3.0-or-later.

**2. The name: "pulsa" stays. Decided.** I keep it knowing that registered trade marks exist in the software classes (section 1.10). Pulsa is a personal, non-commercial project.

**3. The tray technology: native thin backends. Decided.** One small backend per system behind one C++ interface, as the prototypes are, with Qt as the fallback for the Linux backend alone (section 4.2).

**4. The second mode: letmein. Decided.** A site chooses its mode: `knock`, the classic sequence, or `letmein`, the authenticated one of section 2.5. One Pulsa handles sites of both. The client is my own C++ implementation of the published specification, never a copy of letmein's Rust code, and it is checked against the repository's test vectors and against its reference client and server, run in a container. It comes in phase 4.

**5. The schema and the YAML library: schema version 1 and yaml-cpp. Decided.** The schema is the one of section 4.3. letmein adds its own keys in phase 4, under a site whose `mode` is `letmein`.

**6. Cryptography for the second mode: my own implementation. Decided.** SHA3-256 from FIPS 202 and HMAC from RFC 2104, written in the core and checked against NIST's published vectors and against letmein's. No system library and no third-party library. It comes in phase 4.

**7. The C++ standard and the toolchains: C++23 on each system's own compiler. Decided.** MSVC, Apple Clang and GCC, trimmed to what the three support. The build matrix of section 4.5 measured the trim.

- **Third-party code is compiled in.** A dependency such as yaml-cpp is built from its source at a commit pinned in the repository and linked statically into each program. Pulsa links against no third-party library on the machine.
- **The system is linked as it comes.** Libraries of the system and of the desktop are linked dynamically, because they cannot be compiled in: Win32 on Windows, AppKit and the Network framework on macOS, libsystemd and GTK 4 on Linux. The settings program needs GTK 4 on the machine; the tray and the CLI do not.
- **macOS builds are for Apple silicon only.** There is no universal binary and no x86_64 build. My reason is that I expect Apple to stop supporting Intel Macs soon; that expectation is **not verified** in an Apple source.

**8. Release builds and signing. Decided on 2026-12-21.** I use standard GitHub-hosted runners for the three release builds. I sign the tag and the package checksums together with my local SSH key before publishing (section 6.3). Only I authorize publication. The workflow never receives the private key.

I ship the first releases without a Windows publisher certificate or Apple Developer ID signing and notarization. I keep the ad hoc signature on the Apple silicon bundle. I document how to open the applications and will reconsider paid signing as usage grows.

On 2026-12-19 I recorded [Apple's membership fee](https://developer.apple.com/support/enrollment/) of 99 USD a year and [Microsoft's eligibility requirements](https://learn.microsoft.com/en-us/azure/artifact-signing/quickstart) for individual developers in the United States and Canada. A certificate authority offers another route on Windows.

**9. Two defaults that are policy: both as proposed. Decided.** Pulsa does not knock again after a network change (section 3.5), and a remote change to a known site waits for my acceptance (section 2.4).

**10. Language: English. Decided.** This document is in English, as the rest of the repository; the brief stays in Spanish.

**11. The brief: generic reference servers. Decided.** The brief and section 1.5 describe two reference servers as examples of what sits on the other side: whoever sets up this client must know that a server has to exist and how Pulsa proposes to reach it. They describe no server of anyone in particular, and they name no host or port.

**12. Managing sites from the application: a native window in a program of its own. Decided.** Section 3.8 holds the design and the three prototypes. An edit lands in a file the application owns; a YAML file written by hand is never rewritten. The window is native on each system: Win32, AppKit and GTK 4. An edit shows in the tray when the window closes, as in the prototypes; since phase 3 the tray also watches the folder, so it shows within two seconds (section 3.6).

### 6.3 Local merge gate and release builds on GitHub

**Decided on 2026-12-21.** I keep the local gate for merges. I use [the release workflow](releasing.md) to build the three release packages and prepare a draft. I sign and publish from my own machine. Each system gets a one-line install.

#### Before a merge

I run `./scripts/gate.sh` on the committed `HEAD`. All three lanes run in parallel on clean copies of that commit, locally or over SSH. I keep the host names in the ignored `.env` file.

- **Windows and macOS** build with MSVC and Apple Clang respectively and run the unit and loopback tests. macOS also runs ThreadSanitizer and the repository health checks.
- **Linux** runs the container lab, sanitizers, fuzzing and the tray and settings checks.

A full pass records a marker for that exact commit in the clone. The pre-push hook checks the marker for a direct push to `main`. Before merging a PR I require the marker for its head even when GitHub shows a green `local-gate` status.

#### Release workflow

I use standard GitHub-hosted runners on GitHub Free. Their compute is free for this public repository. I reserve `.github/workflows/release.yml` for two events. Branch pushes and pull requests trigger neither.

- **Tag push.** I tag a commit on `main` that passed the local gate. A squash creates a new commit, so I run the gate on that commit if it lacks its own marker. I push the tag. The workflow accepts only `vX.Y.Z` with three numeric components and checks that the tagged commit belongs to `main` before building.
- **Manual run.** I use `workflow_dispatch` to rehearse the build, tests and packaging without creating a tag or changing a release. I can download the workflow artifacts for inspection.

Three jobs build in parallel from clean checkouts of the same commit. I use MSVC for Windows x64, Apple Clang for macOS arm64 and GCC in a pinned container on a Linux x86_64 runner. CMake receives the release tag as `PULSA_VERSION` and embeds the full commit ID. An ordinary untagged build identifies itself as a development build.

Each job builds in Release mode, runs CTest and checks the contents of the extracted package. All three programs must be present. On macOS I check that the tray can open the bundled settings app. On Linux I check that the build included the tray and settings even though CMake can omit them when desktop libraries are missing.

I use the Ubuntu 24.04 image pinned in `scripts/Containerfile.release` as the Linux baseline. In that container I run the extracted settings program against GTK 4 and check all three programs for missing symbols and requirements above glibc 2.39 or GLIBCXX_3.4.33. The tray also needs libsystemd.

Only a successful tag run with all three packages can create a **draft**. Only the job that assembles the draft gets `contents: write`. It uploads the packages and one `checksums.sha256`. A failed job cannot publish a release. Workflow artifacts are available separately for seven days. A rerun must preserve any signed draft or published release.

#### Local signature and publication

I run `./scripts/sign-release.sh vX.Y.Z` on my machine. The script uses `./scripts/gh-as-owner.sh` for GitHub operations. It checks the tag and commit against the successful run, downloads the draft and verifies the exact list of packages. It recomputes every SHA-256 digest and stops on a missing, extra or changed file.

I sign the bytes of `pulsa <tag>`, a newline and the exact contents of `checksums.sha256` with `ssh-keygen -Y sign` in the `pulsa-release` namespace. The tag binds the signature to this version. The namespace distinguishes a release signature from a commit signature.

My private key stays in my local SSH agent. I publish the public key in `allowed_signers` and embed it in both install scripts. The script verifies the signature locally, uploads `checksums.sha256.sig` and publishes the draft only after verification succeeds. A failure leaves the release unpublished.

#### Runner choice and evidence

I record queue time separately from build and test time for each platform. I will consider isolated runners at home only if repeated measurements show that hosted queues delay Pulsa releases. I will review isolation and test the toolchain on each candidate machine first. The local gate machines remain separate from Actions.

I took the draft and local signature procedure from [Gitbox's release guide](https://github.com/LuisPalacios/gitbox/blob/5f5967ee6002ea6980c0915c9b934a9c1547407b/docs/releasing.md) and the tag and manual triggers from [its earlier workflow](https://github.com/LuisPalacios/gitbox/blob/28ae2516b4b60e6c79c5adc85fa1328df9d14856/.github/workflows/ci.yml). I used the design only. Any code I later copy gets a `NOTICE` entry.

I checked the Gitbox sources and GitHub's [billing rules](https://docs.github.com/en/billing/concepts/product-billing/github-actions), [standard runner architectures](https://docs.github.com/en/actions/reference/runners/github-hosted-runners), [workflow triggers and permissions](https://docs.github.com/en/actions/reference/workflows-and-actions/workflow-syntax) and [risks of self-hosted runners in public repositories](https://docs.github.com/en/actions/reference/security/secure-use#hardening-for-self-hosted-runners) on 2026-12-21.

#### Packages and installation

I keep the package names fixed so the install scripts can find them.

| Asset                       | Contents                                                                        |
| --------------------------- | ------------------------------------------------------------------------------- |
| `pulsa-windows-x64.zip`     | `pulsa.exe`, `pulsa-tray.exe` and `pulsa-settings.exe`                          |
| `pulsa-macos-arm64.zip`     | `Pulsa.app`, the tray application, with the settings program and the CLI inside |
| `pulsa-linux-x86_64.tar.gz` | The three programs, a desktop entry and the icon                                |
| `checksums.sha256`          | SHA-256 digests of the three packages                                           |
| `checksums.sha256.sig`      | My SSH signature over the tag and the checksum manifest                         |

I defer Windows on ARM and Linux on ARM until I can test each on hardware of my own.

**One-line installation.** Once I publish the first signed release, I can install it with the script for my platform from `main`.

```bash
bash <(curl -fsSL https://raw.githubusercontent.com/LuisPalacios/pulsa/main/scripts/install.sh)
```

```powershell
irm https://raw.githubusercontent.com/LuisPalacios/pulsa/main/scripts/install.ps1 | iex
```

- **Verify first.** Before unpacking anything, each script checks the signature against the key it carries and then the SHA-256 of the asset. A missing signature, a wrong key or a changed file stops the install. The check needs `ssh-keygen` from OpenSSH 8.2 or later; Windows 10 and 11 ship one in `C:\Windows\System32\OpenSSH\`, which is **not verified** on every edition.
- **Install for the user, without administrator rights** (section 3.7):
  - Windows: `%LOCALAPPDATA%\Programs\Pulsa\`, with a Start menu entry.
  - macOS: `/Applications/` when the user can write there, and `~/Applications/` otherwise.
  - Linux: `~/.local/bin/`, with a desktop entry in `~/.local/share/applications/`. When GTK 4 is missing, the Linux script says that the settings program needs it and installs no package itself.
- **Unsigned builds** (decision 8). Once the signature has passed, the script removes the download mark: the quarantine attribute on macOS, the mark of the web on Windows. A user who downloads a zip by hand allows the application as the README explains.
- **First install.** I enable tray startup at login when there is no installation. I use the managed installation directory on Windows and the installer receipt on macOS and Linux. A missing login entry on an existing installation stays absent. A full uninstall removes the installation record.
- **Options.** I use `--version <tag>` for a release other than the latest, `--autostart` to explicitly enable startup again and `--uninstall` to remove Pulsa.
- **Updates on demand.** I run the install command again. I verify the download and stage the replacement before asking a running tray to quit. I leave an identical installation running and preserve the login preference. If Settings is open I ask the user to finish editing before replacing the program. I restart the tray only if it was running. Pulsa itself makes no update requests.

On Windows I check the [process](https://learn.microsoft.com/en-us/windows/win32/cimwin32prov/win32-process) and [window owner](https://learn.microsoft.com/en-us/windows/win32/api/winuser/nf-winuser-getwindowthreadprocessid) before asking the tray to quit with [WM_CLOSE](https://learn.microsoft.com/en-us/windows/win32/winmsg/wm-close). On Linux I check the [executable](https://man7.org/linux/man-pages/man5/proc_pid_exe.5.html) before sending [SIGTERM](https://man7.org/linux/man-pages/man7/signal.7.html). On macOS I tested the executable path reported by `ps` with a temporary process. I checked these sources and the process lookup on 2026-12-21.

## 7. Not verified

Everything below was not checked in a source, or was only derived.

**Protocols and servers**

- The text of the nftables wiki page. Section 1.5 rests on the project's test case, two mailing-list messages, the kernel source and the manual page.
- The UDP variant with a close port beyond the lab of section 1.11: one nftables version on one kernel. It is my ruleset, not the wiki's.
- That knockd and `fwknopd` need root. It is inferred from the calls they make.
- That the client needs no privileges on Windows and macOS. On Linux the lab's client ran as a normal user with no capabilities.
- Any behaviour of `fwknopd` or `letmeind`. Neither was run. knockd ran only as Debian's 0.8 package, not at the commit that was read.
- The fwknop wire details beyond the code read.
- The exact HMAC construction that letmein's Rust crate uses for SHA3-256. An implementation must be checked against the repository's test vectors.
- The completeness of the survey of other clients.

**Networking**

- One SYN per knock on Windows and macOS beyond the one capture of section 3.2: one machine of each, one network, a test client and not Pulsa's engine.
- The time of the first SYN retransmission on Windows and macOS in a vendor document. The capture saw one second on both.
- That knockd counts the ECN-marked SYN of macOS itself: the lab showed it with a Linux client that marks its SYN the same way.
- Whether a standard user may issue `SIO_TCP_INITIAL_RTO` on Windows.
- The wording of netlink(7) on listening to route groups without privileges. It was read as a paraphrase.
- The knock on every family with `family: auto`. It is a proposal that no source describes.

**Tray**

- That a standard account can own a Windows tray icon. Microsoft states no requirement, and the prototype ran from an administrator's unelevated token, which is not the same thing.
- Why GNOME Shell shows no status icons by default: the source is a design post of 2017 and the extension's code. What I observed on GNOME Shell 50 is narrower: without the extension the session has no watcher, and with it the shell adopts the item (section 4.2).
- sd-bus outside distributions that use systemd, and the licenses of GLib and libdbus.
- The size of a Qt deployment.
- Quotations from Apple, freedesktop, Qt and wxWidgets pages. They came through a tool that summarizes, and need a second reading before anyone relies on their wording.
- The three prototypes under a person's hands. On Windows: real clicks, an Explorer restart, a real change of scale, real network changes, a resume from sleep, and Windows 10. On macOS: the item seen in the menu bar, a real click, the keyboard, dark mode, real network changes, a wake from sleep and the previous release. On Linux: a panel restart, real network changes and a suspend, and on Xfce also the icon seen and a real click.
- The Linux prototype on Plasma, on Wayland and on X11.
- That yaml-cpp's emitter drops comments (section 3.8). I did not read it in its source.
- Toolkits for a window with a form. Section 4.1 compares them for one icon and one menu only.
- The three settings prototypes under a person's hands. A script ran them; nobody has clicked in them or looked at them on a screen.
- Real keys on a desktop. They were pressed in a container only; on macOS no real key and no real click reached the form.
- The Linux settings prototype on Plasma, where its toolkit is a guest.
- An exit status for the macOS settings program, and whether its hidden field can be read from another process.
- The Windows settings prototype under a person's hands, in dark mode, in a high-contrast theme and with a screen reader.

**`gh`**

- Nothing was tested with an account or against a private repository.
- How the keyring behaves for a process that starts at login, on each system.
- The path and the environment that a login item receives.
- SAML single sign-on and GitHub Enterprise Server.

**Name**

- EUIPO, USPTO, TMview and national registers were not searched directly. No goods-and-services text was read.
- Whether the domains are registered. Only web requests were made.
- Registries that were not asked for: Go modules, NuGet, Docker Hub, other distributions, other forges.

**Configuration and secrets**

- The default ACL of `%APPDATA%`.
- Keystore behaviour without a desktop session, on the three systems.
- The audit of yaml-cpp's depth guard on every recursive path.

**Release**

- C++23 beyond the 27 features of section 4.5, and on compilers other than the four rows measured there.
- The `sch_netem` module on the machine that runs the gate's Linux lane.
- A run on GitHub-hosted machines, live draft creation and publication with my personal signature, queue times and one-line installs on clean machines.
- Pulsa's queue and build times on hosted runners, and whether the machines at home would improve them. I have yet to test the toolchain inside the Windows VM.
- `ssh-keygen -Y verify` in the OpenSSH that ships with each Windows edition, and `irm | iex` in Windows PowerShell 5.1.
- Which old Linux distribution carries a GTK 4 that the settings program builds against.
- That a standard user on macOS cannot write to `/Applications/`.
- The price of Microsoft's signing service, which the page did not show, and the price and key-storage rules of a certificate from a certificate authority.
- SmartScreen's reputation threshold.
- Whether GPL software can be distributed through app stores, and the compatibility of Apache-2.0 code with each GPL version. Neither was read in a source for this document.
