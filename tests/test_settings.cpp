// The settings window's shared part (design, section 3.8): the list, the form, the refusals and the
// writes, in a throwaway folder. Every example is synthetic: documentation addresses and invented ports.
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include "harness.hpp"
#include "pulsa/settings.hpp"
#include "pulsa/sources.hpp"
#ifdef PULSA_TEST_POSIX_STARTUP
#include "../src/settings/startup_posix.hpp"
#endif

namespace fs = std::filesystem;
using pulsa::settings::Editor;
using pulsa::settings::Field;
using pulsa::settings::Form;

namespace {

class Folder {
public:
    Folder() {
        std::random_device device;
        path_ = fs::temp_directory_path() / ("pulsa-test-" + std::to_string(device()) + std::to_string(device()));
        fs::create_directories(path_);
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

std::string read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

Form lab() { return {"lab", "192.0.2.10", "47101/udp, 47102/tcp 47103/udp", "", "22"}; }

}  // namespace

#ifdef PULSA_TEST_POSIX_STARTUP
PULSA_TEST(settings_login_entry_and_installer_receipt) {
    Folder folder;
    const auto home = folder.path() / "Home & 50%";
    const auto config = home / ".config/pulsa";
    const auto receipt = home / ".local/share/pulsa/install.sha256";
#ifdef __APPLE__
    const auto tray = home / "Applications/Pulsa.app";
    const auto program = tray / "Contents/MacOS/pulsa-tray";
    const auto entry = home / "Library/LaunchAgents/io.github.luispalacios.pulsa.plist";
#else
    const auto tray = home / ".local/bin/pulsa-tray";
    const auto program = tray;
    const auto entry = home / ".config/autostart/pulsa.desktop";
#endif
    auto login = [&](std::optional<bool> enable = std::nullopt) {
        return pulsa::settings::startup_in(home, config, tray, enable);
    };
    PULSA_CHECK(login() == false);
    PULSA_CHECK(!fs::exists(home));
    PULSA_CHECK(!login(true));
    fs::create_directories(program.parent_path());
    std::ofstream{program} << "fixture";
    fs::permissions(program, fs::perms::owner_exec, fs::perm_options::add);
    fs::create_directories(receipt.parent_path());
    const std::string original = std::string(64, 'a') + "  pulsa-tray\n";
    std::ofstream{receipt} << original;
    PULSA_CHECK(login(true) == true);
    const auto contents = read(entry);
    const auto updated = read(receipt);
    PULSA_CHECK(updated.starts_with(original) && updated.ends_with("  autostart\n"));
#ifdef __APPLE__
    PULSA_CHECK(contents.contains("/usr/bin/open") && contents.contains("Home &amp; 50%/Applications/Pulsa.app"));
    std::ofstream{receipt} << updated << "system-app\n";
    PULSA_CHECK(!login(false) && read(entry) == contents);
    std::ofstream{receipt} << updated;
#else
    PULSA_CHECK(contents.contains("Home & 50%%/.local/bin/pulsa-tray\""));
#endif
    PULSA_CHECK(login() == true && login(true) == true);
    PULSA_CHECK(read(receipt) == updated);
    std::ofstream{entry} << "unrelated";
    PULSA_CHECK(!login(false));
    PULSA_CHECK(read(entry) == "unrelated" && read(receipt) == updated);
    std::ofstream{entry} << contents;
    PULSA_CHECK(login(false) == false && login() == false);
    PULSA_CHECK(!fs::exists(entry) && read(receipt) == original);
    fs::create_symlink(receipt, entry);
    PULSA_CHECK(!login(true) && !login(false));
    PULSA_CHECK(fs::is_symlink(entry) && read(receipt) == original);
    fs::remove(entry);
    fs::remove(receipt);
    PULSA_CHECK(login(true) == true && login(false) == false);
    PULSA_CHECK(!fs::exists(receipt));
}
#endif

PULSA_TEST(settings_split_sequence) {
    using pulsa::settings::split_sequence;
    PULSA_CHECK((split_sequence(" 7000/udp,8000/tcp  9000/udp ,") ==
                 std::vector<std::string>{"7000/udp", "8000/tcp", "9000/udp"}));
    PULSA_CHECK(split_sequence("  , ").empty());
}

PULSA_TEST(settings_add_edit_remove) {
    Folder folder;
    Editor editor{folder.path()};
    PULSA_CHECK(!editor.load());
    PULSA_CHECK(editor.entries().empty());
    PULSA_CHECK(editor.editable(std::nullopt));

    auto saved = editor.save(std::nullopt, lab());
    PULSA_CHECK(saved && *saved == "lab");
    PULSA_CHECK(editor.entries().size() == 1);
    auto index = editor.index_of("lab");
    PULSA_CHECK(index.has_value());
    // The form gives the steps back in one shape, spaces between them.
    PULSA_CHECK((editor.form(index) == Form{"lab", "192.0.2.10", "47101/udp 47102/tcp 47103/udp", "", "22"}));
    PULSA_CHECK(read(folder.path() / "sites.yaml").find("name: \"lab\"") != std::string::npos);

    // An edit renames the site, adds a close sequence and takes the probe away.
    Form changed = editor.form(index);
    changed.name = "lab-2";
    changed.close = "47109/udp";
    changed.probe = " ";
    saved = editor.save(index, changed);
    PULSA_CHECK(saved && *saved == "lab-2");
    PULSA_CHECK(!editor.index_of("lab"));
    index = editor.index_of("lab-2");
    PULSA_CHECK((editor.form(index) == Form{"lab-2", "192.0.2.10", "47101/udp 47102/tcp 47103/udp", "47109/udp", ""}));

    PULSA_CHECK(editor.remove(*index).has_value());
    PULSA_CHECK(editor.entries().empty());
}

PULSA_TEST(settings_refusals_point_at_the_field) {
    Folder folder;
    Editor editor{folder.path()};
    PULSA_CHECK(!editor.load());
    PULSA_CHECK(editor.save(std::nullopt, lab()).has_value());
    const std::string before = read(folder.path() / "sites.yaml");

    auto refused = [&](Form form, Field field) {
        auto result = editor.save(std::nullopt, form);
        if (result) {
            return false;
        }
        // A refusal never repeats a value of the form: no host and no port of it.
        const std::string& message = result.error().message;
        return result.error().field == field && message.find("192.0.2") == std::string::npos &&
               message.find("4710") == std::string::npos && message.find("65536") == std::string::npos;
    };
    Form twice = lab();
    PULSA_CHECK(refused(twice, Field::name));
    Form bad_name = lab();
    bad_name.name = "Bad Name";
    PULSA_CHECK(refused(bad_name, Field::name));
    Form no_host = lab();
    no_host.name = "other";
    no_host.host = "";
    PULSA_CHECK(refused(no_host, Field::host));
    Form no_protocol = lab();
    no_protocol.name = "other";
    no_protocol.open = "47101/udp 47102";
    PULSA_CHECK(refused(no_protocol, Field::open));
    PULSA_CHECK(editor.save(std::nullopt, no_protocol).error().message.starts_with("Open sequence, step 2: "));
    Form no_steps = lab();
    no_steps.name = "other";
    no_steps.open = " ";
    PULSA_CHECK(refused(no_steps, Field::open));
    Form bad_close = lab();
    bad_close.name = "other";
    bad_close.close = "65536/udp";
    PULSA_CHECK(refused(bad_close, Field::close));
    Form bad_probe = lab();
    bad_probe.name = "other";
    bad_probe.probe = "22/udp";
    PULSA_CHECK(refused(bad_probe, Field::probe));

    // A refused form changes nothing.
    PULSA_CHECK(read(folder.path() / "sites.yaml") == before);
    PULSA_CHECK(editor.entries().size() == 1);
}

PULSA_TEST(settings_hand_sites_are_read_only) {
    Folder folder;
    {
        std::ofstream hand(folder.path() / "pulsa.yaml", std::ios::binary);
        hand << "version: 1\n# my own notes\nsites:\n  - name: \"home\"\n    host: \"192.0.2.20\"\n"
                "    open: [\"7100/udp\"]\n    delay: \"300ms\"\n";
    }
    const std::string hand_before = read(folder.path() / "pulsa.yaml");
    Editor editor{folder.path()};
    PULSA_CHECK(!editor.load());
    auto home = editor.index_of("home");
    PULSA_CHECK(home.has_value());
    PULSA_CHECK(!editor.editable(home));
    PULSA_CHECK(pulsa::settings::entry_label(editor.entries()[*home]) == "home (pulsa.yaml)");
    PULSA_CHECK(editor.note(home).find("pulsa.yaml") != std::string::npos);
    Form form = editor.form(home);
    form.host = "192.0.2.21";
    PULSA_CHECK(!editor.save(home, form));
    PULSA_CHECK(!editor.remove(*home));
    PULSA_CHECK(read(folder.path() / "pulsa.yaml") == hand_before);

    // A name of the hand file is taken.
    Form clash = lab();
    clash.name = "home";
    auto refused = editor.save(std::nullopt, clash);
    PULSA_CHECK(!refused && refused.error().field == Field::name);
}

PULSA_TEST(settings_source_sites_are_read_only) {
    Folder folder;
    {
        std::ofstream hand(folder.path() / "pulsa.yaml", std::ios::binary);
        hand << "version: 1\nsources:\n  - name: shared\n    type: file\n    path: more.yaml\n";
        std::ofstream more(folder.path() / "more.yaml", std::ios::binary);
        more << "version: 1\nsites:\n  - name: \"far\"\n    host: \"192.0.2.30\"\n    open: [\"7200/udp\"]\n";
    }
    const std::string more_before = read(folder.path() / "more.yaml");
    Editor editor{folder.path()};
    PULSA_CHECK(!editor.load());
    auto far = editor.index_of("far");
    PULSA_CHECK(far.has_value());
    PULSA_CHECK(!editor.editable(far));
    PULSA_CHECK(pulsa::settings::entry_label(editor.entries()[*far]) == "far (source shared)");
    PULSA_CHECK(editor.note(far).find("source shared") != std::string::npos);
    Form form = editor.form(far);
    form.host = "192.0.2.31";
    PULSA_CHECK(!editor.save(far, form));
    PULSA_CHECK(!editor.remove(*far));
    PULSA_CHECK(read(folder.path() / "more.yaml") == more_before);
    PULSA_CHECK(!std::filesystem::exists(folder.path() / "sites.yaml"));
}

PULSA_TEST(settings_checks_a_source_says_how_it_stands_and_removes_it) {
    Folder folder;
    Editor editor{folder.path()};
    PULSA_CHECK(!editor.load());
    class Served final : public pulsa::Fetcher {
    public:
        std::optional<pulsa::FetchError> error;
        std::expected<pulsa::RemoteFile, pulsa::FetchError> fetch(const pulsa::Source&) override {
            if (error) {
                return std::unexpected(*error);
            }
            return pulsa::RemoteFile{"sha-1", "version: 1\nsites:\n  - name: \"far\"\n    host: \"192.0.2.30\"\n"
                                              "    open: [\"7200/udp\"]\n"};
        }
    } served;
    const std::string link = "https://github.com/example-org/conf/blob/main/team.knock.yaml";

    auto empty = pulsa::settings::check_source(folder.path(), {}, "", link, served);
    PULSA_CHECK(!empty.ok && empty.message == "Write the gh account that can open the file.");
    served.error = pulsa::FetchError{pulsa::FetchFailure::not_logged_in, "no login"};
    auto refused = pulsa::settings::check_source(folder.path(), {}, "example-user", link, served);
    PULSA_CHECK(!refused.ok && refused.message.starts_with("gh is not signed in as example-user"));
    served.error.reset();
    auto checked = pulsa::settings::check_source(folder.path(), {}, " example-user ", " " + link + " ", served);
    PULSA_CHECK(checked.ok && checked.name == "team" &&
                checked.message == "Connected as example-user: 1 site from team.knock.yaml.");

    PULSA_CHECK(!editor.load());
    auto team = editor.source_index("team");
    PULSA_CHECK(team && editor.sources()[*team].own && editor.sources()[*team].link == link);
    PULSA_CHECK(team && pulsa::settings::source_label(editor.sources()[*team]) == "team (as example-user)");
    PULSA_CHECK(team && editor.sources()[*team].status.starts_with("Read 1 site on "));
    auto far = editor.index_of("far");
    PULSA_CHECK(far && !editor.editable(far) && editor.note(far).find("original file") != std::string::npos);

    auto updated = pulsa::settings::check_source(
        folder.path(), "team", "example-user",
        "https://raw.githubusercontent.com/example-org/conf/refs/heads/next/updated.yaml?token=discard-me", served);
    PULSA_CHECK(updated.ok && updated.name == "team");
    PULSA_CHECK(!editor.load());
    PULSA_CHECK(editor.sources().size() == 1 &&
                editor.sources()[0].link == "https://github.com/example-org/conf/blob/next/updated.yaml");
    PULSA_CHECK(!read(folder.path() / "sites.yaml").contains("discard-me"));

    PULSA_CHECK(team && editor.remove_source_at(*team).has_value());
    PULSA_CHECK(editor.sources().empty() && editor.entries().empty());
}

PULSA_TEST(settings_edit_keeps_what_the_form_does_not_show) {
    Folder folder;
    {
        std::ofstream own(folder.path() / "sites.yaml", std::ios::binary);
        own << "version: 1\nsites:\n  - name: \"lab\"\n    host: \"192.0.2.10\"\n    open: [\"7000/udp\"]\n"
               "    delay: \"300ms\"\n    open_for: \"2h\"\n";
    }
    Editor editor{folder.path()};
    PULSA_CHECK(!editor.load());
    auto index = editor.index_of("lab");
    Form form = editor.form(index);
    form.host = "192.0.2.11";
    PULSA_CHECK(editor.save(index, form).has_value());
    auto local = pulsa::load_local(folder.path());
    PULSA_CHECK(local && local->sites.size() == 1);
    if (local && local->sites.size() == 1) {
        const pulsa::Site& site = local->sites.front().site;
        PULSA_CHECK(site.host == "192.0.2.11");
        PULSA_CHECK(site.delay == std::chrono::milliseconds{300});
        PULSA_CHECK(site.open_for == std::chrono::milliseconds{std::chrono::hours{2}});
    }
}

PULSA_TEST(settings_load_error_keeps_the_list) {
    Folder folder;
    Editor editor{folder.path()};
    PULSA_CHECK(editor.save(std::nullopt, lab()).has_value());
    {
        std::ofstream broken(folder.path() / "pulsa.yaml", std::ios::binary);
        broken << "version: 1\nsites: [\n";
    }
    auto problem = editor.load();
    PULSA_CHECK(problem.has_value());
    PULSA_CHECK(editor.entries().size() == 1);
}
