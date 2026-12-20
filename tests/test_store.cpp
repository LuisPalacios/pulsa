// The site operations of design section 3.8 and the private files of section 3.6, in a throwaway folder.
// Every example is synthetic: documentation addresses and invented ports.
#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include "harness.hpp"
#include "pulsa/files.hpp"
#include "pulsa/store.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h first.
#include <aclapi.h>
#else
#include <sys/stat.h>
#endif

using namespace std::chrono_literals;
namespace fs = std::filesystem;

namespace {

// A fresh folder under the system's temporary folder, removed at the end of the test.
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

pulsa::SiteChange new_site(std::string name) {
    pulsa::SiteChange change;
    change.set.name = std::move(name);
    change.set.host = "192.0.2.10";
    change.set.open = std::vector<std::string>{"7000/udp", "8000/tcp", "9000/udp"};
    change.set.probe_port = "22";
    return change;
}

pulsa::Site build(const pulsa::SiteChange& change, const pulsa::Site* base = nullptr) {
    auto site = pulsa::build_site(change, base);
    if (!site) {
        pulsa::test::fail(site.error());
        return {};
    }
    return *site;
}

std::string read(const fs::path& file) {
    std::ifstream input(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

void write(const fs::path& file, std::string_view text) {
    fs::create_directories(file.parent_path());
    std::ofstream out(file, std::ios::binary);
    out << text;
}

int entries(const fs::path& folder) {
    int n = 0;
    for ([[maybe_unused]] const auto& entry : fs::directory_iterator(folder)) {
        ++n;
    }
    return n;
}

bool private_to_the_user(const fs::path& path, bool folder) {
#if defined(_WIN32)
    (void)folder;
    PACL dacl = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(path.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &dacl,
                              nullptr, &descriptor) != ERROR_SUCCESS) {
        return false;
    }
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    bool ok = GetSecurityDescriptorControl(descriptor, &control, &revision) && (control & SE_DACL_PROTECTED) != 0 &&
              dacl != nullptr && dacl->AceCount == 1;
    LocalFree(descriptor);
    return ok;
#else
    struct stat info {};
    if (::stat(path.c_str(), &info) != 0) {
        return false;
    }
    return (info.st_mode & 0777) == (folder ? 0700u : 0600u);
#endif
}

}  // namespace

PULSA_TEST(a_built_site_follows_the_loader) {
    pulsa::Site site = build(new_site("lab"));
    PULSA_CHECK(site.name == "lab" && site.open.size() == 3 && site.probe && site.probe->port == 22);
    PULSA_CHECK(site.payload == std::vector<std::byte>{std::byte{0}});

    pulsa::SiteChange bad = new_site("lab");
    bad.set.open = std::vector<std::string>{"7000/udp", "7001"};
    auto refused = pulsa::build_site(bad);
    PULSA_CHECK(!refused && refused.error().starts_with("open[1]: "));
    PULSA_CHECK(!refused || refused.error().find("7001") == std::string::npos);

    pulsa::SiteChange no_host = new_site("lab");
    no_host.set.host.reset();
    auto missing = pulsa::build_site(no_host);
    PULSA_CHECK(!missing && missing.error().starts_with("host: is required"));

    pulsa::SiteChange quoted = new_site("lab");
    quoted.set.host = "bad\"host";
    PULSA_CHECK(!pulsa::build_site(quoted).has_value());

    pulsa::SiteChange timeout_alone = new_site("lab");
    timeout_alone.set.probe_port.reset();
    timeout_alone.set.probe_timeout = "3s";
    auto no_port = pulsa::build_site(timeout_alone);
    PULSA_CHECK(!no_port && no_port.error().starts_with("probe.port"));
}

PULSA_TEST(an_edit_changes_only_what_it_names) {
    pulsa::SiteChange full = new_site("lab");
    full.set.close = std::vector<std::string>{"9100/udp"};
    full.set.delay = "250ms";
    full.set.family = "ipv4";
    full.set.source_address = "192.0.2.99";
    full.set.payload = "c0ffee";
    full.set.open_for = "8h";
    full.set.on_network_change = "knock";
    full.set.probe_timeout = "3s";
    pulsa::Site base = build(full);

    pulsa::SiteChange rename;
    rename.set.name = "lab-2";
    pulsa::Site renamed = build(rename, &base);
    PULSA_CHECK(renamed.name == "lab-2");
    pulsa::Site expected = base;
    expected.name = "lab-2";
    PULSA_CHECK(renamed == expected);

    pulsa::SiteChange strip;
    strip.no_close = true;
    strip.no_source_address = true;
    strip.no_open_for = true;
    strip.no_probe = true;
    pulsa::Site stripped = build(strip, &base);
    PULSA_CHECK(stripped.close.empty() && !stripped.source_address && !stripped.open_for && !stripped.probe);
    PULSA_CHECK(stripped.delay == 250ms && stripped.payload.size() == 3);
}

PULSA_TEST(the_sites_file_reads_back_the_same) {
    pulsa::SiteChange full = new_site("full");
    full.set.close = std::vector<std::string>{"9100/udp", "9200/tcp"};
    full.set.delay = "1500ms";
    full.set.family = "ipv6";
    full.set.host = "2001:db8::10";
    full.set.source_address = "2001:db8::99";
    full.set.payload = "";
    full.set.open_for = "90m";
    full.set.on_network_change = "knock";
    full.set.probe_timeout = "250ms";
    std::vector<pulsa::Site> sites{build(new_site("plain")), build(full)};
    std::string text = pulsa::emit_sites_file(sites);
    auto config = pulsa::load_config(text, "sites.yaml", pulsa::Origin::local);
    PULSA_CHECK(config.has_value() && config->sites == sites);
    PULSA_CHECK(pulsa::load_config(pulsa::emit_sites_file({}), "sites.yaml", pulsa::Origin::local).has_value());
}

PULSA_TEST(add_edit_and_remove_rewrite_the_own_file) {
    Folder folder;
    fs::path own = folder.path() / pulsa::kSitesFileName;
    PULSA_CHECK(pulsa::add_site(folder.path(), build(new_site("lab"))).has_value());
    PULSA_CHECK(fs::exists(own));
    PULSA_CHECK(private_to_the_user(folder.path(), true));
    PULSA_CHECK(private_to_the_user(own, false));

    PULSA_CHECK(pulsa::add_site(folder.path(), build(new_site("lab-2"))).has_value());
    auto twice = pulsa::add_site(folder.path(), build(new_site("lab")));
    PULSA_CHECK(!twice && twice.error().find("already exists") != std::string::npos);

    auto loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(loaded && loaded->sites.size() == 2 && loaded->sites_file && !loaded->hand_file);

    pulsa::SiteChange edit;
    edit.set.delay = "300ms";
    pulsa::Site changed = build(edit, &loaded->sites[0].site);
    PULSA_CHECK(pulsa::replace_site(folder.path(), "lab", changed).has_value());
    PULSA_CHECK(pulsa::load_local(folder.path())->sites[0].site.delay == 300ms);
    PULSA_CHECK(private_to_the_user(own, false));

    pulsa::Site clash = changed;
    clash.name = "lab-2";
    PULSA_CHECK(!pulsa::replace_site(folder.path(), "lab", clash).has_value());

    PULSA_CHECK(pulsa::remove_site(folder.path(), "lab").has_value());
    PULSA_CHECK(pulsa::load_local(folder.path())->sites.size() == 1);
    PULSA_CHECK(!pulsa::remove_site(folder.path(), "lab").has_value());
    PULSA_CHECK(entries(folder.path()) == 1);  // no temporary file is left
}

PULSA_TEST(the_hand_written_file_is_never_rewritten) {
    Folder folder;
    std::string hand = "# my own notes\nversion: 1\nsites:\n  - name: mine\n    host: 192.0.2.20\n    open: [7000/udp]\n";
    write(folder.path() / pulsa::kHandFileName, hand);

    auto clash = pulsa::add_site(folder.path(), build(new_site("mine")));
    PULSA_CHECK(!clash && clash.error().find(pulsa::kHandFileName) != std::string::npos);
    auto edit = pulsa::replace_site(folder.path(), "mine", build(new_site("mine")));
    PULSA_CHECK(!edit && edit.error().find("never rewrites") != std::string::npos);
    PULSA_CHECK(!pulsa::remove_site(folder.path(), "mine").has_value());

    PULSA_CHECK(pulsa::add_site(folder.path(), build(new_site("lab"))).has_value());
    PULSA_CHECK(read(folder.path() / pulsa::kHandFileName) == hand);
    auto loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(loaded && loaded->sites.size() == 2);
    PULSA_CHECK(loaded && loaded->sites[0].origin == pulsa::SiteOrigin::hand &&
                loaded->sites[1].origin == pulsa::SiteOrigin::application);
}

PULSA_TEST(a_bad_folder_is_reported_not_repaired) {
    Folder folder;
    write(folder.path() / pulsa::kSitesFileName, "version: 1\nsites:\n  - name: lab\n    hots: 192.0.2.10\n");
    auto loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(!loaded && loaded.error().find("sites.yaml:4:5: sites[0].hots: unknown key") != std::string::npos);
    PULSA_CHECK(!pulsa::add_site(folder.path(), build(new_site("other"))).has_value());

    Folder both;
    write(both.path() / pulsa::kHandFileName, "version: 1\nsites:\n  - name: lab\n    host: 192.0.2.20\n    open: [7000/udp]\n");
    write(both.path() / pulsa::kSitesFileName, "version: 1\nsites:\n  - name: lab\n    host: 192.0.2.21\n    open: [7000/udp]\n");
    auto duplicated = pulsa::load_local(both.path());
    PULSA_CHECK(!duplicated && duplicated.error().find("unique") != std::string::npos);

    // sites.yaml may hold the sources added from the application; a source's name is unique too.
    Folder sources;
    write(sources.path() / pulsa::kSitesFileName,
          "version: 1\nsources:\n  - name: more\n    type: file\n    path: other.yaml\n");
    auto with_source = pulsa::load_local(sources.path());
    PULSA_CHECK(with_source && with_source->sources.size() == 1 && with_source->own_sources.size() == 1);
    write(sources.path() / pulsa::kHandFileName,
          "version: 1\nsources:\n  - name: more\n    type: file\n    path: else.yaml\n");
    auto refused = pulsa::load_local(sources.path());
    PULSA_CHECK(!refused && refused.error().find("source more is in both") != std::string::npos);

    Folder empty;
    auto nothing = pulsa::load_local(empty.path());
    PULSA_CHECK(nothing && nothing->sites.empty() && !nothing->hand_file && !nothing->sites_file);
}

PULSA_TEST(a_private_file_replaces_the_old_one_whole) {
    Folder folder;
    PULSA_CHECK(pulsa::ensure_private_folder(folder.path()).has_value());
    fs::path file = folder.path() / "cache.yaml";
    PULSA_CHECK(pulsa::write_private_file(file, "first").has_value());
    PULSA_CHECK(pulsa::write_private_file(file, "second, longer").has_value());
    PULSA_CHECK(read(file) == "second, longer");
    PULSA_CHECK(private_to_the_user(file, false));
    PULSA_CHECK(entries(folder.path()) == 1);
    auto missing = pulsa::read_optional_file(folder.path() / "missing.yaml", 1024);
    PULSA_CHECK(missing && !missing->has_value());
    auto too_big = pulsa::read_optional_file(file, 4);
    PULSA_CHECK(!too_big.has_value());
}
