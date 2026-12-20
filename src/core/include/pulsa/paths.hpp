// Where Pulsa keeps its files (design, section 3.6).
#pragma once

#include <expected>
#include <filesystem>
#include <string>

namespace pulsa {

// The per-user configuration folder: %APPDATA%\pulsa on Windows,
// ~/Library/Application Support/pulsa on macOS and $XDG_CONFIG_HOME/pulsa (or ~/.config/pulsa) on Linux.
std::expected<std::filesystem::path, std::string> config_folder();

}  // namespace pulsa
