// The network monitor (design, section 3.5): a burst becomes one change, a state that did not change is
// no change, the periodic check catches a lost event, a jump of the wall clock is a resume, and the
// system's own state and event source. Every address here is a documentation address.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

#include "fake_network.hpp"
#include "harness.hpp"
#include "pulsa/monitor.hpp"

using namespace std::chrono_literals;
using pulsa::Change;
using pulsa::NetworkState;

namespace {

NetworkState state_with(const char* address) {
    NetworkState state;
    state.addresses = {{"eth0", pulsa::test::v4(address)}};
    state.route4 = pulsa::test::v4(address);
    return state;
}

// The state the monitor reads, and the wall clock it sees, both set by the test.
class World {
public:
    void set(NetworkState state) {
        std::scoped_lock lock{mutex_};
        state_ = std::move(state);
    }
    void jump(std::chrono::hours by) { offset_ += std::chrono::duration_cast<std::chrono::seconds>(by).count(); }

    pulsa::MonitorOptions options(std::chrono::milliseconds tick = 10s) {
        pulsa::MonitorOptions options;
        options.pause = 50ms;
        options.tick = tick;
        options.native_events = false;
        options.read = [this] {
            std::scoped_lock lock{mutex_};
            return state_;
        };
        options.wall = [this] { return std::chrono::system_clock::now() + std::chrono::seconds{offset_.load()}; };
        return options;
    }

private:
    std::mutex mutex_;
    NetworkState state_ = state_with("192.0.2.20");
    std::atomic<long long> offset_{0};
};

class Changes {
public:
    pulsa::ChangeObserver observer() {
        return [this](Change change, const NetworkState& state) {
            {
                std::scoped_lock lock{mutex_};
                seen_.push_back({change, state});
            }
            arrived_.notify_all();
        };
    }
    // Waits until there are at least n changes, then returns all of them.
    std::vector<std::pair<Change, NetworkState>> wait(std::size_t n, std::chrono::milliseconds timeout = 3s) {
        std::unique_lock lock{mutex_};
        arrived_.wait_for(lock, timeout, [&] { return seen_.size() >= n; });
        return seen_;
    }

private:
    std::mutex mutex_;
    std::condition_variable arrived_;
    std::vector<std::pair<Change, NetworkState>> seen_;
};

}  // namespace

PULSA_TEST(monitor_reports_nothing_when_the_state_did_not_change) {
    World world;
    Changes changes;
    pulsa::NetworkMonitor monitor{changes.observer(), world.options()};
    monitor.poke();
    monitor.poke();
    std::this_thread::sleep_for(300ms);
    monitor.poke();
    PULSA_CHECK(changes.wait(1, 500ms).empty());
    PULSA_CHECK(monitor.current() == state_with("192.0.2.20"));
}

PULSA_TEST(monitor_merges_a_burst_into_one_change) {
    World world;
    Changes changes;
    pulsa::NetworkMonitor monitor{changes.observer(), world.options()};
    world.set(state_with("192.0.2.21"));
    for (int i = 0; i < 10; ++i) {
        monitor.poke();
    }
    auto seen = changes.wait(1);
    PULSA_CHECK(seen.size() == 1);
    if (!seen.empty()) {
        PULSA_CHECK(seen[0].first == Change::network && seen[0].second == state_with("192.0.2.21"));
    }
    PULSA_CHECK(changes.wait(2, 400ms).size() == 1);
}

PULSA_TEST(monitor_periodic_check_catches_a_change_without_an_event) {
    World world;
    Changes changes;
    pulsa::NetworkMonitor monitor{changes.observer(), world.options(150ms)};
    NetworkState no_route = state_with("192.0.2.22");
    no_route.route4.reset();
    world.set(no_route);
    auto seen = changes.wait(1);
    PULSA_CHECK(seen.size() == 1 && seen[0].first == Change::network && !seen[0].second.route4);
}

PULSA_TEST(monitor_wall_clock_jump_is_a_resume) {
    World world;
    Changes changes;
    pulsa::NetworkMonitor monitor{changes.observer(), world.options(150ms)};
    std::this_thread::sleep_for(200ms);
    world.jump(2h);
    auto seen = changes.wait(1);
    // The state is the same, and still the resume is reported.
    PULSA_CHECK(seen.size() == 1 && seen[0].first == Change::resume && seen[0].second == state_with("192.0.2.20"));
}

PULSA_TEST(system_network_state_has_only_routable_addresses) {
    NetworkState state = pulsa::read_network_state();
    for (const auto& entry : state.addresses) {
        const auto& b = entry.address.bytes;
        if (entry.address.family == pulsa::Family::ipv4) {
            PULSA_CHECK(b[0] != 127 && !(b[0] == 169 && b[1] == 254));
        } else {
            PULSA_CHECK(!(b[0] == 0xfe && (b[1] & 0xc0) == 0x80));
            PULSA_CHECK(entry.address != *pulsa::parse_address("::1"));
        }
        PULSA_CHECK(!entry.interface.empty());
    }
    PULSA_CHECK(std::is_sorted(state.addresses.begin(), state.addresses.end()));
    if (state.route4) {
        PULSA_CHECK(state.route4->family == pulsa::Family::ipv4 && !state.addresses.empty());
    }
    PULSA_CHECK(!pulsa::describe(state).empty());
}

PULSA_TEST(system_event_source_starts_and_stops) {
    Changes changes;
    pulsa::MonitorOptions options;
    options.tick = 1h;
    auto started = std::chrono::steady_clock::now();
    {
        pulsa::NetworkMonitor monitor{changes.observer(), options};
        PULSA_CHECK(monitor.listening());
    }
    PULSA_CHECK(std::chrono::steady_clock::now() - started < 3s);
}
