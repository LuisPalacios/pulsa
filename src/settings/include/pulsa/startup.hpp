// Per-user tray startup is a desktop preference, independent of the site editor.
#pragma once

#include <expected>
#include <filesystem>
#include <optional>
#include <string>

namespace pulsa::settings {

// With no change requested, read the login entry. A change returns the resulting state.
// A different profile or an entry belonging to another program must stay untouched.
std::expected<bool, std::string> startup(const std::filesystem::path& config_folder,
                                         std::optional<bool> enable = std::nullopt);

}  // namespace pulsa::settings
