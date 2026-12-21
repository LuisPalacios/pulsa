// The settings window's shared part (design, section 3.8): the list, the form and the editor.
#include "pulsa/settings.hpp"

#include "pulsa/sources.hpp"

#include <algorithm>
#include <utility>

namespace pulsa::settings {

namespace {

std::string join_steps(const std::vector<Step>& steps) {
    std::string out;
    for (Step step : steps) {
        if (!out.empty()) {
            out += ' ';
        }
        out += to_string(step);
    }
    return out;
}

std::string trim(std::string_view text) {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) {
        text.remove_prefix(1);
    }
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) {
        text.remove_suffix(1);
    }
    return std::string{text};
}

// The loader names the key first ("open[1]: ...", "probe.port: ..."); the field follows from it.
Field field_of(std::string_view message) {
    const std::pair<std::string_view, Field> keys[] = {
        {"name", Field::name}, {"host", Field::host},   {"open", Field::open},
        {"close", Field::close}, {"probe", Field::probe},
    };
    for (const auto& [key, field] : keys) {
        if (message.starts_with(key) && message.size() > key.size() &&
            (message[key.size()] == ':' || message[key.size()] == '[' || message[key.size()] == '.')) {
            return field;
        }
    }
    if (message.find("site named") != std::string_view::npos) {
        return Field::name;
    }
    return Field::none;
}

// "open[1]: must be ..." reads as "Open sequence, step 2: must be ...", in the words of the form.
std::string in_form_words(std::string_view message) {
    const std::pair<std::string_view, std::string_view> keys[] = {
        {"name", "Name"},   {"host", "Host"},   {"open", "Open sequence"},
        {"close", "Close sequence"}, {"probe.port", "Probe port"}, {"probe", "Probe"},
    };
    std::string text;
    for (const auto& [key, label] : keys) {
        if (!message.starts_with(key) || message.size() <= key.size()) {
            continue;
        }
        std::string_view rest = message.substr(key.size());
        if (rest.front() == '[') {
            const std::size_t end = rest.find(']');
            int step = 0;
            for (char c : rest.substr(1, end == std::string_view::npos ? 0 : end - 1)) {
                step = step * 10 + (c - '0');
            }
            text = std::string{label} + ", step " + std::to_string(step + 1);
            rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        } else if (rest.front() == ':') {
            text = label;
        } else {
            continue;
        }
        text += rest;
        break;
    }
    if (text.empty()) {
        text = message;
        if (!text.empty() && text.front() >= 'a' && text.front() <= 'z') {
            text.front() = static_cast<char>(text.front() - 'a' + 'A');
        }
    }
    if (!text.empty() && text.back() != '.') {
        text += '.';
    }
    return text;
}

}  // namespace

std::string entry_label(const Entry& entry) {
    if (entry.origin == SiteOrigin::hand) {
        return entry.name + " (" + std::string{file_name(entry.origin)} + ")";
    }
    if (entry.origin == SiteOrigin::source) {
        return entry.name + " (source " + entry.source + ")";
    }
    return entry.name;
}

std::vector<std::string> split_sequence(std::string_view text) {
    std::vector<std::string> steps;
    std::string current;
    for (char c : text) {
        if (c == ' ' || c == ',' || c == '\t') {
            if (!current.empty()) {
                steps.push_back(std::move(current));
                current.clear();
            }
        } else {
            current += c;
        }
    }
    if (!current.empty()) {
        steps.push_back(std::move(current));
    }
    return steps;
}

Editor::Editor(std::filesystem::path folder) : folder_(std::move(folder)) {}

std::optional<std::string> Editor::load() {
    auto local = load_local(folder_);
    if (!local) {
        return local.error();
    }
    entries_.clear();
    sites_.clear();
    sources_.clear();
    for (const Source& source : local->sources) {
        SourceEntry entry;
        entry.name = source.name;
        entry.own = std::ranges::find(local->own_sources, source.name) != local->own_sources.end();
        if (source.type == SourceType::file) {
            entry.link = source.path;
            entry.status = "A file beside the configuration.";
        } else {
            entry.account = source.account;
            entry.link = github_link(source);
            const auto sites = std::ranges::count(local->sites, source.name, &LocalSite::source);
            auto state = source_state(folder_, source.name);
            if (!state) {
                entry.status = "Its saved copy cannot be read: " + state.error();
            } else if (!state->error.empty()) {
                entry.status = (state->cached ? "Showing the saved copy. " : std::string{}) + state->error;
            } else if (!state->cached) {
                entry.status = "Not read yet.";
            } else {
                entry.status = "Read " + std::to_string(sites) + (sites == 1 ? " site" : " sites") + " on " +
                               state->fetched + ".";
            }
            if (state && !state->held.empty()) {
                entry.status += " A change waits: accept it from the tray menu.";
            }
        }
        sources_.push_back(std::move(entry));
    }
    for (LocalSite& site : local->sites) {
        entries_.push_back({site.site.name, site.origin, site.source});
        sites_.push_back(std::move(site.site));
    }
    state_keys_ = site_state_keys(sites_);
    refresh_states();
    return std::nullopt;
}

bool Editor::refresh_states() {
    auto states = read_site_states(folder_, state_keys_);
    if (states == states_) {
        return false;
    }
    states_ = std::move(states);
    return true;
}

SiteState Editor::state(std::size_t index) const {
    return index < states_.size() ? states_[index] : SiteState::unknown;
}

std::optional<std::size_t> Editor::source_index(std::string_view name) const {
    auto found = std::ranges::find(sources_, name, &SourceEntry::name);
    if (found == sources_.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(found - sources_.begin());
}

std::expected<void, std::string> Editor::remove_source_at(std::size_t index) {
    if (index >= sources_.size()) {
        return std::unexpected(std::string{"That source is no longer in the list."});
    }
    if (!sources_[index].own) {
        return std::unexpected("The source " + sources_[index].name + " is written by hand in " +
                               std::string{kHandFileName} + ". Remove it there.");
    }
    if (auto removed = remove_source(folder_, sources_[index].name); !removed) {
        return std::unexpected(removed.error());
    }
    if (auto problem = load()) {
        return std::unexpected(*problem);
    }
    return {};
}

std::string source_label(const SourceEntry& entry) {
    if (!entry.own) {
        return entry.name + " (" + std::string{kHandFileName} + ")";
    }
    return entry.account.empty() ? entry.name : entry.name + " (as " + entry.account + ")";
}

SourceCheck check_source(const std::filesystem::path& folder, std::string_view replacing, std::string_view account,
                         std::string_view link, Fetcher& fetcher) {
    const std::string who = trim(account);
    auto saved = save_github_source(folder, replacing, who, trim(link), {}, fetcher);
    if (!saved) {
        return {false, {}, saved.error()};
    }
    const std::string& path = saved->source.path;
    const std::string file = path.substr(path.rfind('/') == std::string::npos ? 0 : path.rfind('/') + 1);
    return {true, saved->source.name,
            "Connected as " + saved->source.account + ": " + std::to_string(saved->sites) +
                (saved->sites == 1 ? " site" : " sites") + " from " + file + "."};
}

std::optional<std::size_t> Editor::index_of(std::string_view name) const {
    auto found = std::ranges::find(entries_, name, &Entry::name);
    if (found == entries_.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(found - entries_.begin());
}

Form Editor::form(std::optional<std::size_t> index) const {
    if (!index || *index >= sites_.size()) {
        return {};
    }
    const Site& site = sites_[*index];
    Form out{site.name, site.host, join_steps(site.open), join_steps(site.close), {}};
    if (site.probe) {
        out.probe = std::to_string(site.probe->port);
    }
    return out;
}

bool Editor::editable(std::optional<std::size_t> index) const {
    return !index || (*index < entries_.size() && entries_[*index].origin == SiteOrigin::application);
}

std::string Editor::note(std::optional<std::size_t> index) const {
    if (editable(index)) {
        return {};
    }
    if (entries_[*index].origin == SiteOrigin::source) {
        return "This site comes from the source " + entries_[*index].source + ". Edit it in the original file.";
    }
    return "This site is written by hand in " + std::string{kHandFileName} +
           ", which Pulsa never changes. Edit that file to change it.";
}

std::expected<std::string, Refusal> Editor::save(std::optional<std::size_t> index, const Form& form) {
    if (index && *index >= sites_.size()) {
        return std::unexpected(Refusal{Field::none, "That site is no longer in the list."});
    }
    if (!editable(index)) {
        return std::unexpected(Refusal{Field::none, note(index)});
    }
    SiteChange change;
    change.set.name = trim(form.name);
    change.set.host = trim(form.host);
    change.set.open = split_sequence(form.open);
    std::vector<std::string> close = split_sequence(form.close);
    if (close.empty()) {
        change.no_close = true;
    } else {
        change.set.close = std::move(close);
    }
    std::string probe = trim(form.probe);
    if (probe.empty()) {
        change.no_probe = true;
    } else {
        change.set.probe_port = std::move(probe);
    }
    const Site* base = index ? &sites_[*index] : nullptr;
    auto site = build_site(change, base);
    if (!site) {
        return std::unexpected(Refusal{field_of(site.error()), in_form_words(site.error())});
    }
    auto written = index ? replace_site(folder_, entries_[*index].name, *site) : add_site(folder_, *site);
    if (!written) {
        return std::unexpected(Refusal{field_of(written.error()), in_form_words(written.error())});
    }
    if (auto problem = load()) {
        return std::unexpected(Refusal{Field::none, in_form_words(*problem)});
    }
    return site->name;
}

std::expected<void, std::string> Editor::remove(std::size_t index) {
    if (index >= entries_.size()) {
        return std::unexpected(std::string{"That site is no longer in the list."});
    }
    if (!editable(index)) {
        return std::unexpected(note(index));
    }
    auto removed = remove_site(folder_, entries_[index].name);
    if (!removed) {
        return std::unexpected(in_form_words(removed.error()));
    }
    if (auto problem = load()) {
        return std::unexpected(in_form_words(*problem));
    }
    return {};
}

}  // namespace pulsa::settings
