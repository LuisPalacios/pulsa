#include "pulsa/gh.hpp"

#include <algorithm>
#include <array>
#include <charconv>

#include "pulsa/process.hpp"

namespace pulsa {
namespace {

constexpr std::array<int, 3> kMinimumVersion{2, 40, 0};

std::string trim(std::string_view text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string_view::npos) {
        return {};
    }
    const auto last = text.find_last_not_of(" \t\r\n");
    return std::string{text.substr(first, last - first + 1)};
}

std::string first_line(std::string_view text) {
    std::string line = trim(text);
    if (const auto end = line.find_first_of("\r\n"); end != std::string::npos) {
        line.resize(end);
    }
    if (line.size() > 200) {
        line.resize(200);
    }
    return line;
}

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

// Escapes everything outside the unreserved characters of RFC 3986, keeping slashes when asked.
std::string escape(std::string_view text, bool keep_slash) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : text) {
        const bool unreserved = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                                c == '-' || c == '.' || c == '_' || c == '~' || (keep_slash && c == '/');
        if (unreserved) {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 0x0F];
        }
    }
    return out;
}

std::string version_text(const std::array<int, 3>& version) {
    return std::to_string(version[0]) + "." + std::to_string(version[1]) + "." + std::to_string(version[2]);
}

FetchError error(FetchFailure failure, std::string message) { return FetchError{failure, std::move(message)}; }

}  // namespace

std::string_view to_string(FetchFailure failure) {
    switch (failure) {
        case FetchFailure::missing: return "missing";
        case FetchFailure::too_old: return "too old";
        case FetchFailure::not_logged_in: return "not logged in";
        case FetchFailure::no_access: return "no access";
        case FetchFailure::too_large: return "too large";
        case FetchFailure::invalid: return "invalid";
        case FetchFailure::timeout: return "timeout";
        case FetchFailure::failed: return "failed";
    }
    return "failed";
}

std::optional<FetchFailure> fetch_failure_from(std::string_view text) {
    for (FetchFailure failure : {FetchFailure::missing, FetchFailure::too_old, FetchFailure::not_logged_in,
                                 FetchFailure::no_access, FetchFailure::too_large, FetchFailure::invalid,
                                 FetchFailure::timeout, FetchFailure::failed}) {
        if (to_string(failure) == text) {
            return failure;
        }
    }
    return std::nullopt;
}

std::string short_reason(FetchFailure failure, const Source& source) {
    switch (failure) {
        case FetchFailure::missing: return "gh is not installed";
        case FetchFailure::too_old: return "gh is too old";
        case FetchFailure::not_logged_in: return "gh is not signed in as " + source.account;
        case FetchFailure::no_access: return source.account + " cannot open the file";
        case FetchFailure::too_large: return "the file is too large";
        case FetchFailure::invalid: return "the file is not a Pulsa sites file";
        case FetchFailure::timeout: return "gh did not answer in time";
        case FetchFailure::failed: break;
    }
    return "gh could not read the file";
}

std::string explain(const FetchError& error, const Source& source) {
    const std::string host = source.host.empty() ? std::string{"github.com"} : source.host;
    const std::string ref = source.ref.empty() ? std::string{"main"} : source.ref;
    switch (error.failure) {
        case FetchFailure::missing:
            return "GitHub CLI (gh) is not installed, or Pulsa cannot find it. Install it from https://cli.github.com, "
                   "then sign in with: gh auth login";
        case FetchFailure::too_old:
            return error.message + ". Update it from https://cli.github.com.";
        case FetchFailure::not_logged_in:
            return "gh is not signed in as " + source.account + " on " + host +
                   ". Sign in with: gh auth login --hostname " + host + ", and choose the account " + source.account + ".";
        case FetchFailure::no_access:
            return source.account + " cannot open " + source.path + " in " + source.repo + " (branch " + ref +
                   "). Check the link, or ask for access to " + source.repo + ".";
        case FetchFailure::too_large:
            return "The file is too large for Pulsa: " + error.message + ".";
        case FetchFailure::invalid:
            return "The file is not a Pulsa sites file: " + error.message + ".";
        case FetchFailure::timeout:
            return "gh did not answer in time. If it asked for the keychain or a password, allow it and try again.";
        case FetchFailure::failed:
            break;
    }
    return "gh could not read the file: " + error.message + ".";
}

std::vector<std::pair<std::string, std::string>> gh_base_environment() {
    // What gh needs to find its own configuration, the keyring, a proxy and the certificates.
    static constexpr std::array kAllowed{
        "PATH", "HOME", "USER", "LOGNAME", "LANG", "LC_ALL", "TMPDIR", "TZ",
        "XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR",
        "DBUS_SESSION_BUS_ADDRESS", "GH_CONFIG_DIR",
        "HTTPS_PROXY", "https_proxy", "HTTP_PROXY", "http_proxy", "NO_PROXY", "no_proxy", "ALL_PROXY", "all_proxy",
        "SSL_CERT_FILE", "SSL_CERT_DIR",
#if defined(_WIN32)
        "PATHEXT", "SystemRoot", "SystemDrive", "windir", "USERPROFILE", "HOMEDRIVE", "HOMEPATH", "USERNAME",
        "APPDATA", "LOCALAPPDATA", "ProgramData", "TEMP", "TMP",
#endif
    };
    std::vector<std::pair<std::string, std::string>> out;
    for (const char* name : kAllowed) {
        if (std::ranges::any_of(out, [&](const auto& entry) { return entry.first == name; })) {
            continue;  // Windows variables ignore case
        }
        if (auto value = environment_value(name)) {
            out.emplace_back(name, std::move(*value));
        }
    }
    out.emplace_back("GH_PROMPT_DISABLED", "1");
    out.emplace_back("GH_NO_UPDATE_NOTIFIER", "1");
    out.emplace_back("GH_NO_EXTENSION_UPDATE_NOTIFIER", "1");
    out.emplace_back("GH_SPINNER_DISABLED", "1");
    out.emplace_back("NO_COLOR", "1");
    return out;
}

std::optional<std::vector<int>> parse_gh_version(std::string_view text) {
    constexpr std::string_view kPrefix = "gh version ";
    const auto at = text.find(kPrefix);
    if (at == std::string_view::npos) {
        return std::nullopt;
    }
    std::string_view rest = text.substr(at + kPrefix.size());
    std::vector<int> parts;
    const char* cursor = rest.data();
    const char* end = rest.data() + rest.size();
    while (parts.size() < 3) {
        int value = 0;
        auto [next, problem] = std::from_chars(cursor, end, value);
        if (problem != std::errc{}) {
            return std::nullopt;
        }
        parts.push_back(value);
        cursor = next;
        if (parts.size() < 3) {
            if (cursor == end || *cursor != '.') {
                return std::nullopt;
            }
            ++cursor;
        }
    }
    return parts;
}

std::optional<std::string> decode_base64(std::string_view text) {
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::string out;
    out.reserve(text.size() * 3 / 4);
    unsigned int buffer = 0;
    int bits = 0;
    int padding = 0;
    std::size_t symbols = 0;
    for (char c : text) {
        if (c == '\n' || c == '\r') {
            continue;
        }
        if (c == '=') {
            ++padding;
            ++symbols;
            continue;
        }
        if (padding > 0) {
            return std::nullopt;  // data after the padding
        }
        const int v = value(c);
        if (v < 0) {
            return std::nullopt;
        }
        ++symbols;
        buffer = (buffer << 6) | static_cast<unsigned int>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += static_cast<char>((buffer >> bits) & 0xFF);
        }
    }
    if (symbols % 4 != 0 || padding > 2) {
        return std::nullopt;
    }
    return out;
}

std::string contents_endpoint(const Source& source) {
    std::string path = source.path;
    while (path.starts_with('/')) {
        path.erase(0, 1);
    }
    const auto slash = source.repo.find('/');
    const std::string owner = source.repo.substr(0, slash);
    const std::string name = slash == std::string::npos ? std::string{} : source.repo.substr(slash + 1);
    return "repos/" + escape(owner, false) + "/" + escape(name, false) + "/contents/" + escape(path, true) +
           "?ref=" + escape(source.ref.empty() ? std::string{"main"} : source.ref, false);
}

GhFetcher::GhFetcher(GhOptions options) : options_(std::move(options)) {}

std::expected<RemoteFile, FetchError> GhFetcher::fetch(const Source& source) {
    if (source.type != SourceType::github) {
        return std::unexpected(error(FetchFailure::failed, "the source " + source.name + " is not a GitHub source"));
    }
    // 1. Find gh and check its version.
    std::optional<std::filesystem::path> program = options_.program;
    if (!program) {
        if (auto configured = environment_value("GH_PATH")) {
            program = std::filesystem::path{*configured};
        }
    }
    if (!program) {
        program = find_in_path("gh");
    }
    std::error_code exists_error;
    if (!program || !std::filesystem::is_regular_file(*program, exists_error)) {
        return std::unexpected(error(FetchFailure::missing,
                                     "gh is not installed or not on PATH; install GitHub CLI 2.40.0 or later "
                                     "from https://cli.github.com and log in with gh auth login"));
    }
    const auto environment = gh_base_environment();
    auto version = run_process({*program, {"--version"}, environment, options_.version_timeout, 64 * 1024});
    if (!version) {
        return std::unexpected(error(FetchFailure::missing, "gh could not run: " + version.error()));
    }
    if (version->timed_out) {
        return std::unexpected(error(FetchFailure::timeout, "gh --version did not answer in time"));
    }
    const auto parsed = parse_gh_version(version->out);
    if (version->exit_code != 0 || !parsed) {
        return std::unexpected(error(FetchFailure::missing, "gh --version gave no version Pulsa understands"));
    }
    const std::array<int, 3> found{(*parsed)[0], (*parsed)[1], (*parsed)[2]};
    if (found < kMinimumVersion) {
        return std::unexpected(error(FetchFailure::too_old, "gh " + version_text(found) + " is too old: Pulsa needs " +
                                                                version_text(kMinimumVersion) + " or later"));
    }

    // 2. The token of the source's account.
    const std::string host = source.host.empty() ? std::string{"github.com"} : source.host;
    auto token = run_process({*program,
                              {"auth", "token", "--hostname", host, "--user", source.account},
                              environment,
                              options_.token_timeout,
                              64 * 1024});
    if (!token) {
        return std::unexpected(error(FetchFailure::failed, "gh auth token could not run: " + token.error()));
    }
    if (token->timed_out) {
        return std::unexpected(error(FetchFailure::timeout, "gh auth token did not answer in time; the keyring may "
                                                            "be locked"));
    }
    std::string secret = trim(token->out);
    token->out.assign(token->out.size(), '\0');
    if (token->exit_code != 0 || secret.empty()) {
        return std::unexpected(error(FetchFailure::not_logged_in,
                                     "gh has no login for the account " + source.account + " on " + host +
                                         "; run gh auth login --hostname " + host + " as that account"));
    }

    // 3. The file, read with that token in the child's environment only.
    auto api_environment = environment;
    if (host == "github.com") {
        api_environment.emplace_back("GH_TOKEN", secret);
    } else {
        api_environment.emplace_back("GH_ENTERPRISE_TOKEN", secret);
        api_environment.emplace_back("GH_HOST", host);
    }
    secret.assign(secret.size(), '\0');
    auto api = run_process({*program,
                            {"api", "--hostname", host, "--method", "GET", "-H", "Accept: application/vnd.github+json",
                             contents_endpoint(source), "--jq", ".type, .sha, .size, .encoding, .content"},
                            api_environment,
                            options_.api_timeout,
                            4 * 1024 * 1024});
    for (auto& [key, value] : api_environment) {
        value.assign(value.size(), '\0');
    }
    if (!api) {
        return std::unexpected(error(FetchFailure::failed, "gh api could not run: " + api.error()));
    }
    if (api->timed_out) {
        return std::unexpected(error(FetchFailure::timeout, "gh api did not answer in time"));
    }
    if (api->exit_code != 0) {
        if (contains(api->err, "HTTP 404") || contains(api->err, "HTTP 403") || contains(api->err, "HTTP 401")) {
            return std::unexpected(error(FetchFailure::no_access,
                                         "the account " + source.account + " cannot read " + source.path + " in " +
                                             source.repo + " at " + (source.ref.empty() ? "main" : source.ref) +
                                             ": it does not exist or the account has no access"));
        }
        return std::unexpected(error(FetchFailure::failed, "gh api failed: " + first_line(api->err)));
    }

    // 4. Its lines: type, sha, size, encoding, then the content, which may span lines.
    std::vector<std::string> fields;
    std::string_view rest = api->out;
    for (int i = 0; i < 4; ++i) {
        const auto end = rest.find('\n');
        if (end == std::string_view::npos) {
            return std::unexpected(error(FetchFailure::invalid, "gh api gave an answer Pulsa does not understand"));
        }
        fields.push_back(trim(rest.substr(0, end)));
        rest.remove_prefix(end + 1);
    }
    if (fields[0] != "file") {
        return std::unexpected(error(FetchFailure::invalid, source.path + " in " + source.repo + " is not a file"));
    }
    std::size_t size = 0;
    if (auto [next, problem] = std::from_chars(fields[2].data(), fields[2].data() + fields[2].size(), size);
        problem != std::errc{}) {
        return std::unexpected(error(FetchFailure::invalid, "gh api gave a size Pulsa does not understand"));
    }
    if (size > kMaxFileBytes) {
        return std::unexpected(error(FetchFailure::too_large, source.path + " in " + source.repo + " is larger than " +
                                                                  std::to_string(kMaxFileBytes / 1024) + " KiB"));
    }
    if (fields[3] != "base64") {
        return std::unexpected(error(FetchFailure::invalid, "gh api did not give the file's content"));
    }
    auto text = decode_base64(rest);
    if (!text || text->size() != size) {
        return std::unexpected(error(FetchFailure::invalid, "the content gh api gave does not decode to the file"));
    }
    if (fields[1].empty()) {
        return std::unexpected(error(FetchFailure::invalid, "gh api gave no sha for the file"));
    }
    return RemoteFile{fields[1], std::move(*text)};
}

}  // namespace pulsa
