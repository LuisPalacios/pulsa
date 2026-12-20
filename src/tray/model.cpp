// The tray's view of a snapshot, and the menu identifiers (design, section 4.2).
#include <algorithm>
#include <format>
#include <string>

#include "pulsa/tray.hpp"

namespace pulsa::tray {

namespace {

// What a person sees of one site, over every family it was tried on.
enum class Shown : std::uint8_t { unknown, closed, busy, open, sent, failed };

bool in_progress(State state) {
    return state == State::checking || state == State::knocking || state == State::verifying;
}

struct SiteSummary {
    Shown shown = Shown::unknown;
    const Status* status = nullptr;  // the status that decided it, when there is one
};

SiteSummary summarize(const SiteView& view) {
    const auto first = [&](State state) -> const Status* {
        auto found = std::ranges::find_if(view.statuses, [state](const Status& s) { return s.state() == state; });
        return found == view.statuses.end() ? nullptr : &*found;
    };
    if (view.busy || std::ranges::any_of(view.statuses, [](const Status& s) { return in_progress(s.state()); })) {
        return {Shown::busy, nullptr};
    }
    // A site is open only on a confirmation, which only an open status carries.
    if (const Status* open = first(State::open)) {
        return {Shown::open, open};
    }
    if (const Status* failed = first(State::failed)) {
        return {Shown::failed, failed};
    }
    if (const Status* sent = first(State::sent)) {
        return {Shown::sent, sent};
    }
    if (const Status* closed = first(State::closed)) {
        return {Shown::closed, closed};
    }
    return {Shown::unknown, nullptr};
}

std::string time_left(SystemTime until, SystemTime now) {
    using namespace std::chrono;
    auto left = duration_cast<seconds>(until - now).count();
    if (left <= 0) {
        return "estimate ran out";
    }
    if (left >= 90 * 60) {
        return std::format("about {} h left", (left + 1800) / 3600);
    }
    if (left >= 60) {
        return std::format("about {} min left", (left + 59) / 60);
    }
    return "less than a minute left";
}

std::string detail(const SiteSummary& summary, SystemTime now) {
    switch (summary.shown) {
        case Shown::busy:
            return "working\u2026";
        case Shown::open:
            if (summary.status && summary.status->estimated_until()) {
                return "open, " + time_left(*summary.status->estimated_until(), now);
            }
            return "open";
        case Shown::failed:
            return "failed: " + std::string{to_string(summary.status->failure())};
        case Shown::sent:
            return "sent, not confirmed";
        case Shown::closed:
            return "closed";
        case Shown::unknown:
            break;
    }
    return "unknown";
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

View build_view(const Snapshot& snapshot, const std::vector<Site>& sites, std::string_view problem, SystemTime now,
                const SourceView& sources) {
    View view;
    int open = 0;
    int closed = 0;
    int unknown = 0;
    int busy = 0;
    std::vector<MenuItem> site_items;
    for (const SiteView& site : snapshot.sites) {
        SiteSummary summary = summarize(site);
        switch (summary.shown) {
            case Shown::open:
                ++open;
                break;
            case Shown::closed:
                ++closed;
                break;
            case Shown::busy:
                ++busy;
                break;
            default:
                ++unknown;
                break;
        }
        MenuItem item;
        item.label = site.name;
        item.detail = detail(summary, now);
        auto note = std::ranges::find(sources.sites, site.name, &SiteNote::name);
        const bool held = note != sources.sites.end() && note->held;
        if (note != sources.sites.end()) {
            if (held) {
                item.detail = "changed upstream";
            } else if (note->stale) {
                item.detail += ", cached";
            }
        }
        if (held) {
            item.children.push_back(entry({}, "Changed in " + note->source + ": accept it first", false));
            item.children.push_back(entry("check:" + site.name, "Check now"));
        } else if (summary.shown == Shown::busy) {
            item.children.push_back(entry({}, "Working\u2026", false));
        } else if (summary.shown == Shown::open) {
            auto definition = std::ranges::find(sites, site.name, &Site::name);
            if (definition != sites.end() && !definition->close.empty()) {
                item.children.push_back(entry("close:" + site.name, "Close"));
            }
            item.children.push_back(entry("again:" + site.name, "Knock again"));
            item.children.push_back(entry("check:" + site.name, "Check now"));
        } else {
            item.children.push_back(entry("open:" + site.name, "Open"));
            item.children.push_back(entry("check:" + site.name, "Check now"));
        }
        site_items.push_back(std::move(item));
    }

    if (busy > 0) {
        view.icon = IconState::busy;
    } else if (open > 0) {
        view.icon = IconState::open;
    } else if (!snapshot.sites.empty() && closed == static_cast<int>(snapshot.sites.size())) {
        view.icon = IconState::closed;
    } else {
        view.icon = IconState::unknown;
    }

    std::string summary = snapshot.sites.empty()
                              ? std::string{"Pulsa: no sites"}
                              : std::format("Pulsa: {} open, {} closed, {} unknown", open, closed, unknown);
    if (busy > 0) {
        summary += std::format(", {} working", busy);
    }
    view.tooltip = problem.empty() ? summary : summary + " (configuration error)";
    if (!sources.held.empty()) {
        view.tooltip += " (a source changed)";
    }

    view.menu.push_back(entry({}, summary, false));
    if (!problem.empty()) {
        view.menu.push_back(entry({}, "Configuration error: " + one_line(problem), false));
    }
    for (const std::string& line : sources.problems) {
        view.menu.push_back(entry({}, one_line(line), false));
    }
    view.menu.push_back(separator());
    if (!site_items.empty()) {
        std::ranges::move(site_items, std::back_inserter(view.menu));
        view.menu.push_back(separator());
    }
    for (const std::string& source : sources.held) {
        view.menu.push_back(entry("accept:" + source, "Accept changes from " + source + "\u2026"));
    }
    view.menu.push_back(entry("settings", "Settings…"));
    view.menu.push_back(entry("reload", "Reload configuration"));
    view.menu.push_back(entry("quit", "Quit"));
    return view;
}

std::optional<Action> parse_action(std::string_view id) {
    if (id == "reload") {
        return Action{Verb::reload, {}};
    }
    if (id == "quit") {
        return Action{Verb::quit, {}};
    }
    if (id == "settings") {
        return Action{Verb::settings, {}};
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
    if (verb == "again") {
        return Action{Verb::again, std::move(site)};
    }
    if (verb == "close") {
        return Action{Verb::close, std::move(site)};
    }
    if (verb == "check") {
        return Action{Verb::check, std::move(site)};
    }
    if (verb == "accept") {
        return Action{Verb::accept, std::move(site)};
    }
    return std::nullopt;
}

}  // namespace pulsa::tray
