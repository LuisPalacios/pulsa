#include "pulsa/store.hpp"

#include <algorithm>
#include <format>
#include <set>

#include "pulsa/files.hpp"
#include "pulsa/sources.hpp"

namespace pulsa {
namespace {

using std::chrono::milliseconds;

// A double-quoted YAML scalar. The loader reads every scalar as text, so quoting never changes a value.
std::string quote(std::string_view text) {
    std::string out = "\"";
    for (char c : text) {
        auto byte = static_cast<unsigned char>(c);
        if (c == '"' || c == '\\') {
            out += '\\';
            out += c;
        } else if (byte < 0x20 || byte == 0x7f) {
            out += std::format("\\x{:02x}", byte);
        } else {
            out += c;
        }
    }
    return out + "\"";
}

std::string hex(const std::vector<std::byte>& bytes) {
    std::string out;
    for (std::byte b : bytes) {
        out += std::format("{:02x}", static_cast<unsigned>(b));
    }
    return out;
}

SiteText to_text(const Site& site) {
    SiteText text;
    text.name = site.name;
    text.host = site.host;
    text.open.emplace();
    for (Step step : site.open) {
        text.open->push_back(to_string(step));
    }
    if (!site.close.empty()) {
        text.close.emplace();
        for (Step step : site.close) {
            text.close->push_back(to_string(step));
        }
    }
    // Only what differs from the built-in defaults: sites.yaml has no defaults section.
    if (site.delay.count() != 0) {
        text.delay = to_string(site.delay);
    }
    if (site.family == Family::ipv4) {
        text.family = "ipv4";
    } else if (site.family == Family::ipv6) {
        text.family = "ipv6";
    }
    text.source_address = site.source_address;
    if (site.payload != std::vector<std::byte>{std::byte{0}}) {
        text.payload = hex(site.payload);
    }
    if (site.open_for) {
        text.open_for = to_string(*site.open_for);
    }
    if (site.on_network_change == NetworkChange::knock) {
        text.on_network_change = "knock";
    }
    if (site.probe) {
        text.probe_port = std::to_string(site.probe->port);
        if (site.probe->timeout != Probe{}.timeout) {
            text.probe_timeout = to_string(site.probe->timeout);
        }
    }
    return text;
}

// One site as an item of the sites list, indented under "sites:".
std::string to_yaml(const SiteText& text) {
    std::string out;
    std::string lead = "  - ";
    auto scalar = [&](std::string_view key, const std::optional<std::string>& value) {
        if (value) {
            out += lead + std::string{key} + ": " + quote(*value) + "\n";
            lead = "    ";
        }
    };
    auto list = [&](std::string_view key, const std::optional<std::vector<std::string>>& values) {
        if (values) {
            out += lead + std::string{key} + ":";
            lead = "    ";
            if (values->empty()) {
                out += " []\n";
                return;
            }
            out += "\n";
            for (const std::string& value : *values) {
                out += "      - " + quote(value) + "\n";
            }
        }
    };
    scalar("name", text.name);
    scalar("host", text.host);
    list("open", text.open);
    list("close", text.close);
    scalar("delay", text.delay);
    scalar("family", text.family);
    scalar("source_address", text.source_address);
    scalar("payload", text.payload);
    scalar("open_for", text.open_for);
    scalar("on_network_change", text.on_network_change);
    if (text.probe_port || text.probe_timeout) {
        out += lead + "probe:\n      type: \"tcp\"\n";
        lead = "    ";
        if (text.probe_port) {
            out += "      port: " + quote(*text.probe_port) + "\n";
        }
        if (text.probe_timeout) {
            out += "      timeout: " + quote(*text.probe_timeout) + "\n";
        }
    }
    if (out.empty()) {
        out = "  - {}\n";
    }
    return out;
}

// "sites[0].open[1]: must be ..." becomes "open[1]: must be ...": a command builds one site.
std::string without_list_prefix(const ConfigError& error) {
    std::string key = error.key;
    if (key.starts_with("sites[0].")) {
        key = key.substr(9);
    }
    return key.empty() ? error.message : key + ": " + error.message;
}

struct Files {
    std::optional<std::string> hand_text;
    std::optional<std::string> sites_text;
    Config hand;
    Config sites;
};

std::expected<Files, std::string> read_files(const std::filesystem::path& folder) {
    Files files;
    auto hand = read_optional_file(folder / kHandFileName, kMaxFileBytes);
    if (!hand) {
        return std::unexpected(hand.error());
    }
    auto own = read_optional_file(folder / kSitesFileName, kMaxFileBytes);
    if (!own) {
        return std::unexpected(own.error());
    }
    files.hand_text = *hand;
    files.sites_text = *own;
    if (files.hand_text) {
        auto config = load_config(*files.hand_text, kHandFileName, Origin::local);
        if (!config) {
            return std::unexpected(to_string(config.error()));
        }
        files.hand = std::move(*config);
    }
    if (files.sites_text) {
        auto config = load_config(*files.sites_text, kSitesFileName, Origin::local);
        if (!config) {
            return std::unexpected(to_string(config.error()));
        }
        files.sites = std::move(*config);
    }
    for (const Source& source : files.sites.sources) {
        if (std::ranges::find(files.hand.sources, source.name, &Source::name) != files.hand.sources.end()) {
            return std::unexpected("the source " + source.name + " is in both " + kHandFileName + " and " +
                                   kSitesFileName + "; a name must be unique");
        }
    }
    for (const Site& site : files.sites.sites) {
        for (const Site& other : files.hand.sites) {
            if (site.name == other.name) {
                return std::unexpected("the site " + site.name + " is in both " + kHandFileName + " and " +
                                       kSitesFileName + "; a name must be unique");
            }
        }
    }
    return files;
}

bool has_site(const Config& config, std::string_view name) {
    return std::ranges::any_of(config.sites, [&](const Site& site) { return site.name == name; });
}

// Writes the new list after checking it as the loader would, unless sites.yaml changed meanwhile.
std::expected<void, std::string> write_sites(const std::filesystem::path& folder, const Files& before,
                                             const std::vector<Site>& sites, const std::vector<Source>& sources) {
    if (sites.size() > kMaxSites) {
        return std::unexpected("sites.yaml would hold more than " + std::to_string(kMaxSites) + " sites");
    }
    std::string text = emit_sites_file(sites, sources);
    auto check = load_config(text, kSitesFileName, Origin::local);
    if (!check) {
        return std::unexpected(to_string(check.error()));
    }
    if (check->sites != sites || check->sources != sources) {
        return std::unexpected(std::string{"the written file would not read back the same; nothing was written"});
    }
    if (auto ready = ensure_private_folder(folder); !ready) {
        return std::unexpected(ready.error());
    }
    auto now = read_optional_file(folder / kSitesFileName, kMaxFileBytes);
    if (!now) {
        return std::unexpected(now.error());
    }
    if (*now != before.sites_text) {
        return std::unexpected(std::string{kSitesFileName} + " changed while Pulsa was editing it; try again");
    }
    return write_private_file(folder / kSitesFileName, text);
}

std::expected<void, std::string> check_new_name(const Files& files, std::string_view name) {
    if (has_site(files.hand, name)) {
        return std::unexpected("a site named " + std::string{name} + " already exists in " + kHandFileName);
    }
    if (has_site(files.sites, name)) {
        return std::unexpected("a site named " + std::string{name} + " already exists in " + kSitesFileName);
    }
    return {};
}

std::expected<void, std::string> check_editable(const Files& files, std::string_view name) {
    if (has_site(files.hand, name)) {
        return std::unexpected("the site " + std::string{name} + " lives in " + kHandFileName +
                               ", which Pulsa never rewrites; edit it there");
    }
    if (!has_site(files.sites, name)) {
        return std::unexpected("no site is named " + std::string{name});
    }
    return {};
}

}  // namespace

std::string_view file_name(SiteOrigin origin) {
    switch (origin) {
        case SiteOrigin::hand: return kHandFileName;
        case SiteOrigin::application: return kSitesFileName;
        case SiteOrigin::source: return "a source";
    }
    return kHandFileName;
}

std::expected<LocalConfig, std::string> load_local(const std::filesystem::path& folder) {
    auto files = read_files(folder);
    if (!files) {
        return std::unexpected(files.error());
    }
    LocalConfig config;
    config.hand_file = files->hand_text.has_value();
    config.sites_file = files->sites_text.has_value();
    config.sources = files->hand.sources;
    for (const Source& source : files->sites.sources) {
        config.sources.push_back(source);
        config.own_sources.push_back(source.name);
    }
    for (const Site& site : files->hand.sites) {
        config.sites.push_back({site, SiteOrigin::hand, {}, false, false});
    }
    for (const Site& site : files->sites.sites) {
        config.sites.push_back({site, SiteOrigin::application, {}, false, false});
    }
    add_source_sites(folder, config);
    return config;
}

std::expected<Site, std::string> build_site(const SiteChange& change, const Site* base) {
    SiteText text = base ? to_text(*base) : SiteText{};
    const SiteText& set = change.set;
    auto apply = [](auto& field, const auto& value) {
        if (value) {
            field = value;
        }
    };
    apply(text.name, set.name);
    apply(text.host, set.host);
    apply(text.open, set.open);
    apply(text.close, set.close);
    apply(text.delay, set.delay);
    apply(text.family, set.family);
    apply(text.source_address, set.source_address);
    apply(text.payload, set.payload);
    apply(text.open_for, set.open_for);
    apply(text.on_network_change, set.on_network_change);
    apply(text.probe_port, set.probe_port);
    apply(text.probe_timeout, set.probe_timeout);
    if (change.no_close) {
        text.close.reset();
    }
    if (change.no_source_address) {
        text.source_address.reset();
    }
    if (change.no_open_for) {
        text.open_for.reset();
    }
    if (change.no_probe) {
        text.probe_port.reset();
        text.probe_timeout.reset();
    }
    auto config = load_config("version: 1\nsites:\n" + to_yaml(text), "site", Origin::local);
    if (!config) {
        return std::unexpected(without_list_prefix(config.error()));
    }
    if (config->sites.size() != 1) {
        return std::unexpected(std::string{"the change does not describe one site"});
    }
    return config->sites.front();
}

std::string emit_sites_file(const std::vector<Site>& sites, const std::vector<Source>& sources) {
    std::string out =
        "# Pulsa's own sites file. Pulsa rewrites it whole, so comments and layout are not kept:\n"
        "# keep hand-written sites in pulsa.yaml beside it.\n"
        "version: 1\n";
    if (!sources.empty()) {
        out += "sources:\n";
        for (const Source& source : sources) {
            out += "  - name: " + quote(source.name) + "\n";
            if (source.type == SourceType::file) {
                out += "    type: \"file\"\n    path: " + quote(source.path) + "\n";
                continue;
            }
            out += "    type: \"github\"\n";
            if (source.host != "github.com") {
                out += "    host: " + quote(source.host) + "\n";
            }
            out += "    account: " + quote(source.account) + "\n    repo: " + quote(source.repo) + "\n    path: " +
                   quote(source.path) + "\n    ref: " + quote(source.ref) + "\n";
        }
    }
    if (sites.empty()) {
        return out + "sites: []\n";
    }
    out += "sites:\n";
    for (const Site& site : sites) {
        out += to_yaml(to_text(site));
    }
    return out;
}

std::expected<void, std::string> add_site(const std::filesystem::path& folder, const Site& site) {
    auto files = read_files(folder);
    if (!files) {
        return std::unexpected(files.error());
    }
    if (auto free = check_new_name(*files, site.name); !free) {
        return free;
    }
    std::vector<Site> sites = files->sites.sites;
    sites.push_back(site);
    return write_sites(folder, *files, sites, files->sites.sources);
}

std::expected<void, std::string> replace_site(const std::filesystem::path& folder, std::string_view name,
                                              const Site& site) {
    auto files = read_files(folder);
    if (!files) {
        return std::unexpected(files.error());
    }
    if (auto editable = check_editable(*files, name); !editable) {
        return editable;
    }
    if (site.name != name) {
        if (auto free = check_new_name(*files, site.name); !free) {
            return free;
        }
    }
    std::vector<Site> sites = files->sites.sites;
    for (Site& existing : sites) {
        if (existing.name == name) {
            existing = site;
        }
    }
    return write_sites(folder, *files, sites, files->sites.sources);
}

std::expected<void, std::string> remove_site(const std::filesystem::path& folder, std::string_view name) {
    auto files = read_files(folder);
    if (!files) {
        return std::unexpected(files.error());
    }
    if (auto editable = check_editable(*files, name); !editable) {
        return editable;
    }
    std::vector<Site> sites = files->sites.sites;
    std::erase_if(sites, [&](const Site& site) { return site.name == name; });
    return write_sites(folder, *files, sites, files->sites.sources);
}

std::expected<void, std::string> add_source(const std::filesystem::path& folder, const Source& source) {
    auto files = read_files(folder);
    if (!files) {
        return std::unexpected(files.error());
    }
    for (const Config* config : {&files->hand, &files->sites}) {
        if (std::ranges::find(config->sources, source.name, &Source::name) != config->sources.end()) {
            return std::unexpected("a source named " + source.name + " already exists in " +
                                   (config == &files->hand ? kHandFileName : kSitesFileName));
        }
    }
    std::vector<Source> sources = files->sites.sources;
    sources.push_back(source);
    return write_sites(folder, *files, files->sites.sites, sources);
}

std::expected<void, std::string> replace_source(const std::filesystem::path& folder, std::string_view name,
                                                const Source& source) {
    auto files = read_files(folder);
    if (!files) {
        return std::unexpected(files.error());
    }
    if (std::ranges::find(files->hand.sources, name, &Source::name) != files->hand.sources.end()) {
        return std::unexpected("the source " + std::string{name} + " lives in " + kHandFileName +
                               ", which Pulsa never rewrites; change it there");
    }
    std::vector<Source> sources = files->sites.sources;
    auto found = std::ranges::find(sources, name, &Source::name);
    if (found == sources.end()) {
        return std::unexpected("no source is named " + std::string{name});
    }
    if (source.name != name) {
        for (const Config* config : {&files->hand, &files->sites}) {
            if (std::ranges::find(config->sources, source.name, &Source::name) != config->sources.end()) {
                return std::unexpected("a source named " + source.name + " already exists");
            }
        }
    }
    *found = source;
    return write_sites(folder, *files, files->sites.sites, sources);
}

std::expected<void, std::string> remove_source(const std::filesystem::path& folder, std::string_view name) {
    auto files = read_files(folder);
    if (!files) {
        return std::unexpected(files.error());
    }
    if (std::ranges::find(files->hand.sources, name, &Source::name) != files->hand.sources.end()) {
        return std::unexpected("the source " + std::string{name} + " lives in " + kHandFileName +
                               ", which Pulsa never rewrites; remove it there");
    }
    std::vector<Source> sources = files->sites.sources;
    if (std::erase_if(sources, [&](const Source& source) { return source.name == name; }) == 0) {
        return std::unexpected("no source is named " + std::string{name});
    }
    if (auto written = write_sites(folder, *files, files->sites.sites, sources); !written) {
        return written;
    }
    forget_source(folder, name);
    return {};
}

}  // namespace pulsa
