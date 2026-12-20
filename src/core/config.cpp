#include "pulsa/config.hpp"

#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <fstream>
#include <limits>
#include <set>
#include <system_error>
#include <utility>

#include "yaml_scan.hpp"

namespace pulsa {
namespace {

using std::chrono::milliseconds;

// Thrown inside the reader and turned into the loader's error at its boundary.
struct Refusal {
    ConfigError error;
};

bool is_digit(char c) { return c >= '0' && c <= '9'; }

bool is_hex(char c) { return is_digit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }

int hex_value(char c) {
    if (is_digit(c)) {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    return c - 'A' + 10;
}

// Digits only: no sign, no space, no leading "+", and no overflow.
std::optional<std::uint64_t> parse_unsigned(std::string_view text) {
    if (text.empty() || !std::ranges::all_of(text, is_digit)) {
        return std::nullopt;
    }
    std::uint64_t value = 0;
    auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

class Reader {
public:
    Reader(std::string file, Origin origin) : file_(std::move(file)), origin_(origin) {}

    Config read(const YAML::Node& root) {
        if (!root.IsMap()) {
            refuse(root, "", "the file must be a map of keys, starting with version");
        }
        Config config;
        config.version = read_version(root);
        check_keys(root, "", {"version", "sources", "defaults", "sites"});

        if (const YAML::Node sources = root["sources"]) {
            if (origin_ == Origin::remote) {
                refuse_key(root, "sources", "sources", "a remote file cannot name sources");
            }
            config.sources = read_sources(sources);
        }
        if (const YAML::Node defaults = root["defaults"]) {
            read_defaults(defaults);
        }
        if (const YAML::Node sites = root["sites"]) {
            config.sites = read_sites(sites);
        }
        return config;
    }

private:
    struct Defaults {
        milliseconds delay{0};
        Family family = Family::automatic;
        std::vector<std::byte> payload{std::byte{0}};
        NetworkChange on_network_change = NetworkChange::probe;
    };

    [[noreturn]] void refuse_at(const YAML::Mark& mark, std::string key, std::string message) const {
        int line = mark.is_null() ? 0 : mark.line + 1;
        int column = mark.is_null() ? 0 : mark.column + 1;
        throw Refusal{ConfigError{file_, line, column, std::move(key), std::move(message)}};
    }

    [[noreturn]] void refuse(const YAML::Node& node, std::string key, std::string message) const {
        refuse_at(node.Mark(), std::move(key), std::move(message));
    }

    // Points at the key itself rather than at its value.
    [[noreturn]] void refuse_key(const YAML::Node& map, std::string_view name, std::string key,
                                 std::string message) const {
        for (auto it = map.begin(); it != map.end(); ++it) {
            if (it->first.Scalar() == name) {
                refuse_at(it->first.Mark(), std::move(key), std::move(message));
            }
        }
        refuse(map, std::move(key), std::move(message));
    }

    static std::string join(std::string_view path, std::string_view key) {
        return path.empty() ? std::string{key} : std::string{path} + "." + std::string{key};
    }

    static std::string index(std::string_view path, std::size_t i) {
        return std::string{path} + "[" + std::to_string(i) + "]";
    }

    // Unknown keys are errors; keys that start with "x-" are the one tolerated exception.
    void check_keys(const YAML::Node& map, std::string_view path, std::initializer_list<std::string_view> allowed) const {
        for (auto it = map.begin(); it != map.end(); ++it) {
            const std::string& key = it->first.Scalar();
            if (key.starts_with("x-")) {
                continue;
            }
            if (std::ranges::find(allowed, std::string_view{key}) == allowed.end()) {
                refuse_at(it->first.Mark(), join(path, key), "unknown key");
            }
        }
    }

    std::string scalar(const YAML::Node& node, const std::string& key) const {
        if (node.IsNull()) {
            refuse(node, key, "has no value");
        }
        if (!node.IsScalar()) {
            refuse(node, key, "must be a single value");
        }
        return node.Scalar();
    }

    const YAML::Node& map(const YAML::Node& node, const std::string& key) const {
        if (!node.IsMap()) {
            refuse(node, key, "must be a map of keys");
        }
        return node;
    }

    const YAML::Node& sequence(const YAML::Node& node, const std::string& key) const {
        if (!node.IsSequence()) {
            refuse(node, key, "must be a list");
        }
        return node;
    }

    int read_version(const YAML::Node& root) const {
        const YAML::Node node = root["version"];
        if (!node) {
            refuse(root, "version", "is required, and comes first");
        }
        auto value = parse_unsigned(scalar(node, "version"));
        if (!value || *value == 0) {
            refuse(node, "version", "must be a whole number from 1");
        }
        if (*value > 1) {
            refuse(node, "version",
                   "the file is written for version " + std::to_string(*value) +
                       " of the format, and this Pulsa reads version 1");
        }
        return 1;
    }

    std::string read_name(const YAML::Node& node, const std::string& key) const {
        std::string name = scalar(node, key);
        if (!is_valid_name(name)) {
            refuse(node, key, "must be 1 to 64 letters, digits, dots, hyphens or underscores");
        }
        return name;
    }

    milliseconds read_duration(const YAML::Node& node, const std::string& key, milliseconds min, milliseconds max) const {
        auto value = parse_duration(scalar(node, key));
        if (!value) {
            refuse(node, key, "must be a whole number with a unit: ms, s, m or h");
        }
        if (*value < min || *value > max) {
            refuse(node, key, "must be between " + to_string(min) + " and " + to_string(max));
        }
        return *value;
    }

    Family read_family(const YAML::Node& node, const std::string& key) const {
        std::string text = scalar(node, key);
        if (text == "auto") {
            return Family::automatic;
        }
        if (text == "ipv4") {
            return Family::ipv4;
        }
        if (text == "ipv6") {
            return Family::ipv6;
        }
        refuse(node, key, "must be auto, ipv4 or ipv6");
    }

    NetworkChange read_network_change(const YAML::Node& node, const std::string& key) const {
        if (origin_ == Origin::remote) {
            refuse(node, key, "a remote file cannot set on_network_change");
        }
        std::string text = scalar(node, key);
        if (text == "probe") {
            return NetworkChange::probe;
        }
        if (text == "knock") {
            return NetworkChange::knock;
        }
        refuse(node, key, "must be probe or knock");
    }

    std::vector<std::byte> read_payload(const YAML::Node& node, const std::string& key) const {
        std::string text = node.IsNull() ? std::string{} : scalar(node, key);
        if (text.size() % 2 != 0 || !std::ranges::all_of(text, is_hex)) {
            refuse(node, key, "must be hexadecimal, two digits per byte");
        }
        if (text.size() / 2 > kMaxPayloadBytes) {
            refuse(node, key, "must be at most " + std::to_string(kMaxPayloadBytes) + " bytes");
        }
        std::vector<std::byte> bytes;
        bytes.reserve(text.size() / 2);
        for (std::size_t i = 0; i < text.size(); i += 2) {
            bytes.push_back(static_cast<std::byte>(hex_value(text[i]) * 16 + hex_value(text[i + 1])));
        }
        return bytes;
    }

    std::vector<Step> read_steps(const YAML::Node& node, const std::string& key) const {
        sequence(node, key);
        if (node.size() == 0 || node.size() > kMaxSteps) {
            refuse(node, key, "must hold 1 to " + std::to_string(kMaxSteps) + " steps");
        }
        std::vector<Step> steps;
        for (std::size_t i = 0; i < node.size(); ++i) {
            const YAML::Node item = node[i];
            auto step = parse_step(scalar(item, index(key, i)));
            if (!step) {
                refuse(item, index(key, i), "must be a port and a protocol, such as 7000/udp or 7000/tcp");
            }
            steps.push_back(*step);
        }
        return steps;
    }

    Probe read_probe(const YAML::Node& node, const std::string& key) const {
        map(node, key);
        check_keys(node, key, {"type", "port", "timeout"});
        const YAML::Node type = node["type"];
        if (!type) {
            refuse(node, join(key, "type"), "is required; version 1 knows tcp");
        }
        if (scalar(type, join(key, "type")) != "tcp") {
            refuse(type, join(key, "type"), "must be tcp");
        }
        const YAML::Node port = node["port"];
        if (!port) {
            refuse(node, join(key, "port"), "is required");
        }
        Probe probe;
        auto value = parse_port(scalar(port, join(key, "port")));
        if (!value) {
            refuse(port, join(key, "port"), "must be a port from 1 to 65535");
        }
        probe.port = *value;
        if (const YAML::Node timeout = node["timeout"]) {
            probe.timeout = read_duration(timeout, join(key, "timeout"), kMinProbeTimeout, kMaxProbeTimeout);
        }
        return probe;
    }

    void read_defaults(const YAML::Node& node) {
        map(node, "defaults");
        check_keys(node, "defaults", {"delay", "family", "payload", "on_network_change"});
        if (const YAML::Node delay = node["delay"]) {
            defaults_.delay = read_duration(delay, "defaults.delay", milliseconds{0}, kMaxDelay);
        }
        if (const YAML::Node family = node["family"]) {
            defaults_.family = read_family(family, "defaults.family");
        }
        if (const YAML::Node payload = node["payload"]) {
            defaults_.payload = read_payload(payload, "defaults.payload");
        }
        if (const YAML::Node change = node["on_network_change"]) {
            defaults_.on_network_change = read_network_change(change, "defaults.on_network_change");
        }
    }

    std::vector<Site> read_sites(const YAML::Node& node) const {
        sequence(node, "sites");
        if (node.size() > kMaxSites) {
            refuse(node, "sites", "must hold at most " + std::to_string(kMaxSites) + " sites");
        }
        std::vector<Site> sites;
        std::set<std::string> names;
        for (std::size_t i = 0; i < node.size(); ++i) {
            Site site = read_site(node[i], index("sites", i));
            if (!names.insert(site.name).second) {
                refuse(node[i]["name"], index("sites", i) + ".name", "another site already has this name");
            }
            sites.push_back(std::move(site));
        }
        return sites;
    }

    Site read_site(const YAML::Node& node, const std::string& key) const {
        map(node, key);
        check_keys(node, key,
                   {"name", "host", "mode", "open", "close", "delay", "family", "source_address", "payload",
                    "open_for", "on_network_change", "probe"});
        Site site;
        site.delay = defaults_.delay;
        site.family = defaults_.family;
        site.payload = defaults_.payload;
        site.on_network_change = defaults_.on_network_change;

        const YAML::Node name = node["name"];
        if (!name) {
            refuse(node, join(key, "name"), "is required");
        }
        site.name = read_name(name, join(key, "name"));

        const YAML::Node host = node["host"];
        if (!host) {
            refuse(node, join(key, "host"), "is required");
        }
        site.host = scalar(host, join(key, "host"));
        if (!is_valid_host(site.host)) {
            refuse(host, join(key, "host"), "must be a host name or a literal address");
        }

        if (const YAML::Node mode = node["mode"]) {
            std::string text = scalar(mode, join(key, "mode"));
            if (text == "letmein") {
                refuse(mode, join(key, "mode"), "letmein comes in a later version of Pulsa");
            }
            if (text != "knock") {
                refuse(mode, join(key, "mode"), "must be knock");
            }
        }

        const YAML::Node open = node["open"];
        if (!open) {
            refuse(node, join(key, "open"), "is required");
        }
        site.open = read_steps(open, join(key, "open"));
        if (const YAML::Node close = node["close"]) {
            site.close = read_steps(close, join(key, "close"));
        }
        if (const YAML::Node delay = node["delay"]) {
            site.delay = read_duration(delay, join(key, "delay"), milliseconds{0}, kMaxDelay);
        }
        if (const YAML::Node family = node["family"]) {
            site.family = read_family(family, join(key, "family"));
        }
        if (const YAML::Node source = node["source_address"]) {
            std::string text = scalar(source, join(key, "source_address"));
            if (!is_ip_literal(text)) {
                refuse(source, join(key, "source_address"), "must be a literal IPv4 or IPv6 address");
            }
            site.source_address = std::move(text);
        }
        if (const YAML::Node payload = node["payload"]) {
            site.payload = read_payload(payload, join(key, "payload"));
        }
        if (const YAML::Node open_for = node["open_for"]) {
            site.open_for = read_duration(open_for, join(key, "open_for"), kMinOpenFor, kMaxOpenFor);
        }
        if (const YAML::Node change = node["on_network_change"]) {
            site.on_network_change = read_network_change(change, join(key, "on_network_change"));
        }
        if (const YAML::Node probe = node["probe"]) {
            site.probe = read_probe(probe, join(key, "probe"));
        }
        return site;
    }

    std::vector<Source> read_sources(const YAML::Node& node) const {
        sequence(node, "sources");
        if (node.size() > kMaxSources) {
            refuse(node, "sources", "must hold at most " + std::to_string(kMaxSources) + " sources");
        }
        std::vector<Source> sources;
        std::set<std::string> names;
        for (std::size_t i = 0; i < node.size(); ++i) {
            Source source = read_source(node[i], index("sources", i));
            if (!names.insert(source.name).second) {
                refuse(node[i]["name"], index("sources", i) + ".name", "another source already has this name");
            }
            sources.push_back(std::move(source));
        }
        return sources;
    }

    Source read_source(const YAML::Node& node, const std::string& key) const {
        map(node, key);
        const YAML::Node type = node["type"];
        if (!type) {
            refuse(node, join(key, "type"), "is required: github or file");
        }
        std::string type_text = scalar(type, join(key, "type"));
        Source source;
        if (type_text == "github") {
            check_keys(node, key, {"name", "type", "host", "account", "repo", "path", "ref"});
            source.type = SourceType::github;
        } else if (type_text == "file") {
            check_keys(node, key, {"name", "type", "path"});
            source.type = SourceType::file;
        } else {
            refuse(type, join(key, "type"), "must be github or file");
        }

        const YAML::Node name = node["name"];
        if (!name) {
            refuse(node, join(key, "name"), "is required");
        }
        source.name = read_name(name, join(key, "name"));

        const YAML::Node path = node["path"];
        if (!path) {
            refuse(node, join(key, "path"), "is required");
        }
        source.path = scalar(path, join(key, "path"));
        if (source.path.empty()) {
            refuse(path, join(key, "path"), "has no value");
        }

        if (source.type == SourceType::github) {
            source.host = "github.com";
            if (const YAML::Node host = node["host"]) {
                source.host = scalar(host, join(key, "host"));
                if (!is_valid_host(source.host)) {
                    refuse(host, join(key, "host"), "must be a host name");
                }
            }
            const YAML::Node account = node["account"];
            if (!account) {
                refuse(node, join(key, "account"), "is required: the gh account that reads the file");
            }
            source.account = scalar(account, join(key, "account"));
            if (source.account.empty()) {
                refuse(account, join(key, "account"), "has no value");
            }
            const YAML::Node repo = node["repo"];
            if (!repo) {
                refuse(node, join(key, "repo"), "is required, as owner/name");
            }
            source.repo = scalar(repo, join(key, "repo"));
            auto slash = source.repo.find('/');
            if (slash == std::string::npos || slash == 0 || slash + 1 == source.repo.size() ||
                source.repo.find('/', slash + 1) != std::string::npos) {
                refuse(repo, join(key, "repo"), "must be owner/name");
            }
            source.ref = "main";
            if (const YAML::Node ref = node["ref"]) {
                source.ref = scalar(ref, join(key, "ref"));
                if (source.ref.empty()) {
                    refuse(ref, join(key, "ref"), "has no value");
                }
            }
        }
        return source;
    }

    std::string file_;
    Origin origin_;
    Defaults defaults_;
};

}  // namespace

std::string to_string(const ConfigError& error) {
    std::string text = error.file;
    if (error.line > 0) {
        text += ":" + std::to_string(error.line) + ":" + std::to_string(error.column);
    }
    text += ": ";
    if (!error.key.empty()) {
        text += error.key + ": ";
    }
    return text + error.message;
}

std::expected<Config, ConfigError> load_config(std::string_view text, std::string_view file_name, Origin origin) {
    std::string file{file_name};
    if (text.size() > kMaxFileBytes) {
        return std::unexpected(ConfigError{file, 0, 0, {}, "the file is larger than 256 KiB"});
    }
    if (auto refusal = detail::scan_yaml(text, file_name)) {
        return std::unexpected(std::move(*refusal));
    }
    try {
        YAML::Node root = YAML::Load(std::string{text});
        return Reader{file, origin}.read(root);
    } catch (const Refusal& refusal) {
        return std::unexpected(refusal.error);
    } catch (const YAML::Exception& e) {
        return std::unexpected(ConfigError{file, e.mark.line + 1, e.mark.column + 1, {}, "not valid YAML: " + e.msg});
    }
}

std::expected<Config, ConfigError> load_config_file(const std::filesystem::path& path, Origin origin) {
    std::string name = path.generic_string();
    std::error_code error;
    auto size = std::filesystem::file_size(path, error);
    if (error) {
        return std::unexpected(ConfigError{name, 0, 0, {}, "cannot read the file: " + error.message()});
    }
    if (size > kMaxFileBytes) {
        return std::unexpected(ConfigError{name, 0, 0, {}, "the file is larger than 256 KiB"});
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        return std::unexpected(ConfigError{name, 0, 0, {}, "cannot open the file"});
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(input.gcount()));
    return load_config(text, name, origin);
}

std::optional<milliseconds> parse_duration(std::string_view text) {
    std::size_t digits = 0;
    while (digits < text.size() && is_digit(text[digits])) {
        ++digits;
    }
    auto number = parse_unsigned(text.substr(0, digits));
    if (!number) {
        return std::nullopt;
    }
    std::string_view unit = text.substr(digits);
    std::uint64_t scale = 0;
    if (unit == "ms") {
        scale = 1;
    } else if (unit == "s") {
        scale = 1000;
    } else if (unit == "m") {
        scale = 60'000;
    } else if (unit == "h") {
        scale = 3'600'000;
    } else {
        return std::nullopt;
    }
    constexpr auto kLimit = static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max());
    if (*number > kLimit / scale) {
        return std::nullopt;
    }
    return milliseconds{static_cast<milliseconds::rep>(*number * scale)};
}

std::optional<std::uint16_t> parse_port(std::string_view text) {
    auto value = parse_unsigned(text);
    if (!value || *value == 0 || *value > 65535) {
        return std::nullopt;
    }
    return static_cast<std::uint16_t>(*value);
}

std::optional<Step> parse_step(std::string_view text) {
    auto slash = text.find('/');
    if (slash == std::string_view::npos) {
        return std::nullopt;
    }
    auto port = parse_port(text.substr(0, slash));
    std::string_view protocol = text.substr(slash + 1);
    if (!port) {
        return std::nullopt;
    }
    if (protocol == "tcp") {
        return Step{*port, Protocol::tcp};
    }
    if (protocol == "udp") {
        return Step{*port, Protocol::udp};
    }
    return std::nullopt;
}

bool is_valid_name(std::string_view name) {
    if (name.empty() || name.size() > kMaxNameLength) {
        return false;
    }
    return std::ranges::all_of(name, [](char c) {
        return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_';
    });
}

bool is_ip_literal(std::string_view text) {
    if (text.empty() || text.size() > 45) {
        return false;
    }
    if (text.find(':') == std::string_view::npos) {
        // IPv4: four decimal parts from 0 to 255, no leading zeros.
        int parts = 0;
        std::size_t start = 0;
        while (true) {
            std::size_t dot = text.find('.', start);
            std::string_view part = text.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start);
            auto value = parse_unsigned(part);
            if (!value || *value > 255 || (part.size() > 1 && part.front() == '0')) {
                return false;
            }
            ++parts;
            if (dot == std::string_view::npos) {
                break;
            }
            start = dot + 1;
        }
        return parts == 4;
    }
    // IPv6: hexadecimal groups and colons, at most one "::", optionally ending in an IPv4 part.
    if (!std::ranges::all_of(text, [](char c) { return is_hex(c) || c == ':' || c == '.'; })) {
        return false;
    }
    auto first = text.find("::");
    if (first != std::string_view::npos && text.find("::", first + 1) != std::string_view::npos) {
        return false;
    }
    return text.find(":::") == std::string_view::npos;
}

bool is_valid_host(std::string_view host) {
    if (host.empty() || host.size() > kMaxHostLength) {
        return false;
    }
    if (host.find(':') != std::string_view::npos) {
        return is_ip_literal(host);
    }
    if (host.front() == '.' || host.front() == '-' || host.back() == '-' || host.find("..") != std::string_view::npos) {
        return false;
    }
    return std::ranges::all_of(host, [](char c) {
        return is_digit(c) || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-';
    });
}

std::string to_string(Step step) {
    return std::to_string(step.port) + (step.protocol == Protocol::tcp ? "/tcp" : "/udp");
}

std::string to_string(milliseconds duration) {
    auto ms = duration.count();
    if (ms != 0 && ms % 3'600'000 == 0) {
        return std::to_string(ms / 3'600'000) + "h";
    }
    if (ms != 0 && ms % 60'000 == 0) {
        return std::to_string(ms / 60'000) + "m";
    }
    if (ms != 0 && ms % 1000 == 0) {
        return std::to_string(ms / 1000) + "s";
    }
    return std::to_string(ms) + "ms";
}

}  // namespace pulsa
