#include "pulsa/engine.hpp"

#include <ctime>
#include <format>
#include <utility>

namespace pulsa {
namespace {

std::string local_time(SystemTime at) {
    std::time_t t = std::chrono::system_clock::to_time_t(at);
    std::tm parts{};
#if defined(_WIN32)
    localtime_s(&parts, &t);
#else
    localtime_r(&t, &parts);
#endif
    return std::format("{:02}:{:02}:{:02}", parts.tm_hour, parts.tm_min, parts.tm_sec);
}

std::string_view family_name(Family family) {
    switch (family) {
        case Family::ipv4:
            return "IPv4";
        case Family::ipv6:
            return "IPv6";
        case Family::automatic:
            return "any family";
    }
    return "any family";
}

Failure failure_of(ProbeOutcome outcome) {
    return outcome == ProbeOutcome::refused ? Failure::probe_refused : Failure::probe_timed_out;
}

}  // namespace

std::string_view to_string(State state) {
    switch (state) {
        case State::unknown:
            return "unknown";
        case State::closed:
            return "closed";
        case State::checking:
            return "checking";
        case State::knocking:
            return "knocking";
        case State::verifying:
            return "verifying";
        case State::open:
            return "open";
        case State::sent:
            return "sent";
        case State::failed:
            return "failed";
    }
    return "unknown";
}

std::string_view to_string(Failure failure) {
    switch (failure) {
        case Failure::none:
            return "none";
        case Failure::resolution:
            return "resolution";
        case Failure::send:
            return "send";
        case Failure::probe_refused:
            return "probe refused";
        case Failure::probe_timed_out:
            return "probe timed out";
        case Failure::probe_error:
            return "probe error";
        case Failure::still_open:
            return "still open";
        case Failure::no_close:
            return "no close sequence";
        case Failure::cancelled:
            return "cancelled";
    }
    return "none";
}

std::optional<Confirmation> probe_confirms(const Address& address, const ProbeResult& result, SystemTime at) {
    if (result.outcome != ProbeOutcome::answered) {
        return std::nullopt;
    }
    return Confirmation{address, at};
}

Status Status::in_progress(State state, const Address& address) {
    Status status{state, address.family};
    status.address_ = address;
    return status;
}

Status Status::closed(const Address& address) { return in_progress(State::closed, address); }

Status Status::sent(const Address& address) { return in_progress(State::sent, address); }

Status Status::failed(Family family, std::optional<Address> address, Failure failure, std::string detail) {
    Status status{State::failed, family};
    status.address_ = address;
    status.failure_ = failure;
    status.detail_ = std::move(detail);
    return status;
}

Status Status::open(const Confirmation& confirmation, std::optional<std::chrono::milliseconds> open_for) {
    Status status{State::open, confirmation.address().family};
    status.address_ = confirmation.address();
    status.confirmed_at_ = confirmation.at();
    if (open_for) {
        status.estimated_until_ = confirmation.at() + *open_for;
    }
    return status;
}

std::string describe(const Status& status) {
    std::string via = status.address() ? to_string(*status.address()) : std::string{family_name(status.family())};
    switch (status.state()) {
        case State::unknown:
            return "unknown over " + std::string{family_name(status.family())};
        case State::checking:
            return "checking " + via;
        case State::knocking:
            return "knocking on " + via;
        case State::verifying:
            return "verifying " + via;
        case State::open: {
            std::string text = "open via " + via + ", confirmed by the probe at " + local_time(*status.confirmed_at());
            if (status.estimated_until()) {
                text += ", estimated until " + local_time(*status.estimated_until());
            }
            return text;
        }
        case State::closed:
            return "closed via " + via + ": the probe does not reach it";
        case State::sent:
            return "sent to " + via + "; the site has no probe, so it is not known to be open";
        case State::failed: {
            std::string text = "failed at " + std::string{to_string(status.failure())} + " (" + via + ")";
            if (!status.detail().empty()) {
                text += ": " + status.detail();
            }
            if (status.failure() == Failure::probe_refused || status.failure() == Failure::probe_timed_out) {
                text += "; the sequence went out, and a second try is worth making";
            }
            return text;
        }
    }
    return "unknown";
}

Engine::Engine(Network& network, Observer observer, ProbePolicy policy, std::stop_token stop)
    : network_(network), observer_(std::move(observer)), policy_(policy), stop_(std::move(stop)) {}

Status Engine::cancelled(const Site& site, Family family, std::optional<Address> address) {
    return report(site, Status::failed(family, address, Failure::cancelled, "stopped before the operation finished"));
}

std::vector<Status> Engine::check(const Site& site) { return run(site, Command::check); }

std::vector<Status> Engine::open(const Site& site, bool again) {
    return run(site, again ? Command::open_again : Command::open);
}

std::vector<Status> Engine::close(const Site& site) {
    if (site.close.empty()) {
        return {report(site, Status::failed(site.family, std::nullopt, Failure::no_close,
                                            "the site has no close sequence"))};
    }
    return run(site, Command::close);
}

Status Engine::report(const Site& site, Status status) {
    if (observer_) {
        observer_(site.name, status);
    }
    return status;
}

std::vector<std::pair<Family, std::optional<Address>>> Engine::targets(const Site& site, std::string& error) {
    std::vector<std::pair<Family, std::optional<Address>>> result;
    Family wanted = site.family;
    if (site.source_address) {
        auto source = parse_address(*site.source_address);
        if (!source) {
            error = "the source address is not a literal address";
            result.emplace_back(wanted, std::nullopt);
            return result;
        }
        if (wanted != Family::automatic && wanted != source->family) {
            error = "the source address is of another family than the site";
            result.emplace_back(wanted, std::nullopt);
            return result;
        }
        wanted = source->family;  // a source address fixes the family
    }
    auto resolved = network_.resolve(site.host);
    if (!resolved) {
        error = resolved.error();
        result.emplace_back(wanted, std::nullopt);
        return result;
    }
    // With auto, the first address of each family, one family after the other (section 3.2).
    for (const Address& address : *resolved) {
        if (wanted != Family::automatic && address.family != wanted) {
            continue;
        }
        bool seen = false;
        for (const auto& [family, pinned] : result) {
            seen = seen || family == address.family;
        }
        if (!seen) {
            result.emplace_back(address.family, address);
        }
    }
    if (result.empty()) {
        error = "the host has no " + std::string{family_name(wanted)} + " address";
        result.emplace_back(wanted, std::nullopt);
    }
    return result;
}

std::vector<Status> Engine::run(const Site& site, Command command) {
    std::vector<Status> statuses;
    std::string error;
    for (const auto& [family, address] : targets(site, error)) {
        if (stop_.stop_requested()) {
            statuses.push_back(cancelled(site, family, address));
            continue;
        }
        if (!address) {
            statuses.push_back(report(site, Status::failed(family, std::nullopt, Failure::resolution, error)));
            continue;
        }
        statuses.push_back(run_family(site, *address, command));
    }
    return statuses;
}

Status Engine::run_family(const Site& site, const Address& address, Command command) {
    std::optional<Address> source;
    if (site.source_address) {
        source = parse_address(*site.source_address);
    }
    auto now = [] { return std::chrono::system_clock::now(); };
    auto probe_once = [&] { return network_.probe(address, site.probe->port, source, site.probe->timeout); };

    // Every command probes first; check stops there.
    bool probe_first = site.probe && command != Command::open_again;
    if (command == Command::check && !site.probe) {
        return report(site, Status::unknown(address.family));
    }
    if (probe_first) {
        report(site, Status::in_progress(State::checking, address));
        ProbeResult result = probe_once();
        if (result.outcome == ProbeOutcome::error) {
            return report(site, Status::failed(address.family, address, Failure::probe_error, result.detail));
        }
        if (auto confirmation = probe_confirms(address, result, now())) {
            if (command != Command::close) {
                return report(site, Status::open(*confirmation, site.open_for));
            }
        } else if (command != Command::open) {
            return report(site, Status::closed(address));
        }
    }

    // The sequence, paced by the site's delay.
    const std::vector<Step>& steps = command == Command::close ? site.close : site.open;
    report(site, Status::in_progress(State::knocking, address));
    for (std::size_t i = 0; i < steps.size(); ++i) {
        if (i > 0 && site.delay.count() > 0 && !network_.sleep(site.delay, stop_)) {
            return cancelled(site, address.family, address);
        }
        if (stop_.stop_requested()) {
            return cancelled(site, address.family, address);
        }
        if (auto sent = network_.knock(address, steps[i], source, site.payload); !sent) {
            return report(site, Status::failed(address.family, address, Failure::send,
                                               "knock " + std::to_string(i + 1) + " of " +
                                                   std::to_string(steps.size()) + ": " + sent.error()));
        }
    }
    if (!site.probe) {
        return report(site, Status::sent(address));
    }

    // The probe is the only evidence (section 3.4).
    report(site, Status::in_progress(State::verifying, address));
    ProbeOutcome last = ProbeOutcome::timed_out;
    for (int attempt = 0; attempt < policy_.attempts; ++attempt) {
        if (attempt > 0 && !network_.sleep(policy_.pause, stop_)) {
            return cancelled(site, address.family, address);
        }
        if (stop_.stop_requested()) {
            return cancelled(site, address.family, address);
        }
        ProbeResult result = probe_once();
        if (result.outcome == ProbeOutcome::error) {
            return report(site, Status::failed(address.family, address, Failure::probe_error, result.detail));
        }
        auto confirmation = probe_confirms(address, result, now());
        if (command == Command::close) {
            if (!confirmation) {
                return report(site, Status::closed(address));
            }
        } else if (confirmation) {
            return report(site, Status::open(*confirmation, site.open_for));
        }
        last = result.outcome;
    }
    if (command == Command::close) {
        return report(site, Status::failed(address.family, address, Failure::still_open,
                                           "the probe still answers after the close sequence"));
    }
    return report(site, Status::failed(address.family, address, failure_of(last),
                                       "the probe did not answer after " + std::to_string(policy_.attempts) +
                                           " attempts"));
}

namespace {

int exit_code(const std::vector<Status>& statuses, State success) {
    if (statuses.empty()) {
        return kExitFailed;
    }
    bool any_sent = false;
    for (const Status& status : statuses) {
        if (status.state() == State::sent) {
            any_sent = true;
        } else if (status.state() != success) {
            return kExitFailed;
        }
    }
    return any_sent ? kExitSent : kExitConfirmed;
}

}  // namespace

int exit_code_for_open(const std::vector<Status>& statuses) { return exit_code(statuses, State::open); }

int exit_code_for_close(const std::vector<Status>& statuses) { return exit_code(statuses, State::closed); }

}  // namespace pulsa
