// The state machine of design section 3.3 over a fake network: what goes out, and what a site becomes.
// Every example is synthetic: documentation addresses and invented ports.
#include <deque>
#include <string>
#include <vector>

#include "fake_network.hpp"
#include "harness.hpp"
#include "pulsa/engine.hpp"

using namespace std::chrono_literals;
using pulsa::Family;
using pulsa::Failure;
using pulsa::ProbeOutcome;
using pulsa::State;
using pulsa::test::FakeNetwork;
using pulsa::test::v4;

namespace {

pulsa::Site site_with_probe() {
    pulsa::Site site;
    site.name = "lab";
    site.host = "lab.example.org";
    site.open = {{7000, pulsa::Protocol::udp}, {8000, pulsa::Protocol::tcp}, {9000, pulsa::Protocol::udp}};
    site.close = {{9100, pulsa::Protocol::udp}};
    site.delay = 200ms;
    site.payload = {std::byte{0}};
    site.probe = pulsa::Probe{22, 2s};
    return site;
}

struct Recorder {
    std::vector<State> states;
    pulsa::Observer observer() {
        return [this](std::string_view, const pulsa::Status& status) { states.push_back(status.state()); };
    }
};

}  // namespace

PULSA_TEST(open_on_a_site_that_answers_sends_nothing) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::answered};
    Recorder rec;
    pulsa::Engine engine{net, rec.observer()};
    auto statuses = engine.open(site_with_probe());
    PULSA_CHECK(statuses.size() == 1 && statuses[0].state() == State::open);
    PULSA_CHECK(net.count("knock") == 0);
    PULSA_CHECK((rec.states == std::vector{State::checking, State::open}));
    PULSA_CHECK(pulsa::exit_code_for_open(statuses) == pulsa::kExitConfirmed);
}

PULSA_TEST(open_knocks_in_order_with_the_delay_and_confirms) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::timed_out, ProbeOutcome::timed_out, ProbeOutcome::answered};
    Recorder rec;
    pulsa::Engine engine{net, rec.observer()};
    auto statuses = engine.open(site_with_probe());
    PULSA_CHECK(statuses.size() == 1 && statuses[0].state() == State::open);
    PULSA_CHECK(statuses[0].confirmed_at().has_value());
    std::vector<std::string> expected{
        "probe 22 192.0.2.10",
        "knock 7000/udp 192.0.2.10 payload 1",
        "sleep 200ms",
        "knock 8000/tcp 192.0.2.10 payload 1",
        "sleep 200ms",
        "knock 9000/udp 192.0.2.10 payload 1",
        "probe 22 192.0.2.10",
        "sleep 500ms",
        "probe 22 192.0.2.10",
    };
    PULSA_CHECK(net.log == expected);
    PULSA_CHECK((rec.states == std::vector{State::checking, State::knocking, State::verifying, State::open}));
}

PULSA_TEST(open_without_a_probe_ends_in_sent_never_open) {
    FakeNetwork net;
    pulsa::Site site = site_with_probe();
    site.probe.reset();
    Recorder rec;
    pulsa::Engine engine{net, rec.observer()};
    auto statuses = engine.open(site);
    PULSA_CHECK(statuses.size() == 1 && statuses[0].state() == State::sent);
    PULSA_CHECK(net.count("knock") == 3 && net.count("probe") == 0);
    PULSA_CHECK((rec.states == std::vector{State::knocking, State::sent}));
    PULSA_CHECK(pulsa::exit_code_for_open(statuses) == pulsa::kExitSent);
}

PULSA_TEST(a_probe_that_never_answers_fails_and_says_where) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::refused, ProbeOutcome::refused, ProbeOutcome::refused, ProbeOutcome::refused,
                  ProbeOutcome::refused, ProbeOutcome::refused};
    pulsa::Engine engine{net};
    auto statuses = engine.open(site_with_probe());
    PULSA_CHECK(statuses.size() == 1 && statuses[0].state() == State::failed);
    PULSA_CHECK(statuses[0].failure() == Failure::probe_refused);
    PULSA_CHECK(net.count("probe") == 1 + 5);
    PULSA_CHECK(pulsa::describe(statuses[0]).find("second try") != std::string::npos);
    PULSA_CHECK(pulsa::exit_code_for_open(statuses) == pulsa::kExitFailed);

    FakeNetwork silent;
    auto timed_out = pulsa::Engine{silent}.open(site_with_probe());
    PULSA_CHECK(timed_out.size() == 1 && timed_out[0].failure() == Failure::probe_timed_out);
}

PULSA_TEST(a_refused_knock_stops_the_sequence) {
    FakeNetwork net;
    net.fail_knock_at = 1;
    pulsa::Engine engine{net};
    auto statuses = engine.open(site_with_probe());
    PULSA_CHECK(statuses.size() == 1 && statuses[0].failure() == Failure::send);
    PULSA_CHECK(net.count("knock") == 2);
    PULSA_CHECK(net.count("probe") == 1);  // the first probe only
    PULSA_CHECK(statuses[0].detail().starts_with("knock 2 of 3"));
}

PULSA_TEST(a_resolution_failure_sends_nothing) {
    FakeNetwork net;
    net.resolve_error = "no such host";
    pulsa::Engine engine{net};
    auto statuses = engine.open(site_with_probe());
    PULSA_CHECK(statuses.size() == 1 && statuses[0].failure() == Failure::resolution);
    PULSA_CHECK(net.log.empty());

    FakeNetwork only_v4;
    pulsa::Site v6_site = site_with_probe();
    v6_site.family = Family::ipv6;
    auto none = pulsa::Engine{only_v4}.open(v6_site);
    PULSA_CHECK(none.size() == 1 && none[0].failure() == Failure::resolution && none[0].family() == Family::ipv6);
    PULSA_CHECK(only_v4.log.empty());
}

PULSA_TEST(auto_runs_the_whole_sequence_once_per_family) {
    FakeNetwork net;
    net.addresses = {v4("192.0.2.10"), v4("192.0.2.11"), *pulsa::parse_address("2001:db8::10")};
    net.probes = {ProbeOutcome::timed_out, ProbeOutcome::answered, ProbeOutcome::timed_out, ProbeOutcome::answered};
    pulsa::Engine engine{net};
    auto statuses = engine.open(site_with_probe());
    PULSA_CHECK(statuses.size() == 2);
    if (statuses.size() != 2) {
        return;
    }
    PULSA_CHECK(statuses[0].family() == Family::ipv4 && statuses[0].state() == State::open);
    PULSA_CHECK(statuses[1].family() == Family::ipv6 && statuses[1].state() == State::open);
    PULSA_CHECK(net.count("knock 7000/udp 192.0.2.10") == 1);
    PULSA_CHECK(net.count("knock 7000/udp 2001:db8::10") == 1);
    PULSA_CHECK(net.count("knock 7000/udp 192.0.2.11") == 0);  // the first address of each family only

    pulsa::Site v4_site = site_with_probe();
    v4_site.family = Family::ipv4;
    FakeNetwork net4;
    net4.addresses = net.addresses;
    net4.probes = {ProbeOutcome::answered};
    PULSA_CHECK(pulsa::Engine{net4}.open(v4_site).size() == 1);
}

PULSA_TEST(open_is_confirmed_only_when_every_family_is) {
    FakeNetwork net;
    net.addresses = {v4("192.0.2.10"), *pulsa::parse_address("2001:db8::10")};
    net.probes = {ProbeOutcome::answered, ProbeOutcome::timed_out};  // IPv6 then never answers
    auto statuses = pulsa::Engine{net}.open(site_with_probe());
    PULSA_CHECK(statuses.size() == 2);
    PULSA_CHECK(pulsa::exit_code_for_open(statuses) == pulsa::kExitFailed);
}

PULSA_TEST(a_source_address_is_used_and_fixes_the_family) {
    FakeNetwork net;
    net.addresses = {*pulsa::parse_address("2001:db8::10"), v4("192.0.2.10")};
    net.probes = {ProbeOutcome::timed_out, ProbeOutcome::answered};
    pulsa::Site site = site_with_probe();
    site.source_address = "192.0.2.99";
    auto statuses = pulsa::Engine{net}.open(site);
    PULSA_CHECK(statuses.size() == 1 && statuses[0].family() == Family::ipv4);
    PULSA_CHECK(net.count("knock 7000/udp 192.0.2.10 from 192.0.2.99") == 1);

    pulsa::Site mismatch = site_with_probe();
    mismatch.family = Family::ipv6;
    mismatch.source_address = "192.0.2.99";
    FakeNetwork untouched;
    auto refused = pulsa::Engine{untouched}.open(mismatch);
    PULSA_CHECK(refused.size() == 1 && refused[0].failure() == Failure::resolution);
    PULSA_CHECK(untouched.log.empty());
}

PULSA_TEST(again_knocks_even_when_the_site_answers) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::answered};
    auto statuses = pulsa::Engine{net}.open(site_with_probe(), true);
    PULSA_CHECK(statuses.size() == 1 && statuses[0].state() == State::open);
    PULSA_CHECK(net.log.front().starts_with("knock"));
    PULSA_CHECK(net.count("knock") == 3);
}

PULSA_TEST(close_is_confirmed_by_a_failing_probe) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::answered, ProbeOutcome::answered, ProbeOutcome::refused};
    Recorder rec;
    auto statuses = pulsa::Engine{net, rec.observer()}.close(site_with_probe());
    PULSA_CHECK(statuses.size() == 1 && statuses[0].state() == State::closed);
    PULSA_CHECK(net.count("knock 9100/udp") == 1 && net.count("knock 7000") == 0);
    PULSA_CHECK((rec.states == std::vector{State::checking, State::knocking, State::verifying, State::closed}));
    PULSA_CHECK(pulsa::exit_code_for_close(statuses) == pulsa::kExitConfirmed);

    FakeNetwork closed;
    closed.probes = {ProbeOutcome::refused};
    auto nothing = pulsa::Engine{closed}.close(site_with_probe());
    PULSA_CHECK(nothing.size() == 1 && nothing[0].state() == State::closed && closed.count("knock") == 0);

    FakeNetwork stubborn;
    stubborn.probes = std::deque<ProbeOutcome>(10, ProbeOutcome::answered);
    auto still = pulsa::Engine{stubborn}.close(site_with_probe());
    PULSA_CHECK(still.size() == 1 && still[0].failure() == Failure::still_open);
    PULSA_CHECK(pulsa::exit_code_for_close(still) == pulsa::kExitFailed);

    pulsa::Site no_close = site_with_probe();
    no_close.close.clear();
    FakeNetwork untouched;
    auto refused = pulsa::Engine{untouched}.close(no_close);
    PULSA_CHECK(refused.size() == 1 && refused[0].failure() == Failure::no_close && untouched.log.empty());
}

PULSA_TEST(check_probes_once_and_sends_nothing) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::refused};
    auto statuses = pulsa::Engine{net}.check(site_with_probe());
    PULSA_CHECK(statuses.size() == 1 && statuses[0].state() == State::closed);
    PULSA_CHECK(net.log == std::vector<std::string>{"probe 22 192.0.2.10"});

    pulsa::Site no_probe = site_with_probe();
    no_probe.probe.reset();
    FakeNetwork quiet;
    auto unknown = pulsa::Engine{quiet}.check(no_probe);
    PULSA_CHECK(unknown.size() == 1 && unknown[0].state() == State::unknown && quiet.log.empty());

    FakeNetwork broken;
    broken.probes = {ProbeOutcome::error};
    auto error = pulsa::Engine{broken}.check(site_with_probe());
    PULSA_CHECK(error.size() == 1 && error[0].failure() == Failure::probe_error && error[0].detail() == "no route");
}

PULSA_TEST(open_for_gives_an_estimate_from_the_confirmation) {
    FakeNetwork net;
    net.probes = {ProbeOutcome::answered};
    pulsa::Site site = site_with_probe();
    site.open_for = 8h;
    auto statuses = pulsa::Engine{net}.open(site);
    PULSA_CHECK(statuses.size() == 1 && statuses[0].estimated_until().has_value());
    if (statuses.size() == 1 && statuses[0].estimated_until() && statuses[0].confirmed_at()) {
        PULSA_CHECK(*statuses[0].estimated_until() - *statuses[0].confirmed_at() == 8h);
    }
}

PULSA_TEST(only_an_answered_probe_confirms) {
    auto address = v4("192.0.2.10");
    auto now = std::chrono::system_clock::now();
    PULSA_CHECK(pulsa::probe_confirms(address, {ProbeOutcome::answered, {}}, now).has_value());
    PULSA_CHECK(!pulsa::probe_confirms(address, {ProbeOutcome::refused, {}}, now).has_value());
    PULSA_CHECK(!pulsa::probe_confirms(address, {ProbeOutcome::timed_out, {}}, now).has_value());
    PULSA_CHECK(!pulsa::probe_confirms(address, {ProbeOutcome::error, {}}, now).has_value());
}

PULSA_TEST(a_stop_request_cancels_between_two_steps) {
    FakeNetwork before;
    std::stop_source stopped;
    stopped.request_stop();
    auto none = pulsa::Engine{before, {}, {}, stopped.get_token()}.open(site_with_probe());
    PULSA_CHECK(none.size() == 1 && none[0].failure() == Failure::cancelled && before.count("knock") == 0);

    // A stop during the sequence: the knocks before it went out, the rest did not.
    FakeNetwork during;
    std::stop_source source;
    int probes = 0;
    during.before_probe = [&] {
        if (++probes == 1) {
            return;
        }
        source.request_stop();
    };
    pulsa::Site site = site_with_probe();
    auto cancelled = pulsa::Engine{during, {}, {}, source.get_token()}.open(site);
    PULSA_CHECK(cancelled.size() == 1 && cancelled[0].state() == State::failed);
    PULSA_CHECK(cancelled[0].failure() == Failure::cancelled);
    PULSA_CHECK(during.count("knock") == 3 && during.count("probe") == 2);
}
