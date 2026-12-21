// The part of the tray every system shares (design, section 4.2): the view of a snapshot, the menu
// identifiers, and the controller over the fake network. Every example is synthetic.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <vector>

#include "fake_network.hpp"
#include "harness.hpp"
#include "pulsa/gh.hpp"
#include "pulsa/settings.hpp"
#include "pulsa/store.hpp"
#include "pulsa/tray.hpp"
#include "pulsa/version.hpp"

using namespace std::chrono_literals;
using pulsa::Status;
using pulsa::tray::IconState;
using pulsa::tray::MenuItem;
using pulsa::tray::SwitchState;
using pulsa::tray::View;
namespace fs = std::filesystem;

namespace {

const auto kNow = std::chrono::system_clock::time_point{} + std::chrono::hours{24 * 365 * 50};

pulsa::Site site(const char* name, bool with_close = true) {
    pulsa::Site s;
    s.name = name;
    s.host = "192.0.2.10";
    s.open = {{7000, pulsa::Protocol::udp}, {8000, pulsa::Protocol::tcp}};
    if (with_close) {
        s.close = {{9100, pulsa::Protocol::udp}};
    }
    s.payload = {std::byte{0}};
    s.probe = pulsa::Probe{22, 2s};
    return s;
}

Status open_status(std::chrono::milliseconds open_for) {
    auto address = pulsa::test::v4("192.0.2.10");
    auto confirmation = pulsa::probe_confirms(address, {pulsa::ProbeOutcome::answered, {}}, kNow);
    return Status::open(*confirmation, open_for);
}

pulsa::SiteView site_view(const char* name, std::vector<Status> statuses, bool busy = false) {
    return pulsa::SiteView{name, std::move(statuses), busy};
}

const MenuItem* find_site(const View& view, std::string_view name) {
    for (const MenuItem& item : view.menu) {
        if (item.label == name && item.switch_state != SwitchState::none) {
            return &item;
        }
    }
    return nullptr;
}

bool has_label_starting(const View& view, std::string_view prefix) {
    for (const MenuItem& item : view.menu) {
        if (item.label.starts_with(prefix)) {
            return true;
        }
    }
    return false;
}

}  // namespace

PULSA_TEST(tray_logo_keeps_the_letter_and_animates_only_the_turquoise_centre) {
    using pulsa::tray::render_argb;
    for (int size : {16, 18, 22, 24, 32, 36, 48}) {
        const auto first = render_argb(IconState::busy, size);
        PULSA_CHECK(first.size() == static_cast<std::size_t>(size * size * 4));
        PULSA_CHECK(first == render_argb(IconState::busy, size, pulsa::tray::kIconFrames));
        PULSA_CHECK(first != render_argb(IconState::busy, size, 4));
        for (auto state : {IconState::closed, IconState::open, IconState::unknown}) {
            PULSA_CHECK(first != render_argb(state, size));
            PULSA_CHECK(render_argb(state, size) == render_argb(state, size, 4));
        }
    }

    // At the design size I can sample the exact colours and the direction of the opening.
    const auto pixel = [](IconState state, int x, int y) {
        const auto pixels = render_argb(state, 128);
        const auto at = static_cast<std::size_t>((y * 128 + x) * 4);
        return (static_cast<unsigned>(pixels[at]) << 24) | (pixels[at + 1] << 16) |
               (pixels[at + 2] << 8) | pixels[at + 3];
    };
    PULSA_CHECK(pixel(IconState::closed, 50, 61) == 0xffff5862u);
    PULSA_CHECK(pixel(IconState::busy, 50, 61) == 0xff42f4d6u);
    PULSA_CHECK(pixel(IconState::busy, 78, 61) != 0xff42f4d6u);
    PULSA_CHECK(pixel(IconState::open, 64, 61) == 0xff48e778u);
    for (auto state : {IconState::closed, IconState::busy, IconState::open, IconState::unknown}) {
        PULSA_CHECK(pixel(state, 25, 86) == 0xffffffffu);
        PULSA_CHECK(pixel(state, 0, 0) == 0);
    }
}

PULSA_TEST(tray_view_without_sites_has_only_the_title_settings_about_and_quit) {
    View view = pulsa::tray::build_view(pulsa::Snapshot{}, {}, {});
    PULSA_CHECK(view.icon == IconState::unknown);
    PULSA_CHECK(view.tooltip == "Pulsa");
    PULSA_CHECK(view.menu.size() == 5);
    PULSA_CHECK(view.menu[0].label == "Pulsa " + std::string{pulsa::kVersion} && !view.menu[0].enabled);
    PULSA_CHECK(view.menu[1].separator);
    PULSA_CHECK(view.menu[2].id == "settings" && view.menu[3].id == "about" && view.menu[4].id == "quit");
    PULSA_CHECK(view.menu[3].label == "About…" && view.menu[3].enabled);
}

PULSA_TEST(tray_view_has_one_switch_per_site) {
    auto address = pulsa::test::v4("192.0.2.10");
    pulsa::Snapshot snapshot;
    snapshot.sites = {
        site_view("home", {open_status(8h)}),
        site_view("lab", {Status::closed(address)}),
        site_view("office", {Status::unknown(pulsa::Family::ipv4)}),
        site_view("shed", {open_status(std::chrono::milliseconds{0})}),
    };
    std::vector<pulsa::Site> sites{site("home"), site("lab"), site("office"), site("shed", false)};
    View view = pulsa::tray::build_view(snapshot, sites, {});

    PULSA_CHECK(view.icon == IconState::open);
    PULSA_CHECK(view.tooltip == "Pulsa" && view.menu[0].label == "Pulsa " + std::string{pulsa::kVersion});
    PULSA_CHECK(view.menu.size() == 10);
    PULSA_CHECK(view.menu[6].separator && view.menu[7].id == "settings" && view.menu[8].id == "about" &&
                view.menu[9].id == "quit");
    const MenuItem* home = find_site(view, "home");
    PULSA_CHECK(home && home->switch_state == SwitchState::on && home->id == "close:home" && home->enabled);
    const MenuItem* lab = find_site(view, "lab");
    PULSA_CHECK(lab && lab->switch_state == SwitchState::off && lab->id == "open:lab" && lab->enabled);
    const MenuItem* office = find_site(view, "office");
    PULSA_CHECK(office && office->switch_state == SwitchState::unknown && office->id == "open:office" && office->enabled);
    const MenuItem* shed = find_site(view, "shed");
    PULSA_CHECK(shed && shed->switch_state == SwitchState::on && !shed->enabled);
}

PULSA_TEST(tray_view_busy_wins_and_offers_nothing) {
    auto address = pulsa::test::v4("192.0.2.10");
    pulsa::Snapshot snapshot;
    snapshot.sites = {
        site_view("home", {open_status(8h)}),
        site_view("lab", {Status::in_progress(pulsa::State::knocking, address)}),
        site_view("office", {Status::closed(address)}, true),
    };
    View view = pulsa::tray::build_view(snapshot, {site("home"), site("lab"), site("office")}, {});
    PULSA_CHECK(view.icon == IconState::busy);
    PULSA_CHECK(view.tooltip == "Pulsa");
    for (const char* name : {"lab", "office"}) {
        const MenuItem* item = find_site(view, name);
        PULSA_CHECK(item && item->switch_state == SwitchState::busy && !item->enabled);
    }
}

PULSA_TEST(tray_view_is_closed_only_when_every_site_is) {
    auto address = pulsa::test::v4("192.0.2.10");
    pulsa::Snapshot snapshot;
    snapshot.sites = {site_view("lab", {Status::closed(address)}), site_view("office", {Status::closed(address)})};
    PULSA_CHECK(pulsa::tray::build_view(snapshot, {}, {}).icon == IconState::closed);
    // A failed open and a knock that was only sent are not confirmations: the icon stays unknown.
    snapshot.sites.push_back(
        site_view("shed", {Status::failed(pulsa::Family::ipv4, address, pulsa::Failure::probe_timed_out, {})}));
    View view = pulsa::tray::build_view(snapshot, {}, {});
    PULSA_CHECK(view.icon == IconState::unknown);
    PULSA_CHECK(find_site(view, "shed")->switch_state == SwitchState::unknown);
    snapshot.sites.back() = site_view("shed", {Status::sent(address)});
    view = pulsa::tray::build_view(snapshot, {}, {});
    PULSA_CHECK(view.icon == IconState::unknown && find_site(view, "shed")->switch_state == SwitchState::unknown);
}

PULSA_TEST(tray_view_shows_a_configuration_error_on_one_line) {
    View view = pulsa::tray::build_view(pulsa::Snapshot{}, {}, "sites.yaml:3: unknown key\nmore detail");
    PULSA_CHECK(view.tooltip == "Pulsa");
    PULSA_CHECK(view.menu.size() == 6);
    PULSA_CHECK(view.menu[1].label == "Configuration error: sites.yaml:3: unknown key" && !view.menu[1].enabled);
}

PULSA_TEST(tray_view_marks_source_sites_and_offers_to_accept_a_change) {
    auto address = pulsa::test::v4("192.0.2.10");
    pulsa::Snapshot snapshot;
    snapshot.sites = {site_view("lab", {Status::closed(address)}), site_view("far", {Status::closed(address)})};
    pulsa::tray::SourceView sources;
    sources.held_sites = {"lab"};
    sources.problems = {"source other: gh is not installed"};
    sources.held = {"team"};
    View view = pulsa::tray::build_view(snapshot, {site("lab"), site("far")}, {}, sources);

    const MenuItem* lab = find_site(view, "lab");
    PULSA_CHECK(lab && !lab->enabled);
    const MenuItem* far = find_site(view, "far");
    PULSA_CHECK(far && far->switch_state == SwitchState::off && far->enabled);
    PULSA_CHECK(has_label_starting(view, "source other: gh is not installed"));
    PULSA_CHECK(std::ranges::any_of(view.menu, [](const MenuItem& item) { return item.id == "accept:team"; }));
    PULSA_CHECK(view.tooltip == "Pulsa");
}

PULSA_TEST(tray_menu_identifiers_round_trip) {
    using pulsa::tray::Action;
    using pulsa::tray::Verb;
    PULSA_CHECK(pulsa::tray::parse_action("open:lab") == Action({Verb::open, "lab"}));
    PULSA_CHECK(!pulsa::tray::parse_action("again:lab"));
    PULSA_CHECK(pulsa::tray::parse_action("close:lab") == Action({Verb::close, "lab"}));
    PULSA_CHECK(!pulsa::tray::parse_action("check:lab"));
    PULSA_CHECK(!pulsa::tray::parse_action("reload"));
    PULSA_CHECK(pulsa::tray::parse_action("quit") == Action({Verb::quit, {}}));
    PULSA_CHECK(pulsa::tray::parse_action("settings") == Action({Verb::settings, {}}));
    PULSA_CHECK(pulsa::tray::parse_action("about") == Action({Verb::about, {}}));
    PULSA_CHECK(pulsa::tray::parse_action("accept:team") == Action({Verb::accept, "team"}));
    PULSA_CHECK(!pulsa::tray::parse_action(""));
    PULSA_CHECK(!pulsa::tray::parse_action("open:"));
    PULSA_CHECK(!pulsa::tray::parse_action("knock:lab"));
}

namespace {

class Folder {
public:
    Folder() {
        std::random_device device;
        path_ = fs::temp_directory_path() / ("pulsa-test-" + std::to_string(device()) + std::to_string(device()));
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path_, ignored);
    }
    const fs::path& path() const { return path_; }

private:
    fs::path path_;
};

// Every view the presenter receives, and a way to wait for one.
class Views {
public:
    pulsa::tray::Presenter presenter() {
        return [this](const View& view) {
            {
                std::scoped_lock lock{mutex_};
                views_.push_back(view);
            }
            arrived_.notify_all();
        };
    }
    void clear() {
        std::scoped_lock lock{mutex_};
        views_.clear();
    }
    std::optional<View> wait(const std::function<bool(const View&)>& wanted, std::chrono::milliseconds timeout = 3s) {
        std::unique_lock lock{mutex_};
        std::optional<View> found;
        arrived_.wait_for(lock, timeout, [&] {
            for (const View& view : views_) {
                if (wanted(view)) {
                    found = view;
                    return true;
                }
            }
            return false;
        });
        return found;
    }

private:
    std::mutex mutex_;
    std::condition_variable arrived_;
    std::vector<View> views_;
};

pulsa::tray::ControllerOptions quiet_options() {
    pulsa::tray::ControllerOptions options;
    options.watch_network = false;
    options.watch_interval = std::chrono::milliseconds{0};
    return options;
}

auto switch_is(std::string_view name, SwitchState state, std::string progress = {}) {
    return [name = std::string{name}, state, progress = std::move(progress)](const View& view) {
        const MenuItem* item = find_site(view, name);
        return item && item->switch_state == state && item->progress == progress;
    };
}

}  // namespace

PULSA_TEST(tray_controller_checks_at_start_and_runs_menu_actions) {
    Folder folder;
    PULSA_CHECK(pulsa::add_site(folder.path(), site("lab")).has_value());
    pulsa::test::FakeNetwork network;
    using enum pulsa::ProbeOutcome;
    network.probes = {answered, answered, timed_out, timed_out, answered};
    Views views;
    pulsa::tray::TrayController controller{network, folder.path(), views.presenter(), quiet_options()};

    PULSA_CHECK(views.wait(switch_is("lab", SwitchState::busy, "Checking…")).has_value());
    PULSA_CHECK(views.wait(switch_is("lab", SwitchState::on)).has_value());
    PULSA_CHECK(!controller.choose("open:lab"));
    PULSA_CHECK(controller.choose("close:lab"));
    PULSA_CHECK(views.wait(switch_is("lab", SwitchState::busy, "Disconnecting…")).has_value());
    PULSA_CHECK(views.wait(switch_is("lab", SwitchState::off)).has_value());
    PULSA_CHECK(views.wait([](const View& view) { return view.icon == IconState::closed; }).has_value());

    PULSA_CHECK(!controller.choose("close:lab"));
    views.clear();
    PULSA_CHECK(controller.choose("open:lab"));
    PULSA_CHECK(views.wait(switch_is("lab", SwitchState::busy, "Connecting…")).has_value());
    PULSA_CHECK(views.wait(switch_is("lab", SwitchState::on)).has_value());
    PULSA_CHECK(!controller.choose("quit"));  // the backend's to handle
    PULSA_CHECK(!controller.choose("about"));
    PULSA_CHECK(!controller.choose("settings"));
    PULSA_CHECK(!controller.choose("open:nowhere"));
    PULSA_CHECK(!controller.choose("bogus"));
}

PULSA_TEST(settings_follows_only_the_live_tray_for_the_same_folder_and_definitions) {
    using pulsa::settings::SiteState;
    Folder folder;
    Folder other;
    auto lab = site("lab");
    PULSA_CHECK(pulsa::add_site(folder.path(), lab).has_value());
    PULSA_CHECK(pulsa::add_site(other.path(), lab).has_value());
    pulsa::settings::Editor editor{folder.path()};
    pulsa::settings::Editor unrelated{other.path()};
    PULSA_CHECK(!editor.load());
    PULSA_CHECK(editor.state(0) == SiteState::unknown);
    pulsa::test::FakeNetwork network;
    network.probes = {pulsa::ProbeOutcome::answered, pulsa::ProbeOutcome::timed_out};
    Views views;
    {
        pulsa::tray::TrayController controller{network, folder.path(), views.presenter(), quiet_options()};
        PULSA_CHECK(views.wait(switch_is("lab", SwitchState::on)).has_value());
        PULSA_CHECK(editor.refresh_states());
        PULSA_CHECK(editor.state(0) == SiteState::open);
        PULSA_CHECK(!editor.refresh_states());
        PULSA_CHECK(!unrelated.load());
        PULSA_CHECK(unrelated.state(0) == SiteState::unknown);
        lab.open[0].port = 7100;
        PULSA_CHECK(pulsa::replace_site(folder.path(), "lab", lab).has_value());
        PULSA_CHECK(!editor.load());
        PULSA_CHECK(editor.state(0) == SiteState::unknown);
        controller.reload();
        PULSA_CHECK(views.wait(switch_is("lab", SwitchState::off)).has_value());
        PULSA_CHECK(!editor.load());
        PULSA_CHECK(editor.state(0) == SiteState::closed);
    }
    PULSA_CHECK(editor.refresh_states());
    PULSA_CHECK(editor.state(0) == SiteState::unknown);
    PULSA_CHECK(network.count("probe ") == 2);
    PULSA_CHECK(network.count("knock ") == 0);
}

PULSA_TEST(tray_controller_reload_reports_an_error_and_keeps_the_sites) {
    Folder folder;
    PULSA_CHECK(pulsa::add_site(folder.path(), site("lab")).has_value());
    pulsa::test::FakeNetwork network;
    Views views;
    pulsa::tray::TrayController controller{network, folder.path(), views.presenter(), quiet_options()};
    PULSA_CHECK(views.wait(switch_is("lab", SwitchState::off)).has_value());

    {
        std::ofstream out{folder.path() / pulsa::kSitesFileName, std::ios::app};
        out << "unknown_key: 1\n";
    }
    controller.reload();
    View broken = controller.view();
    PULSA_CHECK(has_label_starting(broken, "Configuration error: "));
    PULSA_CHECK(find_site(broken, "lab") != nullptr);

    fs::remove(folder.path() / pulsa::kSitesFileName);
    PULSA_CHECK(pulsa::add_site(folder.path(), site("office")).has_value());
    controller.reload();
    auto fixed = views.wait([](const View& view) {
        return !has_label_starting(view, "Configuration error: ") && find_site(view, "office") &&
               !find_site(view, "lab");
    });
    PULSA_CHECK(fixed.has_value());
}

namespace {

// Serves one file for every source, and counts the readings.
class ServedFile : public pulsa::Fetcher {
public:
    ServedFile(std::string sha, std::string text, std::atomic<int>& calls) : sha_(std::move(sha)), text_(std::move(text)), calls_(calls) {}
    std::expected<pulsa::RemoteFile, pulsa::FetchError> fetch(const pulsa::Source&) override {
        ++calls_;
        return pulsa::RemoteFile{sha_, text_};
    }

private:
    std::string sha_;
    std::string text_;
    std::atomic<int>& calls_;
};

std::string served(const char* host) {
    return std::string{"version: 1\nsites:\n  - name: \"far\"\n    host: \""} + host +
           "\"\n    open: [\"7200/udp\"]\n    probe:\n      type: tcp\n      port: 22\n";
}

}  // namespace

PULSA_TEST(tray_controller_reads_sources_and_accepts_a_held_change) {
    Folder folder;
    fs::create_directories(folder.path());
    {
        std::ofstream hand(folder.path() / pulsa::kHandFileName, std::ios::binary);
        hand << "version: 1\nsources:\n  - name: team\n    type: github\n    account: example-user\n"
                "    repo: example-org/knock-config\n    path: pulsa/sites.yaml\n";
    }
    pulsa::test::FakeNetwork network;
    Views views;
    std::mutex mutex;
    std::string sha = "1111111111111111111111111111111111111111";
    std::string text = served("192.0.2.30");
    std::atomic<int> calls = 0;
    auto options = quiet_options();
    options.fetcher = [&]() -> std::unique_ptr<pulsa::Fetcher> {
        std::scoped_lock lock{mutex};
        return std::make_unique<ServedFile>(sha, text, calls);
    };
    pulsa::tray::TrayController controller{network, folder.path(), views.presenter(), options};

    // The first reading is trusted: the site appears once the thread has read it.
    PULSA_CHECK(views.wait(switch_is("far", SwitchState::off)).has_value());

    {
        std::scoped_lock lock{mutex};
        sha = "2222222222222222222222222222222222222222";
        text = served("198.51.100.30");
    }
    controller.reload();
    PULSA_CHECK(views.wait([](const View& view) {
        return has_label_starting(view, "Accept changes from team");
    }).has_value());
    PULSA_CHECK(!controller.choose("open:far"));
    PULSA_CHECK(!controller.choose("accept:team"));  // the backend asks first
    PULSA_CHECK(controller.describe_change("team") == "far: host\n");

    PULSA_CHECK(controller.accept("team"));
    PULSA_CHECK(views.wait([](const View& view) {
        const MenuItem* far = find_site(view, "far");
        return far && far->enabled &&
               std::ranges::none_of(view.menu, [](const MenuItem& item) { return item.id == "accept:team"; });
    }).has_value());
    PULSA_CHECK(!controller.accept("team"));
    PULSA_CHECK(calls == 2);
}

PULSA_TEST(tray_controller_follows_the_folder_without_a_reload) {
    Folder folder;
    PULSA_CHECK(pulsa::add_site(folder.path(), site("lab")).has_value());
    pulsa::test::FakeNetwork network;
    Views views;
    auto options = quiet_options();
    options.watch_interval = std::chrono::milliseconds{50};
    pulsa::tray::TrayController controller{network, folder.path(), views.presenter(), options};
    PULSA_CHECK(views.wait(switch_is("lab", SwitchState::off)).has_value());

    // Another program, such as the settings window, adds a site: the menu shows it on its own.
    PULSA_CHECK(pulsa::add_site(folder.path(), site("office")).has_value());
    PULSA_CHECK(views.wait([](const View& view) { return find_site(view, "office") != nullptr; }).has_value());
}

PULSA_TEST(tray_controller_follows_file_sources_and_new_github_definitions) {
    Folder folder;
    fs::create_directories(folder.path());
    const auto hand = folder.path() / pulsa::kHandFileName;
    std::ofstream{hand} << "version: 1\nsources:\n  - name: local\n    type: file\n    path: more.yaml\n";
    pulsa::test::FakeNetwork network;
    Views views;
    auto calls = std::make_shared<std::atomic<int>>(0);
    auto options = quiet_options();
    options.watch_interval = 40ms;
    options.fetcher = [calls] {
        return std::make_unique<ServedFile>(std::string(40, '1'), served("192.0.2.30"), *calls);
    };
    pulsa::tray::TrayController controller{network, folder.path(), views.presenter(), options};
    const auto more = folder.path() / "more.yaml";
    std::ofstream{more} << served("192.0.2.20");
    PULSA_CHECK(views.wait(switch_is("far", SwitchState::off)).has_value());
    std::ofstream{more} << "version: 1\nsites:\n  - name: near\n    host: 192.0.2.10\n    open: [\"7200/udp\"]\n";
    PULSA_CHECK(views.wait(switch_is("near", SwitchState::unknown)).has_value());
    PULSA_CHECK(*calls == 0);
    views.clear();
    std::ofstream{hand} << "version: 1\nsources:\n  - name: team\n    type: github\n    account: example-user\n"
                          "    repo: example-org/knock-config\n    path: pulsa/sites.yaml\n";
    PULSA_CHECK(views.wait(switch_is("far", SwitchState::off)).has_value());
    PULSA_CHECK(pulsa::add_site(folder.path(), site("office")).has_value());
    PULSA_CHECK(views.wait(switch_is("office", SwitchState::off)).has_value());
    PULSA_CHECK(*calls == 1);
}
