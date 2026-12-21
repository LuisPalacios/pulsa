#pragma once

#include "pulsa/startup.hpp"

namespace pulsa::settings {

// Explicit paths also let the tests run in an isolated home without changing the session.
std::expected<bool, std::string> startup_in(const std::filesystem::path& home, const std::filesystem::path& config,
                                            const std::filesystem::path& tray, std::optional<bool> enable);

}  // namespace pulsa::settings
