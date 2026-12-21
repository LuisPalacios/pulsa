// pulsa-settings-model: the part of the settings window every system shares, with no UI code
// (design, sections 3.8 and 4.2). A backend shows the list and the form and calls the editor; the
// editor checks a site with the loader's own rules through the core, and writes sites.yaml.
#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "pulsa/gh.hpp"
#include "pulsa/site_state.hpp"
#include "pulsa/store.hpp"

namespace pulsa::settings {

using pulsa::SiteState;

// The form as text, as the window shows it. A sequence is steps such as "7000/udp", with spaces or
// commas between them; close and probe may be empty.
struct Form {
    std::string name;
    std::string host;
    std::string open;
    std::string close;
    std::string probe;  // a TCP port, or empty for no probe

    friend bool operator==(const Form&, const Form&) = default;
};

// The field a refusal points at, so the window can put the focus there.
enum class Field : std::uint8_t { none, name, host, open, close, probe };

struct Refusal {
    Field field = Field::none;
    std::string message;  // names the field and the step, never a value
};

struct Entry {
    std::string name;
    SiteOrigin origin = SiteOrigin::application;
    std::string source;  // the source that brings it, for a source's site

    friend bool operator==(const Entry&, const Entry&) = default;
};

// The line of the list: the name, and where the site lives when the window cannot change it.
std::string entry_label(const Entry& entry);

// A source of the folder, as the Sources section shows it.
struct SourceEntry {
    std::string name;
    std::string account;   // the gh account that reads it; empty for a file source
    std::string link;      // the link to the file on GitHub, or the path of a file source
    bool own = false;      // in sites.yaml: the window may change or remove it
    std::string status;    // in plain words: read, not read yet, or why the last reading failed

    friend bool operator==(const SourceEntry&, const SourceEntry&) = default;
};

// The line of the Sources list: the name, and the account or the file that holds it.
std::string source_label(const SourceEntry& entry);

// Saves a GitHub source from an account and a link, after reading the file through the fetcher:
// replacing names the source being changed, or is empty for a new one. It runs gh, so a window calls
// it off its UI thread; it touches no Editor. The message says, in plain words, what happened.
struct SourceCheck {
    bool ok = false;
    std::string name;     // the saved source, when ok
    std::string message;  // "Connected as <account>: 3 sites from team.yaml." or why not
};
SourceCheck check_source(const std::filesystem::path& folder, std::string_view replacing, std::string_view account,
                         std::string_view link, Fetcher& fetcher);

// The steps of a sequence field, split on spaces and commas.
std::vector<std::string> split_sequence(std::string_view text);

class Editor {
public:
    explicit Editor(std::filesystem::path folder);

    // Reads the folder again. On an error it keeps the list it had and returns the message.
    std::optional<std::string> load();

    const std::vector<Entry>& entries() const { return entries_; }
    std::optional<std::size_t> index_of(std::string_view name) const;

    // Poll only the tray's indicators, without replacing an unfinished edit.
    bool refresh_states();
    SiteState state(std::size_t index) const;

    // The form of a site of the list, or an empty one for a new site.
    Form form(std::optional<std::size_t> index) const;

    // Whether the window may change the site: a site of pulsa.yaml is read-only.
    bool editable(std::optional<std::size_t> index) const;

    // What the status line says when a site is chosen: empty for one the window can change.
    std::string note(std::optional<std::size_t> index) const;

    // Saves the form as a new site (no index) or over a site of the list, then reads the folder again.
    // Fields the form does not show, such as the delay, keep their values. Returns the saved name.
    std::expected<std::string, Refusal> save(std::optional<std::size_t> index, const Form& form);

    std::expected<void, std::string> remove(std::size_t index);

    // The sources, read by load().
    const std::vector<SourceEntry>& sources() const { return sources_; }
    std::optional<std::size_t> source_index(std::string_view name) const;
    const std::filesystem::path& folder() const { return folder_; }

    // Removes a source of sites.yaml with what the cache keeps of it, then reads the folder again.
    std::expected<void, std::string> remove_source_at(std::size_t index);

private:
    std::filesystem::path folder_;
    std::vector<Entry> entries_;
    std::vector<Site> sites_;
    std::vector<std::uint64_t> state_keys_;
    std::vector<SiteState> states_;
    std::vector<SourceEntry> sources_;
};

}  // namespace pulsa::settings
