// The tray's last observed state for Settings. Neither side starts a network operation here.
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <vector>

#include "pulsa/config.hpp"

namespace pulsa {

enum class SiteState : std::uint8_t { unknown, closed, open, busy };

// A row identity changes when any part of the site changes, even if the name stays the same.
std::vector<std::uint64_t> site_state_keys(std::span<const Site> sites);

class SiteStatePublisher {
public:
    explicit SiteStatePublisher(const std::filesystem::path& folder);
    ~SiteStatePublisher();
    void publish(std::span<const std::uint64_t> keys, std::span<const SiteState> states);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

std::vector<SiteState> read_site_states(const std::filesystem::path& folder, std::span<const std::uint64_t> keys);

}  // namespace pulsa
