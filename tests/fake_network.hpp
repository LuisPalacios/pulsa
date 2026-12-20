// A fake network for the tests of the engine and the service: it records every call and answers
// probes from a script. Every example is synthetic: documentation addresses and invented ports.
#pragma once

#include <chrono>
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <stop_token>
#include <string>
#include <vector>

#include "pulsa/engine.hpp"
#include "pulsa/net.hpp"

namespace pulsa::test {

inline pulsa::Address v4(const char* text) { return *pulsa::parse_address(text); }

// Records every call and answers probes from a script; an empty script answers "timed out".
class FakeNetwork final : public pulsa::Network {
public:
    std::vector<pulsa::Address> addresses{v4("192.0.2.10")};
    std::string resolve_error;
    std::deque<pulsa::ProbeOutcome> probes;
    int fail_knock_at = -1;  // the index of the knock the system refuses
    bool real_sleep = false;  // sleep waits for real, and a stop request ends it
    std::function<void()> before_probe;  // runs at the start of every probe, on the caller's thread

    std::vector<std::string> log;  // "knock 7000/udp 192.0.2.10", "probe 22 192.0.2.10", "sleep 200ms"

    std::expected<std::vector<pulsa::Address>, std::string> resolve(std::string_view) override {
        if (!resolve_error.empty()) {
            return std::unexpected(resolve_error);
        }
        return addresses;
    }

    std::expected<void, std::string> knock(const pulsa::Address& target, pulsa::Step step,
                                           const std::optional<pulsa::Address>& source,
                                           std::span<const std::byte> payload) override {
        int index = knocks++;
        std::string line = "knock " + pulsa::to_string(step) + " " + pulsa::to_string(target);
        if (source) {
            line += " from " + pulsa::to_string(*source);
        }
        line += " payload " + std::to_string(payload.size());
        log.push_back(line);
        if (index == fail_knock_at) {
            return std::unexpected(std::string{"network unreachable"});
        }
        return {};
    }

    pulsa::ProbeResult probe(const pulsa::Address& target, std::uint16_t port, const std::optional<pulsa::Address>&,
                             std::chrono::milliseconds) override {
        if (before_probe) {
            before_probe();
        }
        log.push_back("probe " + std::to_string(port) + " " + pulsa::to_string(target));
        if (probes.empty()) {
            return {pulsa::ProbeOutcome::timed_out, {}};
        }
        pulsa::ProbeOutcome outcome = probes.front();
        probes.pop_front();
        return {outcome, outcome == pulsa::ProbeOutcome::error ? "no route" : ""};
    }

    bool sleep(std::chrono::milliseconds duration, std::stop_token stop) override {
        log.push_back("sleep " + pulsa::to_string(duration));
        if (real_sleep) {
            std::mutex mutex;
            std::condition_variable_any wake;
            std::unique_lock lock{mutex};
            wake.wait_for(lock, stop, duration, [] { return false; });
        }
        return !stop.stop_requested();
    }

    int count(std::string_view prefix) const {
        int n = 0;
        for (const std::string& line : log) {
            n += line.starts_with(prefix) ? 1 : 0;
        }
        return n;
    }

private:
    int knocks = 0;
};

}  // namespace pulsa::test
