// The loader of design section 4.3: what it accepts, what it refuses, and where it says the problem is.
// Every example is synthetic: documentation addresses and invented ports.
#include <filesystem>
#include <fstream>
#include <string>

#include "harness.hpp"
#include "pulsa/config.hpp"

using namespace std::chrono_literals;
using pulsa::Origin;

namespace {

pulsa::Config load_ok(std::string_view text, Origin origin = Origin::local) {
    auto config = pulsa::load_config(text, "test.yaml", origin);
    if (!config) {
        pulsa::test::fail(pulsa::to_string(config.error()));
        return {};
    }
    return *config;
}

pulsa::ConfigError load_error(std::string_view text, Origin origin = Origin::local) {
    auto config = pulsa::load_config(text, "test.yaml", origin);
    if (config) {
        pulsa::test::fail("the file was accepted");
        return {};
    }
    return config.error();
}

bool contains(std::string_view text, std::string_view part) { return text.find(part) != std::string_view::npos; }

const char* const kSite = R"(version: 1
sites:
  - name: lab
    host: 192.0.2.10
    open:
      - 7000/tcp
)";

}  // namespace

// The fixtures that tests/schema/check_schema.py also checks against the JSON Schema: the loader and
// the schema must agree on them. A name that starts with "remote-" is a remote file.
PULSA_TEST(fixtures_agree_with_their_folder) {
    std::size_t seen = 0;
    for (std::string_view folder : {"valid", "invalid"}) {
        for (const auto& item : std::filesystem::directory_iterator{std::filesystem::path{PULSA_TEST_DATA} / folder}) {
            if (item.path().extension() != ".yaml") {
                continue;
            }
            ++seen;
            std::string name = item.path().filename().string();
            Origin origin = name.starts_with("remote-") ? Origin::remote : Origin::local;
            auto config = pulsa::load_config_file(item.path(), origin);
            if (folder == "valid" && !config) {
                pulsa::test::fail(name + ": refused: " + pulsa::to_string(config.error()));
            }
            if (folder == "invalid" && config) {
                pulsa::test::fail(name + ": accepted");
            }
        }
    }
    PULSA_CHECK(seen >= 4);
}

PULSA_TEST(example_of_the_design_loads) {
    auto config = pulsa::load_config_file(std::filesystem::path{PULSA_TEST_DATA} / "valid" / "example.yaml", Origin::local);
    PULSA_CHECK(config.has_value());
    if (!config) {
        return;
    }
    PULSA_CHECK(config->version == 1);
    PULSA_CHECK(config->sources.size() == 1);
    PULSA_CHECK(config->sites.size() == 2);
    const pulsa::Source& source = config->sources[0];
    PULSA_CHECK(source.type == pulsa::SourceType::github);
    PULSA_CHECK(source.host == "github.com");
    PULSA_CHECK(source.account == "example-user");
    PULSA_CHECK(source.repo == "example-user/knock-config");
    PULSA_CHECK(source.ref == "main");

    const pulsa::Site& home = config->sites[0];
    PULSA_CHECK(home.name == "home-ssh");
    PULSA_CHECK(home.host == "gateway.example.org");
    PULSA_CHECK(home.open.size() == 4);
    PULSA_CHECK((home.open[1] == pulsa::Step{8000, pulsa::Protocol::tcp}));
    PULSA_CHECK(home.close.size() == 2);
    PULSA_CHECK(home.delay == 300ms);
    PULSA_CHECK(home.family == pulsa::Family::automatic);
    PULSA_CHECK(home.open_for == std::optional{std::chrono::milliseconds{8h}});
    PULSA_CHECK(home.probe.has_value() && home.probe->port == 2222 && home.probe->timeout == 2s);
    PULSA_CHECK(home.payload.size() == 1 && home.payload[0] == std::byte{0});

    const pulsa::Site& lab = config->sites[1];
    PULSA_CHECK(lab.family == pulsa::Family::ipv4);
    PULSA_CHECK(lab.delay == 100ms);
    PULSA_CHECK(lab.close.empty());
    PULSA_CHECK(lab.probe.has_value() && lab.probe->timeout == 2s);
}

PULSA_TEST(defaults_apply_and_a_site_overrides_them) {
    auto config = load_ok(R"(version: 1
defaults:
  delay: 250ms
  family: ipv6
  payload: "abcd"
  on_network_change: knock
sites:
  - name: a
    host: 2001:db8::10
    open: [7000/udp]
  - name: b
    host: host.example.org
    open: [7000/udp]
    delay: 1s
    family: ipv4
    payload: ""
    on_network_change: probe
)");
    PULSA_CHECK(config.sites.size() == 2);
    if (config.sites.size() != 2) {
        return;
    }
    PULSA_CHECK(config.sites[0].delay == 250ms);
    PULSA_CHECK(config.sites[0].family == pulsa::Family::ipv6);
    PULSA_CHECK(config.sites[0].payload.size() == 2 && config.sites[0].payload[0] == std::byte{0xab});
    PULSA_CHECK(config.sites[0].on_network_change == pulsa::NetworkChange::knock);
    PULSA_CHECK(config.sites[1].delay == 1s);
    PULSA_CHECK(config.sites[1].family == pulsa::Family::ipv4);
    PULSA_CHECK(config.sites[1].payload.empty());
    PULSA_CHECK(config.sites[1].on_network_change == pulsa::NetworkChange::probe);
}

PULSA_TEST(version_is_required_and_checked) {
    PULSA_CHECK(load_error("sites: []\n").key == "version");
    PULSA_CHECK(contains(load_error("version: 0\n").message, "from 1"));
    PULSA_CHECK(contains(load_error("version: one\n").message, "whole number"));
    auto newer = load_error("version: 2\nsomething_new: true\n");
    PULSA_CHECK(newer.key == "version");
    PULSA_CHECK(contains(newer.message, "version 2"));
}

PULSA_TEST(unknown_keys_are_refused_where_they_are) {
    auto error = load_error(R"(version: 1
sites:
  - name: lab
    host: 192.0.2.10
    prot: udp
    open: [7000/tcp]
)");
    PULSA_CHECK(error.key == "sites[0].prot");
    PULSA_CHECK(error.line == 5 && error.column == 5);
    PULSA_CHECK(contains(pulsa::to_string(error), "test.yaml:5:5: sites[0].prot: unknown key"));
}

PULSA_TEST(keys_starting_with_x_are_tolerated) {
    auto config = load_ok(R"(version: 1
x-note: anything at all
sites:
  - name: lab
    host: 192.0.2.10
    x-owner: someone
    open: [7000/tcp]
)");
    PULSA_CHECK(config.sites.size() == 1);
}

PULSA_TEST(a_duplicate_key_is_refused_at_the_second_one) {
    auto error = load_error(R"(version: 1
sites:
  - name: lab
    host: 192.0.2.10
    open: [7000/tcp]
    host: 192.0.2.11
)");
    PULSA_CHECK(error.key == "host");
    PULSA_CHECK(error.line == 6);
}

PULSA_TEST(the_plain_subset_is_enforced) {
    PULSA_CHECK(contains(load_error("version: 1\na: &x 1\nb: *x\n").message, "anchors"));
    PULSA_CHECK(contains(load_error("version: !!int 1\n").message, "tags"));
    PULSA_CHECK(contains(load_error("version: 1\n---\nversion: 1\n").message, "one document"));
    PULSA_CHECK(contains(load_error("version: 1\n<<: {a: 1}\n").message, "unknown key"));
    PULSA_CHECK(contains(load_error("version: 1\n? [a]\n: 1\n").message, "key must be text"));
}

PULSA_TEST(depth_and_size_are_bounded) {
    std::string deep = "version: 1\nx-deep: ";
    for (int i = 0; i < 9; ++i) {
        deep += "[";
    }
    for (int i = 0; i < 9; ++i) {
        deep += "]";
    }
    deep += "\n";
    PULSA_CHECK(contains(load_error(deep).message, "nests deeper"));

    std::string big = "version: 1\nx-pad: \"" + std::string(pulsa::kMaxFileBytes, 'a') + "\"\n";
    PULSA_CHECK(contains(load_error(big).message, "256 KiB"));

    auto file = std::filesystem::temp_directory_path() / "pulsa-test-oversize.yaml";
    {
        std::ofstream out(file, std::ios::binary);
        out << big;
    }
    auto from_file = pulsa::load_config_file(file, Origin::local);
    PULSA_CHECK(!from_file && contains(from_file.error().message, "256 KiB"));
    std::filesystem::remove(file);
}

PULSA_TEST(empty_and_wrongly_shaped_files_are_refused) {
    PULSA_CHECK(contains(load_error("").message, "empty"));
    PULSA_CHECK(contains(load_error("- a\n- b\n").message, "map of keys"));
    PULSA_CHECK(contains(load_error("version: 1\nsites: lab\n").message, "list"));
    PULSA_CHECK(contains(load_error("version: [1\n").message, "not valid YAML"));
}

PULSA_TEST(steps_are_written_with_their_protocol) {
    PULSA_CHECK((pulsa::parse_step("7000/udp") == pulsa::Step{7000, pulsa::Protocol::udp}));
    PULSA_CHECK((pulsa::parse_step("1/tcp") == pulsa::Step{1, pulsa::Protocol::tcp}));
    PULSA_CHECK((pulsa::parse_step("65535/tcp").has_value()));
    PULSA_CHECK(!pulsa::parse_step("7000").has_value());
    PULSA_CHECK(!pulsa::parse_step("7000/UDP").has_value());
    PULSA_CHECK(!pulsa::parse_step("0/tcp").has_value());
    PULSA_CHECK(!pulsa::parse_step("65536/tcp").has_value());
    PULSA_CHECK(!pulsa::parse_step("+7000/tcp").has_value());
    PULSA_CHECK(!pulsa::parse_step("7000/tcp/udp").has_value());
    PULSA_CHECK(pulsa::to_string(pulsa::Step{7000, pulsa::Protocol::udp}) == "7000/udp");
}

PULSA_TEST(durations_carry_a_unit) {
    PULSA_CHECK(pulsa::parse_duration("200ms") == std::optional{std::chrono::milliseconds{200}});
    PULSA_CHECK(pulsa::parse_duration("2s") == std::optional{std::chrono::milliseconds{2000}});
    PULSA_CHECK(pulsa::parse_duration("3m") == std::optional{std::chrono::milliseconds{180'000}});
    PULSA_CHECK(pulsa::parse_duration("8h") == std::optional{std::chrono::milliseconds{8h}});
    PULSA_CHECK(!pulsa::parse_duration("200").has_value());
    PULSA_CHECK(!pulsa::parse_duration("1.5s").has_value());
    PULSA_CHECK(!pulsa::parse_duration("-1s").has_value());
    PULSA_CHECK(!pulsa::parse_duration("1d").has_value());
    PULSA_CHECK(!pulsa::parse_duration("s").has_value());
    PULSA_CHECK(!pulsa::parse_duration("99999999999999999999h").has_value());
    PULSA_CHECK(pulsa::to_string(std::chrono::milliseconds{8h}) == "8h");
    PULSA_CHECK(pulsa::to_string(std::chrono::milliseconds{1500}) == "1500ms");
}

PULSA_TEST(bounds_on_durations) {
    std::string base = "version: 1\nsites:\n  - name: lab\n    host: 192.0.2.10\n    open: [7000/tcp]\n";
    PULSA_CHECK(load_error(base + "    delay: 61s\n").key == "sites[0].delay");
    PULSA_CHECK(load_error(base + "    open_for: 0s\n").key == "sites[0].open_for");
    PULSA_CHECK(load_error(base + "    probe: {type: tcp, port: 22, timeout: 50ms}\n").key == "sites[0].probe.timeout");
    PULSA_CHECK(load_ok(base + "    delay: 0ms\n").sites.size() == 1);
}

PULSA_TEST(sequences_have_one_to_32_steps) {
    std::string base = "version: 1\nsites:\n  - name: lab\n    host: 192.0.2.10\n";
    PULSA_CHECK(load_error(base).key == "sites[0].open");
    PULSA_CHECK(load_error(base + "    open: []\n").key == "sites[0].open");
    std::string many = base + "    open:\n";
    for (int i = 0; i < 33; ++i) {
        many += "      - " + std::to_string(7000 + i) + "/udp\n";
    }
    PULSA_CHECK(contains(load_error(many).message, "1 to 32"));
    auto bad = load_error(base + "    open: [7000/tcp, 7001/xyz]\n");
    PULSA_CHECK(bad.key == "sites[0].open[1]");
}

PULSA_TEST(errors_never_repeat_a_value) {
    auto bad_step = load_error("version: 1\nsites:\n  - name: lab\n    host: 192.0.2.10\n    open: [7123/xyz]\n");
    PULSA_CHECK(!contains(pulsa::to_string(bad_step), "7123"));
    auto bad_host = load_error("version: 1\nsites:\n  - name: lab\n    host: secret host\n    open: [7000/tcp]\n");
    PULSA_CHECK(!contains(pulsa::to_string(bad_host), "secret"));
    auto bad_payload = load_error("version: 1\nsites:\n  - name: lab\n    host: 192.0.2.10\n    open: [7000/udp]\n    payload: \"c0ffeez\"\n");
    PULSA_CHECK(!contains(pulsa::to_string(bad_payload), "c0ffee"));
}

PULSA_TEST(probe_needs_a_type_and_a_port) {
    std::string base = "version: 1\nsites:\n  - name: lab\n    host: 192.0.2.10\n    open: [7000/tcp]\n";
    PULSA_CHECK(load_error(base + "    probe: {port: 22}\n").key == "sites[0].probe.type");
    PULSA_CHECK(load_error(base + "    probe: {type: http, port: 22}\n").key == "sites[0].probe.type");
    PULSA_CHECK(load_error(base + "    probe: {type: tcp}\n").key == "sites[0].probe.port");
    PULSA_CHECK(load_error(base + "    probe: {type: tcp, port: 0}\n").key == "sites[0].probe.port");
    PULSA_CHECK(load_error(base + "    probe: {type: tcp, port: 22, retries: 3}\n").key == "sites[0].probe.retries");
}

PULSA_TEST(names_and_hosts) {
    PULSA_CHECK(pulsa::is_valid_name("home-ssh_1.a"));
    PULSA_CHECK(!pulsa::is_valid_name("team/lab"));
    PULSA_CHECK(!pulsa::is_valid_name(""));
    PULSA_CHECK(!pulsa::is_valid_name(std::string(65, 'a')));
    PULSA_CHECK(pulsa::is_valid_host("gateway.example.org"));
    PULSA_CHECK(pulsa::is_valid_host("192.0.2.10"));
    PULSA_CHECK(pulsa::is_valid_host("2001:db8::10"));
    PULSA_CHECK(!pulsa::is_valid_host("bad host"));
    PULSA_CHECK(!pulsa::is_valid_host("-bad.example.org"));
    PULSA_CHECK(!pulsa::is_valid_host("a..example.org"));
    PULSA_CHECK(!pulsa::is_valid_host("[2001:db8::10]"));
    PULSA_CHECK(pulsa::is_ip_literal("192.0.2.1"));
    PULSA_CHECK(!pulsa::is_ip_literal("192.0.2"));
    PULSA_CHECK(!pulsa::is_ip_literal("192.0.2.256"));
    PULSA_CHECK(!pulsa::is_ip_literal("192.0.2.01"));
    PULSA_CHECK(pulsa::is_ip_literal("2001:db8::1"));
    PULSA_CHECK(!pulsa::is_ip_literal("2001::db8::1"));

    auto twice = load_error(R"(version: 1
sites:
  - name: lab
    host: 192.0.2.10
    open: [7000/tcp]
  - name: lab
    host: 192.0.2.11
    open: [7000/tcp]
)");
    PULSA_CHECK(twice.key == "sites[1].name");
    PULSA_CHECK(twice.line == 6);
}

PULSA_TEST(words_that_yaml_1_1_reads_as_booleans_stay_text) {
    auto config = load_ok("version: 1\nsites:\n  - name: no\n    host: on\n    open: [7000/tcp]\n");
    PULSA_CHECK(config.sites.size() == 1 && config.sites[0].name == "no" && config.sites[0].host == "on");
}

PULSA_TEST(payload_is_hexadecimal) {
    std::string base = "version: 1\nsites:\n  - name: lab\n    host: 192.0.2.10\n    open: [7000/udp]\n";
    PULSA_CHECK(load_error(base + "    payload: \"0\"\n").key == "sites[0].payload");
    PULSA_CHECK(load_error(base + "    payload: \"zz\"\n").key == "sites[0].payload");
    PULSA_CHECK(load_error(base + "    payload: \"" + std::string(1026, 'a') + "\"\n").key == "sites[0].payload");
    PULSA_CHECK(load_ok(base + "    payload: \"00ff\"\n").sites[0].payload.size() == 2);
}

PULSA_TEST(source_address_is_a_literal) {
    std::string base = "version: 1\nsites:\n  - name: lab\n    host: 192.0.2.10\n    open: [7000/udp]\n";
    PULSA_CHECK(load_ok(base + "    source_address: 192.0.2.99\n").sites[0].source_address == std::optional<std::string>{"192.0.2.99"});
    PULSA_CHECK(load_error(base + "    source_address: my-laptop\n").key == "sites[0].source_address");
}

PULSA_TEST(letmein_is_not_in_this_version) {
    std::string base = "version: 1\nsites:\n  - name: lab\n    host: 192.0.2.10\n    open: [7000/udp]\n";
    PULSA_CHECK(contains(load_error(base + "    mode: letmein\n").message, "later version"));
    PULSA_CHECK(load_error(base + "    mode: fwknop\n").key == "sites[0].mode");
    PULSA_CHECK(load_ok(base + "    mode: knock\n").sites.size() == 1);
}

PULSA_TEST(a_remote_file_cannot_name_sources_or_knock_on_a_network_change) {
    auto sources = load_error(R"(version: 1
sources:
  - name: more
    type: file
    path: other.yaml
)",
                              Origin::remote);
    PULSA_CHECK(sources.key == "sources" && contains(sources.message, "remote"));
    PULSA_CHECK(load_error(std::string{kSite} + "    on_network_change: knock\n", Origin::remote).key ==
                "sites[0].on_network_change");
    PULSA_CHECK(load_error("version: 1\ndefaults:\n  on_network_change: probe\n", Origin::remote).key ==
                "defaults.on_network_change");
    PULSA_CHECK(load_ok(kSite, Origin::remote).sites.size() == 1);
}

PULSA_TEST(sources_are_checked_by_type) {
    auto config = load_ok(R"(version: 1
sources:
  - name: team
    type: github
    account: example-user
    repo: example-org/knock-config
    path: sites.yaml
  - name: local
    type: file
    path: more-sites.yaml
)");
    PULSA_CHECK(config.sources.size() == 2);
    if (config.sources.size() == 2) {
        PULSA_CHECK(config.sources[0].host == "github.com" && config.sources[0].ref == "main");
        PULSA_CHECK(config.sources[1].type == pulsa::SourceType::file && config.sources[1].path == "more-sites.yaml");
    }
    std::string head = "version: 1\nsources:\n  - name: team\n";
    PULSA_CHECK(load_error(head + "    type: github\n    repo: a/b\n    path: s.yaml\n").key == "sources[0].account");
    PULSA_CHECK(load_error(head + "    type: github\n    account: u\n    repo: ab\n    path: s.yaml\n").key ==
                "sources[0].repo");
    PULSA_CHECK(load_error(head + "    type: file\n    path: s.yaml\n    account: u\n").key == "sources[0].account");
    PULSA_CHECK(load_error(head + "    type: url\n    path: s.yaml\n").key == "sources[0].type");
}
