// The sources of pulsa.yaml and their cache (design, sections 2.4 and 3.6).
//
// - A GitHub source is read through a Fetcher and kept in <folder>/cache, in files only the user can
//   read: the accepted copy, its blob sha, and a pending copy while a change waits.
// - Adding a source to pulsa.yaml trusts it: its first copy, and sites it adds later, are taken as they
//   come. A refresh that changes the host, a sequence or the probe of a site already known is held,
//   whole, until the person accepts it; until then the accepted copy stays in use.
// - Loading never fetches: it reads the cache, so Pulsa works offline and a failed refresh never empties
//   the menu.
// - A file source is a local file, read where it is, never cached.
#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "pulsa/config.hpp"
#include "pulsa/gh.hpp"
#include "pulsa/store.hpp"

namespace pulsa {

inline constexpr const char* kCacheFolderName = "cache";

// A site whose definition changed in the pending copy, and the names of the fields that changed.
struct HeldSite {
    std::string name;
    std::vector<std::string> fields;  // "host", "open", "close", "probe"; never a value

    friend bool operator==(const HeldSite&, const HeldSite&) = default;
};

enum class RefreshOutcome : std::uint8_t { fetched, unchanged, held, failed, local };

std::string_view to_string(RefreshOutcome outcome);

struct RefreshReport {
    std::string source;
    RefreshOutcome outcome = RefreshOutcome::failed;
    std::string message;          // for failed: what went wrong and what to do, in plain words
    std::optional<FetchFailure> failure;  // for failed, when gh or the file said why
    std::vector<HeldSite> held;   // for held
};

// What the cache knows of a source.
struct SourceState {
    bool cached = false;       // an accepted copy exists
    std::string sha;           // of the accepted copy
    std::string fetched;       // when it was last read, UTC
    std::string error;         // the last refresh's failure, in plain words; empty when it worked
    std::optional<FetchFailure> failure;  // its kind, when known
    std::vector<HeldSite> held;
};

// Reads each GitHub source of the folder's pulsa.yaml, or the one named, and updates the cache.
// An error means pulsa.yaml itself could not be read, or no source has that name.
std::expected<std::vector<RefreshReport>, std::string> refresh_sources(const std::filesystem::path& folder,
                                                                      Fetcher& fetcher, std::string_view only = {});

std::expected<SourceState, std::string> source_state(const std::filesystem::path& folder, std::string_view name);

// Makes the pending copy the accepted one. An error when nothing waits.
std::expected<std::vector<HeldSite>, std::string> accept_source(const std::filesystem::path& folder,
                                                                std::string_view name);

// Adds the sites of config.sources to config.sites: a GitHub source's from its accepted copy in the
// cache, a file source's from its file. What cannot be read becomes a line of config.problems.
void add_source_sites(const std::filesystem::path& folder, LocalConfig& config);

// The sites whose host, sequences or probe differ between two copies.
std::vector<HeldSite> held_changes(const Config& accepted, const Config& incoming);

// Removes what the cache keeps of a source.
void forget_source(const std::filesystem::path& folder, std::string_view name);

// What a link to a file on GitHub names: https://<host>/<owner>/<repo>/blob/<ref>/<path>. A branch
// may hold slashes, so a link can be read more than one way: each reading is a candidate, the shortest
// ref first.
struct GithubLink {
    std::string host;
    std::string repo;  // owner/name
    std::string ref;
    std::string path;

    friend bool operator==(const GithubLink&, const GithubLink&) = default;
};
std::expected<std::vector<GithubLink>, std::string> parse_github_link(std::string_view url);

// The name a source gets when none is given: the file's name up to its first dot.
std::string default_source_name(const GithubLink& link);

// The link GitHub shows for a source's file, as a person would paste it.
std::string github_link(const Source& source);

// Adds a GitHub source to sites.yaml from an account and a link, or, with replacing, changes the
// account and the link of a source of sites.yaml. It first reads the file as that account, trying each
// reading of the link until one is found, so a wrong link or an account without access changes
// nothing and the refusal says why in plain words. Then it writes the source and fills the cache with
// what it read: a source I add or change myself is trusted, as a new one is.
struct SavedSource {
    Source source;
    std::size_t sites = 0;  // how many sites the file holds
};
std::expected<SavedSource, std::string> save_github_source(const std::filesystem::path& folder,
                                                           std::string_view replacing, std::string_view account,
                                                           std::string_view url, std::string_view name,
                                                           Fetcher& fetcher);

}  // namespace pulsa
