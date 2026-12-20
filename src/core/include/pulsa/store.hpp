// The local configuration and the operations that add, edit and remove a site (design, section 3.8).
//
// The configuration folder holds two files. pulsa.yaml is written by hand and Pulsa never rewrites it.
// sites.yaml is the application's own: Pulsa rewrites it whole, and it holds sites only. The sites of
// the sources that pulsa.yaml names come from the cache (pulsa/sources.hpp) and are read-only here.
#pragma once

#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "pulsa/config.hpp"

namespace pulsa {

inline constexpr const char* kHandFileName = "pulsa.yaml";
inline constexpr const char* kSitesFileName = "sites.yaml";

enum class SiteOrigin : std::uint8_t { hand, application, source };

std::string_view file_name(SiteOrigin origin);

struct LocalSite {
    Site site;
    SiteOrigin origin = SiteOrigin::hand;
    std::string source;  // for a source's site: the source's name
    bool held = false;   // a change to it waits to be accepted; it cannot be opened until then
    bool stale = false;  // the source's last refresh failed, so this is the cached copy
};

struct LocalConfig {
    std::vector<LocalSite> sites;
    std::vector<Source> sources;         // those of pulsa.yaml, then those of sites.yaml
    std::vector<std::string> own_sources;  // the names of the sources of sites.yaml, which Pulsa may remove
    std::vector<std::string> problems;  // a source that could not be read; the rest still loads
    bool hand_file = false;             // whether pulsa.yaml exists
    bool sites_file = false;            // whether sites.yaml exists
};

// Both files of the folder, either of which may be missing, then the sites of each source from the
// cache. A name must be unique across the two files; a source's site whose name is taken is left out,
// with a problem line.
std::expected<LocalConfig, std::string> load_local(const std::filesystem::path& folder);

// A site as the schema writes it, field by field, before the loader checks it.
struct SiteText {
    std::optional<std::string> name;
    std::optional<std::string> host;
    std::optional<std::vector<std::string>> open;
    std::optional<std::vector<std::string>> close;
    std::optional<std::string> delay;
    std::optional<std::string> family;
    std::optional<std::string> source_address;
    std::optional<std::string> payload;
    std::optional<std::string> open_for;
    std::optional<std::string> on_network_change;
    std::optional<std::string> probe_port;
    std::optional<std::string> probe_timeout;
};

// What a command changes: the fields it sets, and the optional ones it takes away.
struct SiteChange {
    SiteText set;
    bool no_close = false;
    bool no_source_address = false;
    bool no_open_for = false;
    bool no_probe = false;
};

// Builds a site from a change over a base (an empty one for a new site), and checks it with the
// loader's own rules, so a site made by a command and one read from a file cannot differ.
// An error names the key, as the loader does, and never repeats a value.
std::expected<Site, std::string> build_site(const SiteChange& change, const Site* base = nullptr);

// The text of sites.yaml for these sites.
std::string emit_sites_file(const std::vector<Site>& sites, const std::vector<Source>& sources = {});

// Each operation reads both files, checks the result as the loader would, and replaces sites.yaml
// whole. A site of pulsa.yaml is never changed. If sites.yaml changed meanwhile, nothing is written.
std::expected<void, std::string> add_site(const std::filesystem::path& folder, const Site& site);
std::expected<void, std::string> replace_site(const std::filesystem::path& folder, std::string_view name,
                                              const Site& site);
std::expected<void, std::string> remove_site(const std::filesystem::path& folder, std::string_view name);

// The same for a source: sites.yaml keeps the sources added from the application, pulsa.yaml the ones
// written by hand. A source's name must be unique across both files.
std::expected<void, std::string> add_source(const std::filesystem::path& folder, const Source& source);
std::expected<void, std::string> remove_source(const std::filesystem::path& folder, std::string_view name);
std::expected<void, std::string> replace_source(const std::filesystem::path& folder, std::string_view name,
                                                const Source& source);

}  // namespace pulsa
