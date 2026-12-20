// The network monitor (design, section 3.5), on the model of Tailscale's: an event source per system,
// a full snapshot of the network, a comparison and a pause.
//
// - An event only wakes the monitor. After the pause, which merges a burst of events into one, it
//   reads the whole state and reports a change only when the state differs from the last one. Events
//   that are no change, such as the routing socket of macOS delivers by the dozen, cost a read.
// - A periodic check reads the state too, so a lost event (a netlink overflow) is caught late, not
//   never. A jump in wall-clock time between two checks counts as a resume from sleep, which is
//   reported even when the state looks the same: the server's allowance has probably run out.
// - The sources need no privilege: NotifyUnicastIpAddressChange and NotifyRouteChange2 on Windows, a
//   netlink route socket on Linux, a routing socket on macOS.
// - The callback runs on the monitor's thread, one call at a time. What it reaches must outlive the
//   monitor.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string_view>

#include "pulsa/net.hpp"

namespace pulsa {

enum class Change : std::uint8_t { network, resume };

std::string_view to_string(Change change);

struct MonitorOptions {
    std::chrono::milliseconds pause{1000};  // after an event, before the state is read
    std::chrono::milliseconds tick{30000};  // the periodic check
    // Without native events the monitor wakes only on poke() and on its periodic check.
    bool native_events = true;
    // The state reader and the wall clock, replaceable for tests.
    std::function<NetworkState()> read = read_network_state;
    std::function<std::chrono::system_clock::time_point()> wall = [] { return std::chrono::system_clock::now(); };
};

using ChangeObserver = std::function<void(Change change, const NetworkState& state)>;

class NetworkMonitor {
public:
    explicit NetworkMonitor(ChangeObserver observer, MonitorOptions options = {});
    ~NetworkMonitor();
    NetworkMonitor(const NetworkMonitor&) = delete;
    NetworkMonitor& operator=(const NetworkMonitor&) = delete;

    // Whether the native event source started; without it, only the periodic check notices a change.
    bool listening() const;

    // An event: the state is read after the pause.
    void poke();

    // The last state read.
    NetworkState current() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace pulsa
