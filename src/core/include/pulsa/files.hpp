// Files that only the user can read (design, section 3.6): the application's own sites file now,
// the cache of remote sources later.
#pragma once

#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace pulsa {

// Creates the folder, and its parents, if it is missing. A folder Pulsa creates is the user's alone:
// mode 0700 on macOS and Linux, a protected ACL with the user's SID alone on Windows.
std::expected<void, std::string> ensure_private_folder(const std::filesystem::path& folder);

// Replaces the file whole: a new file the user alone can read, written and flushed, then renamed over
// the old one. On macOS and Linux it is created with O_CREAT|O_EXCL|O_NOFOLLOW and mode 0600; on
// Windows with a protected ACL. No temporary file is left behind, on success or on failure.
std::expected<void, std::string> write_private_file(const std::filesystem::path& file, std::string_view text);

// The whole file, or nothing when it does not exist. Larger than max_bytes is an error.
std::expected<std::optional<std::string>, std::string> read_optional_file(const std::filesystem::path& file,
                                                                           std::size_t max_bytes);

}  // namespace pulsa
