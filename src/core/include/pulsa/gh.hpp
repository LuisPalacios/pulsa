// Reading a file of a GitHub repository through gh (design, section 3.6).
//
// 1. Find gh: the configured path, then GH_PATH, then PATH; `gh --version` must say 2.40.0 or later.
// 2. `gh auth token --hostname <host> --user <account>` gives the token of the account the source
//    names. It is kept in memory only, never written, logged or put on a command line.
// 3. `gh api` reads the file with that token in GH_TOKEN (GH_ENTERPRISE_TOKEN on another host), in
//    that child's environment alone. Both children get an environment built from an allow-list, so a
//    stray GH_TOKEN of the session never changes who reads.
// 4. The size is checked, the base64 content decoded, and the text handed to the loader.
//
// gh auth switch is never called: it would change the account of every terminal.
#pragma once

#include <chrono>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "pulsa/config.hpp"

namespace pulsa {

enum class FetchFailure : std::uint8_t { missing, too_old, not_logged_in, no_access, too_large, invalid, timeout, failed };

std::string_view to_string(FetchFailure failure);
std::optional<FetchFailure> fetch_failure_from(std::string_view text);

// A refusal says what to do, names the source's account or repository where that helps, and never
// repeats a value of the file.
struct FetchError {
    FetchFailure failure = FetchFailure::failed;
    std::string message;
};

// What a person reads. short_reason fits a menu line: "gh is not signed in as <account>".
// explain says what happened and what to do, in a sentence or two, for the settings window and the CLI.
std::string short_reason(FetchFailure failure, const Source& source);
std::string explain(const FetchError& error, const Source& source);

struct RemoteFile {
    std::string sha;   // the blob's sha: it tells whether the file changed
    std::string text;  // the decoded file
};

// What reads a source. The cache and the tray take this, so their tests need no process.
class Fetcher {
public:
    virtual ~Fetcher() = default;
    virtual std::expected<RemoteFile, FetchError> fetch(const Source& source) = 0;
};

struct GhOptions {
    std::optional<std::filesystem::path> program;  // before GH_PATH and PATH
    std::chrono::milliseconds version_timeout{15'000};
    // The keyring wrapper of gh waits up to 60 seconds, and the manual asks not to cut it short.
    std::chrono::milliseconds token_timeout{90'000};
    std::chrono::milliseconds api_timeout{60'000};
};

class GhFetcher final : public Fetcher {
public:
    explicit GhFetcher(GhOptions options = {});
    std::expected<RemoteFile, FetchError> fetch(const Source& source) override;

private:
    GhOptions options_;
};

// The variables a gh child inherits from this process, read now; the rest of the session stays out.
std::vector<std::pair<std::string, std::string>> gh_base_environment();

// "gh version 2.63.0 (2024-11-27)" gives {2, 63, 0}.
std::optional<std::vector<int>> parse_gh_version(std::string_view text);

// Standard base64, newlines ignored. Anything else is refused.
std::optional<std::string> decode_base64(std::string_view text);

// The path of the contents API for a source, with its parts escaped.
std::string contents_endpoint(const Source& source);

}  // namespace pulsa
