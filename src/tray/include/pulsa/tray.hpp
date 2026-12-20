// The part of the tray that every system shares (design, sections 3.1 and 4.2). It links no UI code:
// a backend gets a plain view (an icon state, a tooltip and a menu model), shows it, and hands back
// the identifier of the entry that was chosen.
//
// - build_view() turns a snapshot of the core into that view. It is a pure function, so it is tested
//   without a desktop.
// - TrayController owns the configuration folder, the core's Service and the network monitor. It
//   calls the presenter with a new view whenever something a person would see changed, on whichever
//   thread that happened: a backend hops to its UI thread before it touches a widget.
#pragma once

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "pulsa/config.hpp"
#include "pulsa/gh.hpp"
#include "pulsa/monitor.hpp"
#include "pulsa/net.hpp"
#include "pulsa/service.hpp"

namespace pulsa::tray {

// Four shapes, so colour is never the only signal (section 4.2).
enum class IconState : std::uint8_t { unknown, closed, busy, open };

std::string_view to_string(IconState state);

// One entry of the menu. A separator has no label; an entry with children is a submenu.
struct MenuItem {
    std::string id;      // empty: the entry does nothing when chosen
    std::string label;
    std::string detail;  // a second column, such as a site's state; a backend may join it to the label
    bool enabled = true;
    bool separator = false;
    std::vector<MenuItem> children;

    friend bool operator==(const MenuItem&, const MenuItem&) = default;
};

struct View {
    IconState icon = IconState::unknown;
    std::string tooltip;
    std::vector<MenuItem> menu;

    friend bool operator==(const View&, const View&) = default;
};

using SystemTime = std::chrono::system_clock::time_point;

// What the menu says of a site that comes from a source (design, section 2.4).
struct SiteNote {
    std::string name;
    std::string source;
    bool held = false;   // a change to it waits; it cannot be opened until it is accepted
    bool stale = false;  // the source's last refresh failed, so this is the cached copy
};

struct SourceView {
    std::vector<SiteNote> sites;
    std::vector<std::string> problems;  // one menu line each
    std::vector<std::string> held;      // the sources with a change that waits
};

// The view of a snapshot. sites gives what the snapshot does not hold, such as whether a site has a
// close sequence; problem, when not empty, is a configuration error the menu shows on its own line;
// sources marks the sites of the sources and offers to accept a change that waits.
View build_view(const Snapshot& snapshot, const std::vector<Site>& sites, std::string_view problem, SystemTime now,
                const SourceView& sources = {});

// What a menu identifier asks for.
enum class Verb : std::uint8_t { open, again, close, check, reload, settings, quit, accept };

struct Action {
    Verb verb = Verb::reload;
    std::string site;  // empty for reload, settings and quit; the source's name for accept

    friend bool operator==(const Action&, const Action&) = default;
};

std::optional<Action> parse_action(std::string_view id);

using Presenter = std::function<void(const View&)>;

struct ControllerOptions {
    ServiceOptions service;
    MonitorOptions monitor;
    bool watch_network = true;
    std::function<SystemTime()> now = std::chrono::system_clock::now;
    // What reads the GitHub sources, on a thread of its own, at start and on reload.
    std::function<std::unique_ptr<Fetcher>()> fetcher = [] { return std::make_unique<GhFetcher>(); };
    // How often the folder is looked at, so a change the settings window or an editor makes shows
    // without a reload. Zero turns it off.
    std::chrono::milliseconds watch_interval{2000};
};

class TrayController {
public:
    // Reads the folder and checks every site once, as the tray starts (a probe, never a knock).
    TrayController(Network& network, std::filesystem::path folder, Presenter presenter, ControllerOptions options = {});
    ~TrayController();
    TrayController(const TrayController&) = delete;
    TrayController& operator=(const TrayController&) = delete;

    // Reads the folder again and checks every site. A site whose definition did not change keeps its
    // state. The GitHub sources are read again on a thread of their own, and the view follows when
    // they have been.
    void reload();

    // Runs the action of a menu identifier. Settings, quit and accept are the backend's: this returns
    // false for them, and for an identifier it does not know or a command the core refused. A backend
    // starts pulsa-settings for "settings" and calls reload() when it ends. For "accept" it shows
    // describe_change() in a confirmation and calls accept() on yes.
    bool choose(std::string_view id);

    // The sites a waiting change of the source touches, and the fields, one site per line; never a value.
    std::string describe_change(std::string_view source) const;

    // Takes the change that waits, then reloads. False when there was none or it failed.
    bool accept(std::string_view source);

    View view() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace pulsa::tray
