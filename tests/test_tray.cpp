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
#include "pulsa/store.hpp"
#include "pulsa/tray.hpp"

using namespace std::chrono_literals;
using pulsa::Status;
using pulsa::tray::IconState;
using pulsa::tray::MenuItem;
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
        if (item.label == name && !item.children.empty()) {
            return &item;
        }
    }
    return nullptr;
}

std::vector<std::string> child_ids(const MenuItem& item) {
    std::vector<std::string> ids;
    for (const MenuItem& child : item.children) {
        ids.push_back(child.id);
    }
    return ids;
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

PULSA_TEST(tray_view_without_sites_is_unknown_and_offers_reload_and_quit) {
    View view = pulsa::tray::build_view(pulsa::Snapshot{}, {}, {}, kNow);
    PULSA_CHECK(view.icon == IconState::unknown);
    PULSA_CHECK(view.tooltip == "Pulsa: no sites");
    PULSA_CHECK(view.menu.size() == 5);
    PULSA_CHECK(view.menu[0].label == "Pulsa: no sites" && !view.menu[0].enabled);
    PULSA_CHECK(view.menu[1].separator);
    PULSA_CHECK(view.menu[2].id == "settings" && view.menu[3].id == "reload" && view.menu[4].id == "quit");
}

PULSA_TEST(tray_view_shows_each_site_with_the_actions_its_state_allows) {
    auto address = pulsa::test::v4("192.0.2.10");
    pulsa::Snapshot snapshot;
    snapshot.sites = {
        site_view("home", {open_status(8h)}),
        site_view("lab", {Status::closed(address)}),
        site_view("office", {Status::unknown(pulsa::Family::ipv4)}),
        site_view("shed", {open_status(std::chrono::milliseconds{0})}),
    };
    std::vector<pulsa::Site> sites{site("home"), site("lab"), site("office"), site("shed", false)};
    View view = pulsa::tray::build_view(snapshot, sites, {}, kNow + 30min);

    PULSA_CHECK(view.icon == IconState::open);
    PULSA_CHECK(view.tooltip == "Pulsa: 2 open, 1 closed, 1 unknown");
    const MenuItem* home = find_site(view, "home");
    PULSA_CHECK(home && home->detail == "open, about 8 h left");
    PULSA_CHECK(home && child_ids(*home) == std::vector<std::string>({"close:home", "again:home", "check:home"}));
    const MenuItem* lab = find_site(view, "lab");
    PULSA_CHECK(lab && lab->detail == "closed");
    PULSA_CHECK(lab && child_ids(*lab) == std::vector<std::string>({"open:lab", "check:lab"}));
    const MenuItem* office = find_site(view, "office");
    PULSA_CHECK(office && office->detail == "unknown");
    // A site with no close sequence is never offered "Close", and an allowance of zero has run out.
    const MenuItem* shed = find_site(view, "shed");
    PULSA_CHECK(shed && child_ids(*shed) == std::vector<std::string>({"again:shed", "check:shed"}));
    PULSA_CHECK(shed && shed->detail == "open, estimate ran out");
}

PULSA_TEST(tray_view_estimates_minutes_and_hours_left) {
    pulsa::Snapshot snapshot;
    snapshot.sites = {site_view("home", {open_status(8h)})};
    auto detail_at = [&](std::chrono::system_clock::duration since) {
        return find_site(pulsa::tray::build_view(snapshot, {site("home")}, {}, kNow + since), "home")->detail;
    };
    PULSA_CHECK(detail_at(0s) == "open, about 8 h left");
    PULSA_CHECK(detail_at(7h + 10min) == "open, about 50 min left");
    PULSA_CHECK(detail_at(8h - 30s) == "open, less than a minute left");
    PULSA_CHECK(detail_at(9h) == "open, estimate ran out");
}

PULSA_TEST(tray_view_busy_wins_and_offers_nothing) {
    auto address = pulsa::test::v4("192.0.2.10");
    pulsa::Snapshot snapshot;
    snapshot.sites = {
        site_view("home", {open_status(8h)}),
        site_view("lab", {Status::in_progress(pulsa::State::knocking, address)}),
        site_view("office", {Status::closed(address)}, true),
    };
    View view = pulsa::tray::build_view(snapshot, {site("home"), site("lab"), site("office")}, {}, kNow);
    PULSA_CHECK(view.icon == IconState::busy);
    PULSA_CHECK(view.tooltip == "Pulsa: 1 open, 0 closed, 0 unknown, 2 working");
    for (const char* name : {"lab", "office"}) {
        const MenuItem* item = find_site(view, name);
        PULSA_CHECK(item && item->detail == "working\u2026");
        PULSA_CHECK(item && item->children.size() == 1 && item->children[0].id.empty() && !item->children[0].enabled);
    }
}

PULSA_TEST(tray_view_is_closed_only_when_every_site_is) {
    auto address = pulsa::test::v4("192.0.2.10");
    pulsa::Snapshot snapshot;
    snapshot.sites = {site_view("lab", {Status::closed(address)}), site_view("office", {Status::closed(address)})};
    PULSA_CHECK(pulsa::tray::build_view(snapshot, {}, {}, kNow).icon == IconState::closed);
    // A failed open and a knock that was only sent are not confirmations: the icon stays unknown.
    snapshot.sites.push_back(
        site_view("shed", {Status::failed(pulsa::Family::ipv4, address, pulsa::Failure::probe_timed_out, {})}));
    View view = pulsa::tray::build_view(snapshot, {}, {}, kNow);
    PULSA_CHECK(view.icon == IconState::unknown);
    PULSA_CHECK(find_site(view, "shed")->detail == "failed: " + std::string{to_string(pulsa::Failure::probe_timed_out)});
    snapshot.sites.back() = site_view("shed", {Status::sent(address)});
    view = pulsa::tray::build_view(snapshot, {}, {}, kNow);
    PULSA_CHECK(view.icon == IconState::unknown && find_site(view, "shed")->detail == "sent, not confirmed");
}

PULSA_TEST(tray_view_shows_a_configuration_error_on_one_line) {
    View view = pulsa::tray::build_view(pulsa::Snapshot{}, {}, "sites.yaml:3: unknown key\nmore detail", kNow);
    PULSA_CHECK(view.tooltip == "Pulsa: no sites (configuration error)");
    PULSA_CHECK(view.menu.size() == 6);
    PULSA_CHECK(view.menu[1].label == "Configuration error: sites.yaml:3: unknown key" && !view.menu[1].enabled);
}

PULSA_TEST(tray_view_marks_source_sites_and_offers_to_accept_a_change) {
    auto address = pulsa::test::v4("192.0.2.10");
    pulsa::Snapshot snapshot;
    snapshot.sites = {site_view("lab", {Status::closed(address)}), site_view("far", {Status::closed(address)})};
    pulsa::tray::SourceView sources;
    sources.sites = {{"lab", "team", true, false}, {"far", "other", false, true}};
    sources.problems = {"source other: gh is not installed"};
    sources.held = {"team"};
    View view = pulsa::tray::build_view(snapshot, {site("lab"), site("far")}, {}, kNow, sources);

    const MenuItem* lab = find_site(view, "lab");
    PULSA_CHECK(lab && lab->detail == "changed upstream");
    // A held site cannot be opened: only a check, and a line that says why.
    PULSA_CHECK(lab && child_ids(*lab) == std::vector<std::string>({"", "check:lab"}));
    const MenuItem* far = find_site(view, "far");
    PULSA_CHECK(far && far->detail == "closed, cached");
    PULSA_CHECK(far && child_ids(*far) == std::vector<std::string>({"open:far", "check:far"}));
    PULSA_CHECK(has_label_starting(view, "source other: gh is not installed"));
    PULSA_CHECK(std::ranges::any_of(view.menu, [](const MenuItem& item) { return item.id == "accept:team"; }));
    PULSA_CHECK(view.tooltip.ends_with("(a source changed)"));
}

PULSA_TEST(tray_menu_identifiers_round_trip) {
    using pulsa::tray::Action;
    using pulsa::tray::Verb;
    PULSA_CHECK(pulsa::tray::parse_action("open:lab") == Action({Verb::open, "lab"}));
    PULSA_CHECK(pulsa::tray::parse_action("again:lab") == Action({Verb::again, "lab"}));
    PULSA_CHECK(pulsa::tray::parse_action("close:lab") == Action({Verb::close, "lab"}));
    PULSA_CHECK(pulsa::tray::parse_action("check:lab") == Action({Verb::check, "lab"}));
    PULSA_CHECK(pulsa::tray::parse_action("reload") == Action({Verb::reload, {}}));
    PULSA_CHECK(pulsa::tray::parse_action("quit") == Action({Verb::quit, {}}));
    PULSA_CHECK(pulsa::tray::parse_action("settings") == Action({Verb::settings, {}}));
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
    options.now = [] { return kNow; };
    options.watch_interval = std::chrono::milliseconds{0};
    return options;
}

auto detail_is(std::string_view name, std::string_view detail) {
    return [name = std::string{name}, detail = std::string{detail}](const View& view) {
        const MenuItem* item = find_site(view, name);
        return item && item->detail == detail;
    };
}

}  // namespace

PULSA_TEST(tray_controller_checks_at_start_and_runs_menu_actions) {
    Folder folder;
    PULSA_CHECK(pulsa::add_site(folder.path(), site("lab")).has_value());
    pulsa::test::FakeNetwork network;
    network.probes = {pulsa::ProbeOutcome::answered};  // the check at start finds it open; then nothing answers
    Views views;
    pulsa::tray::TrayController controller{network, folder.path(), views.presenter(), quiet_options()};

    PULSA_CHECK(views.wait(detail_is("lab", "open")).has_value());
    PULSA_CHECK(controller.choose("close:lab"));
    PULSA_CHECK(views.wait(detail_is("lab", "closed")).has_value());
    PULSA_CHECK(views.wait([](const View& view) { return view.icon == IconState::closed; }).has_value());

    PULSA_CHECK(!controller.choose("quit"));  // the backend's to handle
    PULSA_CHECK(!controller.choose("settings"));
    PULSA_CHECK(!controller.choose("open:nowhere"));
    PULSA_CHECK(!controller.choose("bogus"));
}

PULSA_TEST(tray_controller_reload_reports_an_error_and_keeps_the_sites) {
    Folder folder;
    PULSA_CHECK(pulsa::add_site(folder.path(), site("lab")).has_value());
    pulsa::test::FakeNetwork network;
    Views views;
    pulsa::tray::TrayController controller{network, folder.path(), views.presenter(), quiet_options()};
    PULSA_CHECK(views.wait(detail_is("lab", "closed")).has_value());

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
    PULSA_CHECK(views.wait(detail_is("far", "closed")).has_value());

    {
        std::scoped_lock lock{mutex};
        sha = "2222222222222222222222222222222222222222";
        text = served("198.51.100.30");
    }
    controller.reload();
    PULSA_CHECK(views.wait(detail_is("far", "changed upstream")).has_value());
    PULSA_CHECK(!controller.choose("open:far"));
    PULSA_CHECK(!controller.choose("accept:team"));  // the backend asks first
    PULSA_CHECK(controller.describe_change("team") == "far: host\n");

    PULSA_CHECK(controller.accept("team"));
    PULSA_CHECK(views.wait([](const View& view) {
        const MenuItem* far = find_site(view, "far");
        return far && far->detail != "changed upstream" &&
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
    PULSA_CHECK(views.wait(detail_is("lab", "closed")).has_value());

    // Another program, such as the settings window, adds a site: the menu shows it on its own.
    PULSA_CHECK(pulsa::add_site(folder.path(), site("office")).has_value());
    PULSA_CHECK(views.wait([](const View& view) { return find_site(view, "office") != nullptr; }).has_value());
}
