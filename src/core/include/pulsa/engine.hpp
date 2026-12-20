// The knock engine and the state machine of a site (design, sections 3.2 to 3.4).
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "pulsa/config.hpp"
#include "pulsa/net.hpp"

namespace pulsa {

enum class State : std::uint8_t { unknown, closed, checking, knocking, verifying, open, sent, failed };

// Where an operation failed. Only probe_refused and probe_timed_out mean that the sequence went out.
enum class Failure : std::uint8_t {
    none,
    resolution,       // the host has no address of the family asked for
    send,             // the system refused a knock
    probe_refused,    // after the sequence, the probe was refused to the end
    probe_timed_out,  // after the sequence, the probe went unanswered to the end
    probe_error,      // the probe could not run
    still_open,       // after the close sequence, the probe still answered
    no_close,         // close was asked of a site without a close sequence
    cancelled,        // the operation was stopped before it finished; part of the sequence may have gone out
};

std::string_view to_string(State state);
std::string_view to_string(Failure failure);

using SystemTime = std::chrono::system_clock::time_point;

// Proof that a probe answered. Only probe_confirms() makes one, and only a Confirmation makes a
// Status open: no other path to "open" can be written (design, section 3.3).
class Confirmation {
public:
    const Address& address() const { return address_; }
    SystemTime at() const { return at_; }

private:
    Confirmation(Address address, SystemTime at) : address_(address), at_(at) {}
    friend std::optional<Confirmation> probe_confirms(const Address& address, const ProbeResult& result, SystemTime at);

    Address address_;
    SystemTime at_;
};

std::optional<Confirmation> probe_confirms(const Address& address, const ProbeResult& result, SystemTime at);

// The state of one site over one family.
class Status {
public:
    static Status unknown(Family family) { return Status{State::unknown, family}; }
    static Status in_progress(State state, const Address& address);  // checking, knocking or verifying
    static Status closed(const Address& address);
    static Status sent(const Address& address);
    static Status failed(Family family, std::optional<Address> address, Failure failure, std::string detail);
    static Status open(const Confirmation& confirmation, std::optional<std::chrono::milliseconds> open_for);

    State state() const { return state_; }
    Family family() const { return family_; }
    const std::optional<Address>& address() const { return address_; }
    Failure failure() const { return failure_; }
    const std::string& detail() const { return detail_; }
    const std::optional<SystemTime>& confirmed_at() const { return confirmed_at_; }
    // With open_for, when the allowance is estimated to run out. An estimate, never a fact.
    const std::optional<SystemTime>& estimated_until() const { return estimated_until_; }

private:
    Status(State state, Family family) : state_(state), family_(family) {}

    State state_;
    Family family_;
    std::optional<Address> address_;
    Failure failure_ = Failure::none;
    std::string detail_;
    std::optional<SystemTime> confirmed_at_;
    std::optional<SystemTime> estimated_until_;
};

// One line for a person: "open via 192.0.2.10 (confirmed by the probe)".
std::string describe(const Status& status);

// Receives every state change, in order: the site's name and its new status for one family.
using Observer = std::function<void(std::string_view site, const Status& status)>;

struct ProbePolicy {
    // After a sequence, the probe retries because the firewall rule may not be in place yet (section 3.4).
    int attempts = 5;
    std::chrono::milliseconds pause{500};
};

class Engine {
public:
    // A stop request ends the operation between two steps, as Failure::cancelled; a probe or a knock
    // already running finishes first, so the wait is at most one probe's timeout.
    explicit Engine(Network& network, Observer observer = {}, ProbePolicy policy = {}, std::stop_token stop = {});

    // Probes each family once and sends nothing.
    std::vector<Status> check(const Site& site);

    // Probes first and sends nothing to a site that answers, unless again is set; otherwise sends the
    // open sequence and probes until the site answers or the attempts run out.
    std::vector<Status> open(const Site& site, bool again = false);

    // Probes first and sends nothing to a site that does not answer; otherwise sends the close sequence
    // and probes until the site stops answering. The site must have a close sequence.
    std::vector<Status> close(const Site& site);

private:
    enum class Command : std::uint8_t { check, open, open_again, close };

    std::vector<Status> run(const Site& site, Command command);
    Status run_family(const Site& site, const Address& address, Command command);
    // The addresses to use, one per family; an empty address list means the family has none.
    std::vector<std::pair<Family, std::optional<Address>>> targets(const Site& site, std::string& error);
    Status report(const Site& site, Status status);
    Status cancelled(const Site& site, Family family, std::optional<Address> address);

    Network& network_;
    Observer observer_;
    ProbePolicy policy_;
    std::stop_token stop_;
};

// Exit codes of the CLI (design, section 3.1): a site without a probe ends in "sent", which is
// neither success nor failure.
inline constexpr int kExitConfirmed = 0;
inline constexpr int kExitFailed = 1;
inline constexpr int kExitUsage = 2;
inline constexpr int kExitSent = 3;

// The exit code of an open: confirmed only when every family it tried is open.
int exit_code_for_open(const std::vector<Status>& statuses);
// The exit code of a close: confirmed only when every family it tried is closed.
int exit_code_for_close(const std::vector<Status>& statuses);

}  // namespace pulsa
