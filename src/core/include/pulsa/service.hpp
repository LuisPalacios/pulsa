// The core's own thread (design, section 3.1). The layers above call it without blocking and receive
// immutable snapshots of every site's state through one observer.
//
// - Commands are queued and run one at a time, in order, on the core's thread. A site takes one
//   command at a time: a command for a busy site is refused, and the snapshot says it is busy.
// - The observer runs on the core's thread, never under a lock, one call at a time, with revisions
//   that only grow. It must not throw, and what it reaches must outlive the Service: the destructor
//   can still call it while it stops. A tray hops to its UI thread before it touches a widget.
// - An open site with open_for is probed again when its estimate runs out (section 3.3).
// - network_changed() voids every confirmation: each site goes to unknown and, after a pause that
//   merges a burst of changes, is probed once, or knocked when it asks for that (section 3.5).
// - The destructor stops the thread. An operation in flight ends between two steps as
//   Failure::cancelled; a probe already running finishes first.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "pulsa/config.hpp"
#include "pulsa/engine.hpp"
#include "pulsa/net.hpp"

namespace pulsa {

// Opening and closing both start by checking the site. Keep the requested operation through every step.
enum class Operation : std::uint8_t { check, open, open_again, close };

// One site in a snapshot: one status per family it was last tried over, or one unknown status before.
struct SiteView {
    std::string name;
    std::vector<Status> statuses;
    bool busy = false;  // a command is queued or running
    std::optional<Operation> operation = std::nullopt;
};

struct Snapshot {
    std::uint64_t revision = 0;
    std::vector<SiteView> sites;  // in the order of set_sites

    const SiteView* find(std::string_view name) const;
};

using SnapshotObserver = std::function<void(std::shared_ptr<const Snapshot>)>;

struct ServiceOptions {
    ProbePolicy probe;
    // How long a network change waits before probing, so that a burst of changes probes once.
    std::chrono::milliseconds settle{1000};
};

// Whether a command was queued, or why not.
enum class Accepted : std::uint8_t { yes, unknown_site, busy, no_close };

std::string_view to_string(Accepted accepted);

class Service {
public:
    Service(Network& network, SnapshotObserver observer, ServiceOptions options = {});
    ~Service();
    Service(const Service&) = delete;
    Service& operator=(const Service&) = delete;

    // Replaces the sites. A site whose definition did not change keeps its state; a new or changed
    // one starts unknown, and what an operation on its old definition finds is dropped.
    void set_sites(std::vector<Site> sites);

    Accepted check(std::string_view site);
    Accepted open(std::string_view site, bool again = false);
    Accepted close(std::string_view site);

    // The local network changed or the machine woke up.
    void network_changed();

    // The current state, including commands accepted since the last observer notification.
    std::shared_ptr<const Snapshot> snapshot() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace pulsa
