// The tray's view of a snapshot, and the menu identifiers (design, section 4.2).
#include <algorithm>
#include <string>

#include "pulsa/tray.hpp"
#include "pulsa/version.hpp"

namespace pulsa::tray {

namespace {

SwitchState summarize(const SiteView& view) {
    auto has = [&](State state) {
        return std::ranges::any_of(view.statuses, [state](const Status& s) { return s.state() == state; });
    };
    if (view.busy || has(State::checking) || has(State::knocking) || has(State::verifying)) {
        return SwitchState::busy;
    }
    if (has(State::open)) {
        return SwitchState::on;
    }
    if (has(State::failed) || has(State::sent) || !has(State::closed)) {
        return SwitchState::unknown;
    }
    return SwitchState::off;
}

std::string progress(Operation operation) {
    switch (operation) {
        case Operation::open:
        case Operation::open_again:
            return "Connecting…";
        case Operation::close:
            return "Disconnecting…";
        case Operation::check:
            return "Checking…";
    }
    return {};
}

MenuItem entry(std::string id, std::string label, bool enabled = true) {
    MenuItem item;
    item.id = std::move(id);
    item.label = std::move(label);
    item.enabled = enabled;
    return item;
}

MenuItem separator() {
    MenuItem item;
    item.separator = true;
    return item;
}

// The first line of a message, short enough for a menu entry.
std::string one_line(std::string_view text) {
    std::string line{text.substr(0, text.find('\n'))};
    constexpr std::size_t kLimit = 100;
    if (line.size() > kLimit) {
        line.resize(kLimit);
        line += "\u2026";
    }
    return line;
}

}  // namespace

std::string_view to_string(IconState state) {
    switch (state) {
        case IconState::unknown:
            return "unknown";
        case IconState::closed:
            return "closed";
        case IconState::busy:
            return "busy";
        case IconState::open:
            return "open";
    }
    return "unknown";
}

View build_view(const Snapshot& snapshot, const std::vector<Site>& sites, std::string_view problem,
                const SourceView& sources) {
    View view;
    view.tooltip = "Pulsa";
    view.menu.push_back(entry({}, kAppTitle, false));
    if (!problem.empty()) {
        view.menu.push_back(entry({}, "Configuration error: " + one_line(problem), false));
    }
    for (const std::string& line : sources.problems) {
        view.menu.push_back(entry({}, one_line(line), false));
    }
    view.menu.push_back(separator());
    bool all_closed = !snapshot.sites.empty();
    for (const SiteView& site : snapshot.sites) {
        const auto state = summarize(site);
        const bool open = state == SwitchState::on;
        const auto definition = std::ranges::find(sites, site.name, &Site::name);
        const bool enabled = state != SwitchState::busy && definition != sites.end() &&
                             (!open || !definition->close.empty()) &&
                             std::ranges::find(sources.held_sites, site.name) == sources.held_sites.end();
        MenuItem item = entry((open ? "close:" : "open:") + site.name, site.name, enabled);
        item.switch_state = state;

        all_closed = all_closed && state == SwitchState::off;
        if (state == SwitchState::busy) {
            item.progress = progress(site.operation.value_or(Operation::check));
            view.icon = IconState::busy;
        } else if (open && view.icon != IconState::busy) {
            view.icon = IconState::open;
        }
        view.menu.push_back(std::move(item));
    }
    if (all_closed) {
        view.icon = IconState::closed;
    }
    if (!snapshot.sites.empty()) {
        view.menu.push_back(separator());
    }
    for (const std::string& source : sources.held) {
        view.menu.push_back(entry("accept:" + source, "Accept changes from " + source + "\u2026"));
    }
    view.menu.push_back(entry("settings", "Settings…"));
    view.menu.push_back(entry("about", "About…"));
    view.menu.push_back(entry("quit", "Quit"));
    return view;
}

std::optional<Action> parse_action(std::string_view id) {
    if (id == "quit") {
        return Action{Verb::quit, {}};
    }
    if (id == "settings") {
        return Action{Verb::settings, {}};
    }
    if (id == "about") {
        return Action{Verb::about, {}};
    }
    auto colon = id.find(':');
    if (colon == std::string_view::npos || colon + 1 == id.size()) {
        return std::nullopt;
    }
    std::string_view verb = id.substr(0, colon);
    std::string site{id.substr(colon + 1)};
    if (verb == "open") {
        return Action{Verb::open, std::move(site)};
    }
    if (verb == "close") {
        return Action{Verb::close, std::move(site)};
    }
    if (verb == "accept") {
        return Action{Verb::accept, std::move(site)};
    }
    return std::nullopt;
}

}  // namespace pulsa::tray
