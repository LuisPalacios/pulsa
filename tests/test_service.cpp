// The core's thread (design, section 3.1): commands that do not block, snapshots in order, one command
// per site, the estimate that runs out, the network change and the stop. Every example is synthetic.
#include <chrono>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

#include "fake_network.hpp"
#include "harness.hpp"
#include "pulsa/service.hpp"

using namespace std::chrono_literals;
using pulsa::Accepted;
using pulsa::Operation;
using pulsa::ProbeOutcome;
using pulsa::Snapshot;
using pulsa::State;
using pulsa::test::FakeNetwork;

namespace {

pulsa::Site lab(const char* name = "lab") {
    pulsa::Site site;
    site.name = name;
    site.host = "lab.example.org";
    site.open = {{7000, pulsa::Protocol::udp}, {8000, pulsa::Protocol::tcp}, {9000, pulsa::Protocol::udp}};
    site.close = {{9100, pulsa::Protocol::udp}};
    site.delay = 100ms;
    site.payload = {std::byte{0}};
    site.probe = pulsa::Probe{22, 2s};
    return site;
}

// Every snapshot the observer receives, and a way to wait for one.
class Snapshots {
public:
    pulsa::SnapshotObserver observer() {
        return [this](std::shared_ptr<const Snapshot> snapshot) {
            {
                std::scoped_lock lock{mutex_};
                all_.push_back(std::move(snapshot));
            }
            arrived_.notify_all();
        };
    }

    // Waits for a snapshot that satisfies the condition; the one it found, or none after the timeout.
    std::shared_ptr<const Snapshot> wait(const std::function<bool(const Snapshot&)>& condition,
                                         std::chrono::milliseconds timeout = 5s) {
        std::unique_lock lock{mutex_};
        std::shared_ptr<const Snapshot> found;
        arrived_.wait_for(lock, timeout, [&] {
            for (const auto& snapshot : all_) {
                if (condition(*snapshot)) {
                    found = snapshot;
                    return true;
                }
            }
            return false;
        });
        return found;
    }

    std::vector<std::shared_ptr<const Snapshot>> all() {
        std::scoped_lock lock{mutex_};
        return all_;
    }

private:
    std::mutex mutex_;
    std::condition_variable arrived_;
    std::vector<std::shared_ptr<const Snapshot>> all_;
};

// The state of one site in a snapshot, when it has one status.
std::optional<State> state_of(const Snapshot& snapshot, const char* name) {
    const pulsa::SiteView* site = snapshot.find(name);
    if (!site || site->statuses.size() != 1) {
        return std::nullopt;
    }
    return site->statuses.front().state();
}

bool settled(const Snapshot& snapshot, const char* name, State state) {
    const pulsa::SiteView* site = snapshot.find(name);
    return site && !site->busy && !site->operation && state_of(snapshot, name) == state;
}

// Holds every probe until released, so a command stays in flight.
class Gate {
public:
    std::function<void()> hook() {
        return [this] {
            std::unique_lock lock{mutex_};
            ++waiting_;
            changed_.notify_all();
            changed_.wait_for(lock, 5s, [&] { return open_; });
        };
    }
    bool wait_for_probe() {
        std::unique_lock lock{mutex_};
        return changed_.wait_for(lock, 5s, [&] { return waiting_ > 0; });
    }
    void release() {
        {
            std::scoped_lock lock{mutex_};
            open_ = true;
        }
        changed_.notify_all();
    }

private:
    std::mutex mutex_;
    std::condition_variable changed_;
    int waiting_ = 0;
    bool open_ = false;
};

}  // namespace

PULSA_TEST(service_starts_with_every_site_unknown) {
    FakeNetwork net;
    Snapshots snapshots;
    pulsa::Service service{net, snapshots.observer()};
    service.set_sites({lab("one"), lab("two")});
    auto first = snapshots.wait([](const Snapshot& s) { return s.sites.size() == 2; });
    PULSA_CHECK(first != nullptr);
    if (first) {
        PULSA_CHECK(first->sites[0].name == "one" && first->sites[1].name == "two");
        PULSA_CHECK(state_of(*first, "one") == State::unknown && !first->sites[0].busy);
    }
    PULSA_CHECK(service.snapshot()->sites.size() == 2);
    PULSA_CHECK(net.log.empty());
}

PULSA_TEST(service_open_confirms_and_reports_every_step_in_order) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::timed_out, ProbeOutcome::answered};
    Snapshots snapshots;
    pulsa::Service service{net, snapshots.observer()};
    service.set_sites({lab()});
    PULSA_CHECK(service.open("lab") == Accepted::yes);
    auto done = snapshots.wait([](const Snapshot& s) { return settled(s, "lab", State::open); });
    PULSA_CHECK(done != nullptr);
    PULSA_CHECK(net.count("knock") == 3);

    std::vector<State> seen;
    std::uint64_t revision = 0;
    bool ordered = true;
    for (const auto& snapshot : snapshots.all()) {
        ordered = ordered && snapshot->revision > revision;
        revision = snapshot->revision;
        const auto* site = snapshot->find("lab");
        PULSA_CHECK(site && (site->busy ? site->operation == Operation::open : !site->operation));
        auto state = state_of(*snapshot, "lab");
        if (state && (seen.empty() || seen.back() != *state)) {
            seen.push_back(*state);
        }
    }
    PULSA_CHECK(ordered);
    PULSA_CHECK((seen == std::vector{State::unknown, State::checking, State::knocking, State::verifying, State::open}));
}

PULSA_TEST(service_reports_each_sites_operation_while_queued_and_running) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::answered, ProbeOutcome::answered, ProbeOutcome::timed_out};
    Gate gate;
    net.before_probe = gate.hook();
    Snapshots snapshots;
    pulsa::Service service{net, snapshots.observer()};
    service.set_sites({lab("one"), lab("two")});
    PULSA_CHECK(service.check("one") == Accepted::yes);
    PULSA_CHECK(gate.wait_for_probe());
    PULSA_CHECK(service.close("two") == Accepted::yes);
    PULSA_CHECK(service.open("two") == Accepted::busy);
    auto queued = service.snapshot();
    gate.release();
    const auto* pending = queued->find("two");
    PULSA_CHECK(pending && pending->busy && pending->operation == Operation::close);
    PULSA_CHECK(snapshots.wait([](const Snapshot& s) {
        const auto* first = s.find("one");
        const auto* second = s.find("two");
        return first && first->busy && first->operation == Operation::check &&
               second && second->busy && second->operation == Operation::close;
    }) != nullptr);
    PULSA_CHECK(snapshots.wait([](const Snapshot& s) {
        const auto* second = s.find("two");
        return settled(s, "one", State::open) && second && second->operation == Operation::close &&
               state_of(s, "two") == State::verifying;
    }) != nullptr);
    PULSA_CHECK(snapshots.wait([](const Snapshot& s) { return settled(s, "two", State::closed); }) != nullptr);
}

PULSA_TEST(service_refuses_a_command_for_a_busy_or_unknown_site) {
    FakeNetwork net;
    Gate gate;
    net.before_probe = gate.hook();
    Snapshots snapshots;
    pulsa::Service service{net, snapshots.observer()};
    pulsa::Site no_close = lab("no-close");
    no_close.close.clear();
    service.set_sites({lab(), no_close});

    PULSA_CHECK(service.open("lab") == Accepted::yes);
    PULSA_CHECK(gate.wait_for_probe());
    PULSA_CHECK(service.open("lab") == Accepted::busy);
    PULSA_CHECK(service.close("lab") == Accepted::busy);
    PULSA_CHECK(service.check("nowhere") == Accepted::unknown_site);
    PULSA_CHECK(service.close("no-close") == Accepted::no_close);
    auto busy = snapshots.wait([](const Snapshot& s) {
        const pulsa::SiteView* site = s.find("lab");
        return site && site->busy;
    });
    PULSA_CHECK(busy != nullptr);
    gate.release();
    PULSA_CHECK(snapshots.wait([](const Snapshot& s) { return settled(s, "lab", State::failed); }) != nullptr);
    PULSA_CHECK(service.open("lab") == Accepted::yes);
}

PULSA_TEST(service_drops_what_an_operation_finds_after_its_site_changed) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::answered};
    Gate gate;
    net.before_probe = gate.hook();
    Snapshots snapshots;
    pulsa::Service service{net, snapshots.observer()};
    service.set_sites({lab()});
    PULSA_CHECK(service.check("lab") == Accepted::yes);
    PULSA_CHECK(gate.wait_for_probe());

    pulsa::Site moved = lab();
    moved.host = "other.example.org";
    service.set_sites({moved});
    PULSA_CHECK(service.check("lab") == Accepted::yes);  // the new definition is not busy
    gate.release();
    // The old check answered, but it described the old host: the site stays unknown until the new
    // check, whose probe the empty script answers "timed out".
    auto done = snapshots.wait([](const Snapshot& s) { return settled(s, "lab", State::closed); });
    PULSA_CHECK(done != nullptr);
    for (const auto& snapshot : snapshots.all()) {
        PULSA_CHECK(state_of(*snapshot, "lab") != State::open);
    }
}

PULSA_TEST(service_probes_again_when_the_estimate_runs_out) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::answered, ProbeOutcome::timed_out};
    Snapshots snapshots;
    pulsa::Service service{net, snapshots.observer()};
    pulsa::Site site = lab();
    site.open_for = 300ms;
    service.set_sites({site});
    PULSA_CHECK(service.check("lab") == Accepted::yes);
    PULSA_CHECK(snapshots.wait([](const Snapshot& s) { return settled(s, "lab", State::open); }) != nullptr);
    // Nothing asked for it: the estimate ran out and the core probed on its own, and sent nothing.
    PULSA_CHECK(snapshots.wait([](const Snapshot& s) { return settled(s, "lab", State::closed); }) != nullptr);
    PULSA_CHECK(net.count("probe") == 2 && net.count("knock") == 0);
}

PULSA_TEST(service_network_change_voids_every_confirmation_and_probes_once) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::answered, ProbeOutcome::answered};
    Snapshots snapshots;
    pulsa::ServiceOptions options;
    options.settle = 100ms;
    pulsa::Service service{net, snapshots.observer(), options};
    pulsa::Site eager = lab("eager");
    eager.on_network_change = pulsa::NetworkChange::knock;
    eager.probe.reset();
    service.set_sites({lab(), eager});
    PULSA_CHECK(service.check("lab") == Accepted::yes);
    auto open = snapshots.wait([](const Snapshot& s) { return settled(s, "lab", State::open); });
    PULSA_CHECK(open != nullptr);
    std::uint64_t before = open ? open->revision : 0;

    service.network_changed();
    service.network_changed();  // a burst: still one probe
    auto voided = snapshots.wait([&](const Snapshot& s) {
        return s.revision > before && state_of(s, "lab") == State::unknown;
    });
    PULSA_CHECK(voided != nullptr);
    PULSA_CHECK(snapshots.wait([](const Snapshot& s) {
        return settled(s, "lab", State::open) && settled(s, "eager", State::sent);
    }) != nullptr);
    // "lab" was probed once more and knocked never; "eager" asked to be knocked, and was.
    PULSA_CHECK(net.count("probe") == 2);
    PULSA_CHECK(net.count("knock") == 3);
}

PULSA_TEST(service_stop_cancels_an_operation_between_two_steps) {
    FakeNetwork net;
    net.real_sleep = true;
    Snapshots snapshots;
    pulsa::Site slow = lab();
    slow.delay = 30s;
    slow.probe.reset();
    auto started = std::chrono::steady_clock::now();
    {
        pulsa::Service service{net, snapshots.observer()};
        service.set_sites({slow});
        PULSA_CHECK(service.open("lab") == Accepted::yes);
        PULSA_CHECK(snapshots.wait([](const Snapshot& s) { return state_of(s, "lab") == State::knocking; }) !=
                    nullptr);
    }
    PULSA_CHECK(std::chrono::steady_clock::now() - started < 5s);
    PULSA_CHECK(net.count("knock") == 1);
    auto last = snapshots.all().back();
    const pulsa::SiteView* site = last->find("lab");
    PULSA_CHECK(site && !site->busy && !site->operation && site->statuses.size() == 1 &&
                site->statuses.front().failure() == pulsa::Failure::cancelled);
}
