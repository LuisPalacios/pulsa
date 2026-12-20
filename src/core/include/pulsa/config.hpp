// The configuration of design section 4.3, schema version 1, and its loader.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace pulsa {

enum class Protocol : std::uint8_t { tcp, udp };
enum class Family : std::uint8_t { automatic, ipv4, ipv6 };
enum class NetworkChange : std::uint8_t { probe, knock };
enum class Mode : std::uint8_t { knock };

// One knock: a destination port and its protocol, written as "7101/udp".
struct Step {
    std::uint16_t port = 0;
    Protocol protocol = Protocol::tcp;

    friend bool operator==(const Step&, const Step&) = default;
};

// The probe that confirms a site. Version 1 knows one type, a TCP connection.
struct Probe {
    std::uint16_t port = 0;
    std::chrono::milliseconds timeout{2000};

    friend bool operator==(const Probe&, const Probe&) = default;
};

struct Site {
    std::string name;
    std::string host;
    Mode mode = Mode::knock;
    std::vector<Step> open;
    std::vector<Step> close;  // empty: the menu offers no "Close"
    std::chrono::milliseconds delay{0};
    Family family = Family::automatic;
    std::optional<std::string> source_address;
    std::vector<std::byte> payload;  // UDP payload; one zero byte by default
    std::optional<std::chrono::milliseconds> open_for;
    NetworkChange on_network_change = NetworkChange::probe;
    std::optional<Probe> probe;  // without it the site never shows as open

    friend bool operator==(const Site&, const Site&) = default;
};

enum class SourceType : std::uint8_t { github, file };

// A place that holds more sites. Version 1 reads only the sites of a source.
struct Source {
    std::string name;
    SourceType type = SourceType::github;
    std::string host;     // github: "github.com" by default
    std::string account;  // github: the gh account that reads it
    std::string repo;     // github: "owner/name"
    std::string path;     // github: the path in the repository; file: the local path
    std::string ref;      // github: a branch, a tag or a commit; "main" by default

    friend bool operator==(const Source&, const Source&) = default;
};

struct Config {
    int version = 1;
    std::vector<Source> sources;
    std::vector<Site> sites;
};

// Where a file comes from. A remote file cannot name sources or knock on a network change.
enum class Origin : std::uint8_t { local, remote };

// A refusal names the place: file, line, column and key. It never repeats a value of the file,
// because a value can be part of a secret sequence (design, section 2.3).
struct ConfigError {
    std::string file;
    int line = 0;    // from 1; 0 when the error has no place in the text
    int column = 0;  // from 1
    std::string key;
    std::string message;
};

std::string to_string(const ConfigError& error);

// Hard limits of the format (design, section 4.3).
inline constexpr std::size_t kMaxFileBytes = 256 * 1024;
inline constexpr int kMaxDepth = 8;
inline constexpr std::size_t kMaxSites = 256;
inline constexpr std::size_t kMaxSources = 16;
inline constexpr std::size_t kMaxSteps = 32;
inline constexpr std::size_t kMaxNameLength = 64;
inline constexpr std::size_t kMaxHostLength = 253;
inline constexpr std::size_t kMaxPayloadBytes = 512;
inline constexpr std::chrono::milliseconds kMaxDelay{60'000};
inline constexpr std::chrono::milliseconds kMinProbeTimeout{100};
inline constexpr std::chrono::milliseconds kMaxProbeTimeout{60'000};
inline constexpr std::chrono::milliseconds kMinOpenFor{1'000};
inline constexpr std::chrono::milliseconds kMaxOpenFor{std::chrono::hours{720}};

// Loads a configuration from its text. file_name only labels errors.
std::expected<Config, ConfigError> load_config(std::string_view text, std::string_view file_name, Origin origin);

// Reads a file, refusing one larger than kMaxFileBytes before reading it, then loads it.
std::expected<Config, ConfigError> load_config_file(const std::filesystem::path& path, Origin origin);

// The scalar forms of the format, exposed for the loader's tests and for the forms that edit a site.
std::optional<std::chrono::milliseconds> parse_duration(std::string_view text);
std::optional<Step> parse_step(std::string_view text);
std::optional<std::uint16_t> parse_port(std::string_view text);
bool is_valid_name(std::string_view name);
bool is_valid_host(std::string_view host);
bool is_ip_literal(std::string_view text);

std::string to_string(Step step);
std::string to_string(std::chrono::milliseconds duration);

}  // namespace pulsa
