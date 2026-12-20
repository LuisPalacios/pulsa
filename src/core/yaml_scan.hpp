// The first pass over a configuration: the events of the YAML parser, before any node is built.
// It enforces what the node API cannot see: the plain subset, the depth, and duplicate keys.
#pragma once

#include <optional>
#include <string_view>

#include "pulsa/config.hpp"

namespace pulsa::detail {

// Returns the first refusal, or nothing when the text is one plain document within the limits.
std::optional<ConfigError> scan_yaml(std::string_view text, std::string_view file_name);

}  // namespace pulsa::detail
