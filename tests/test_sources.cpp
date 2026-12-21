// The remote sources of design sections 2.4 and 3.6: gh driven through a stand-in (tests/fake_gh.cpp)
// with the real process code, and the cache with a fetcher in the process. No network is touched.
// Every example is synthetic: documentation addresses, invented ports and invented accounts.
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include "harness.hpp"
#include "pulsa/gh.hpp"
#include "pulsa/sources.hpp"
#include "pulsa/store.hpp"

#if !defined(_WIN32)
#include <sys/stat.h>
#endif

using namespace std::chrono_literals;
namespace fs = std::filesystem;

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

void write(const fs::path& file, std::string_view text) {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string read(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

void set_variable(const char* name, const std::string& value) {
#if defined(_WIN32)
    _putenv_s(name, value.c_str());
#else
    if (value.empty()) {
        unsetenv(name);
    } else {
        setenv(name, value.c_str(), 1);
    }
#endif
}

// Sets variables for one test and clears them at its end.
class Variables {
public:
    void set(const char* name, const std::string& value) {
        names_.push_back(name);
        set_variable(name, value);
    }
    Variables() = default;
    Variables(const Variables&) = delete;
    Variables& operator=(const Variables&) = delete;
    ~Variables() {
        for (const char* name : names_) {
            set_variable(name, "");
        }
    }

private:
    std::vector<const char*> names_;
};

constexpr std::string_view kRemote = R"(version: 1
sites:
  - name: "lab"
    host: "192.0.2.10"
    open: ["7101/udp", "7102/tcp"]
    probe:
      type: tcp
      port: 2201
)";

pulsa::Source github_source(std::string host = "github.com") {
    pulsa::Source source;
    source.name = "team";
    source.type = pulsa::SourceType::github;
    source.host = std::move(host);
    source.account = "example-user";
    source.repo = "example-org/knock-config";
    source.path = "pulsa/sites.yaml";
    source.ref = "main";
    return source;
}

// A gh stand-in set up in its own folder, found through GH_CONFIG_DIR.
struct FakeGh {
    Folder folder;
    Variables variables;
    pulsa::GhOptions options;

    explicit FakeGh(std::string_view conf) {
        write(folder.path() / "served.yaml", kRemote);
        write(folder.path() / "fake-gh.conf",
              std::string{conf} + "\napi.file=" + (folder.path() / "served.yaml").generic_string() + "\n");
        variables.set("GH_CONFIG_DIR", folder.path().string());
        options.program = fs::path{PULSA_FAKE_GH};
        options.version_timeout = 10s;
        options.token_timeout = 10s;
        options.api_timeout = 10s;
    }
    std::string log() const { return read(folder.path() / "fake-gh.log"); }
};

constexpr std::string_view kLoggedIn = "version=2.63.0\ntoken.example-user=tok-example-1\napi.token=tok-example-1";

}  // namespace

PULSA_TEST(base64_decodes_and_refuses_what_is_not_base64) {
    PULSA_CHECK(pulsa::decode_base64("aGVsbG8=") == std::optional<std::string>{"hello"});
    PULSA_CHECK(pulsa::decode_base64("aGVs\nbG8h") == std::optional<std::string>{"hello!"});
    PULSA_CHECK(pulsa::decode_base64("") == std::optional<std::string>{""});
    PULSA_CHECK(!pulsa::decode_base64("aGVsbG8"));
    PULSA_CHECK(!pulsa::decode_base64("aGV$bG8="));
    PULSA_CHECK(!pulsa::decode_base64("aGU=bG8="));
}

PULSA_TEST(gh_version_is_read_from_its_first_line) {
    auto version = pulsa::parse_gh_version("gh version 2.63.0 (2024-11-27)\nhttps://example.org\n");
    PULSA_CHECK(version && *version == (std::vector<int>{2, 63, 0}));
    PULSA_CHECK(!pulsa::parse_gh_version("git version 2.47.0"));
    PULSA_CHECK(!pulsa::parse_gh_version("gh version two"));
}

PULSA_TEST(the_contents_endpoint_escapes_its_parts) {
    pulsa::Source source = github_source();
    source.repo = "example-org/knock config";
    source.path = "/dir/a b.yaml";
    source.ref = "feature/x";
    PULSA_CHECK(pulsa::contents_endpoint(source) ==
                "repos/example-org/knock%20config/contents/dir/a%20b.yaml?ref=feature%2Fx");
}

PULSA_TEST(gh_reads_the_file_with_the_sources_account_alone) {
    FakeGh gh{kLoggedIn};
    gh.variables.set("GH_TOKEN", "tok-stray");
    gh.variables.set("GITHUB_TOKEN", "tok-stray-2");
    gh.variables.set("PULSA_STRAY", "1");
    pulsa::GhFetcher fetcher{gh.options};
    auto file = fetcher.fetch(github_source());
    PULSA_CHECK(file.has_value());
    PULSA_CHECK(file && file->text == kRemote && file->sha == "0123456789abcdef0123456789abcdef01234567");
    const std::string log = gh.log();
    // gh auth token runs without any token, gh api with the account's, and nothing else of the session passes.
    PULSA_CHECK(log.find("[auth] [token] [--hostname] [github.com] [--user] [example-user] GH_TOKEN=- ") !=
                std::string::npos);
    PULSA_CHECK(log.find("GH_TOKEN=tok-example-1 ") != std::string::npos);
    PULSA_CHECK(log.find("tok-stray") == std::string::npos);
    PULSA_CHECK(log.find("PULSA_STRAY=1") == std::string::npos);
    PULSA_CHECK(log.find("GH_PROMPT_DISABLED=1") != std::string::npos);
    PULSA_CHECK(log.find("[tok-example-1]") == std::string::npos);  // never an argument
    PULSA_CHECK(log.find("[repos/example-org/knock-config/contents/pulsa/sites.yaml?ref=main]") != std::string::npos);
}

PULSA_TEST(another_host_gets_the_enterprise_token) {
    FakeGh gh{"version=2.63.0\ntoken.example-user=tok-example-2\napi.token=tok-example-2"};
    pulsa::GhFetcher fetcher{gh.options};
    auto file = fetcher.fetch(github_source("ghe.example.org"));
    PULSA_CHECK(file.has_value());
    PULSA_CHECK(gh.log().find("GH_TOKEN=- GH_ENTERPRISE_TOKEN=tok-example-2 GH_HOST=ghe.example.org") !=
                std::string::npos);
}

PULSA_TEST(each_gh_failure_has_its_own_kind) {
    auto kind = [](std::string_view conf, pulsa::Source source = github_source()) {
        FakeGh gh{conf};
        pulsa::GhFetcher fetcher{gh.options};
        auto file = fetcher.fetch(source);
        return file ? std::optional<pulsa::FetchFailure>{} : std::optional{file.error().failure};
    };
    {
        Folder empty;
        pulsa::GhOptions options;
        options.program = empty.path() / "no-gh-here";
        pulsa::GhFetcher fetcher{options};
        auto file = fetcher.fetch(github_source());
        PULSA_CHECK(!file && file.error().failure == pulsa::FetchFailure::missing);
    }
    PULSA_CHECK(kind("version=2.39.9\ntoken.example-user=t\napi.token=t") == pulsa::FetchFailure::too_old);
    PULSA_CHECK(kind("token.example-user=t\napi.token=t") == pulsa::FetchFailure::missing);
    PULSA_CHECK(kind("version=2.63.0\ntoken.someone-else=t\napi.token=t") == pulsa::FetchFailure::not_logged_in);
    PULSA_CHECK(kind(std::string{kLoggedIn} + "\napi.status=404") == pulsa::FetchFailure::no_access);
    PULSA_CHECK(kind("version=2.63.0\ntoken.example-user=t\napi.token=other") == pulsa::FetchFailure::no_access);
    PULSA_CHECK(kind(std::string{kLoggedIn} + "\napi.size=300000") == pulsa::FetchFailure::too_large);
    PULSA_CHECK(kind(std::string{kLoggedIn} + "\napi.type=dir") == pulsa::FetchFailure::invalid);
    PULSA_CHECK(kind(std::string{kLoggedIn} + "\napi.size=7") == pulsa::FetchFailure::invalid);

    FakeGh gh{std::string{kLoggedIn} + "\napi.status=404"};
    pulsa::GhFetcher fetcher{gh.options};
    auto file = fetcher.fetch(github_source());
    PULSA_CHECK(!file && file.error().message.find("example-user") != std::string::npos &&
                file.error().message.find("example-org/knock-config") != std::string::npos);
}

PULSA_TEST(a_gh_that_does_not_answer_is_stopped) {
    FakeGh gh{std::string{kLoggedIn} + "\nsleep.api=5000"};
    gh.options.api_timeout = 500ms;
    pulsa::GhFetcher fetcher{gh.options};
    const auto start = std::chrono::steady_clock::now();
    auto file = fetcher.fetch(github_source());
    const auto took = std::chrono::steady_clock::now() - start;
    PULSA_CHECK(!file && file.error().failure == pulsa::FetchFailure::timeout);
    PULSA_CHECK(took < 4s);
}

namespace {

// A fetcher in the process, to drive the cache.
class ScriptedFetcher final : public pulsa::Fetcher {
public:
    std::string sha = "sha-1";
    std::string text{kRemote};
    std::optional<pulsa::FetchError> error;
    int calls = 0;

    std::expected<pulsa::RemoteFile, pulsa::FetchError> fetch(const pulsa::Source&) override {
        ++calls;
        if (error) {
            return std::unexpected(*error);
        }
        return pulsa::RemoteFile{sha, text};
    }
};

constexpr std::string_view kHandWithSource = R"(version: 1
sources:
  - name: team
    type: github
    account: example-user
    repo: example-org/knock-config
    path: pulsa/sites.yaml
sites:
  - name: "home"
    host: "192.0.2.20"
    open: ["7201/udp"]
)";

const pulsa::LocalSite* find(const pulsa::LocalConfig& config, std::string_view name) {
    for (const pulsa::LocalSite& site : config.sites) {
        if (site.site.name == name) {
            return &site;
        }
    }
    return nullptr;
}

bool private_file(const fs::path& path) {
#if defined(_WIN32)
    (void)path;
    return true;  // the ACL is checked by the private file tests of test_store.cpp
#else
    struct stat info{};
    return ::stat(path.c_str(), &info) == 0 && (info.st_mode & 0777) == 0600;
#endif
}

}  // namespace

PULSA_TEST(a_source_is_read_into_a_private_cache_and_loads_offline) {
    Folder folder;
    write(folder.path() / "pulsa.yaml", kHandWithSource);
    auto before = pulsa::load_local(folder.path());
    PULSA_CHECK(before && before->problems.size() == 1 && before->problems[0].find("not read yet") != std::string::npos);

    ScriptedFetcher fetcher;
    auto reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && reports->size() == 1 && (*reports)[0].outcome == pulsa::RefreshOutcome::fetched);
    PULSA_CHECK(private_file(folder.path() / "cache" / "team.yaml"));
    PULSA_CHECK(private_file(folder.path() / "cache" / "team.state"));

    auto loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(loaded && loaded->problems.empty());
    const pulsa::LocalSite* lab = loaded ? find(*loaded, "lab") : nullptr;
    PULSA_CHECK(lab && lab->origin == pulsa::SiteOrigin::source && lab->source == "team" && !lab->held && !lab->stale);
    PULSA_CHECK(lab && lab->site.host == "192.0.2.10");

    // The same blob again changes nothing; a failure keeps the cached copy and says so.
    reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && (*reports)[0].outcome == pulsa::RefreshOutcome::unchanged);
    fetcher.error = pulsa::FetchError{pulsa::FetchFailure::not_logged_in, "gh has no login for example-user"};
    reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && (*reports)[0].outcome == pulsa::RefreshOutcome::failed);
    loaded = pulsa::load_local(folder.path());
    lab = loaded ? find(*loaded, "lab") : nullptr;
    PULSA_CHECK(lab && lab->stale);
    PULSA_CHECK(loaded && loaded->problems.size() == 1 &&
                loaded->problems[0].find("the saved copy") != std::string::npos);
}

PULSA_TEST(new_and_removed_sites_apply_and_a_changed_one_is_held) {
    Folder folder;
    write(folder.path() / "pulsa.yaml", kHandWithSource);
    ScriptedFetcher fetcher;
    PULSA_CHECK(pulsa::refresh_sources(folder.path(), fetcher).has_value());

    // A new site applies at once.
    fetcher.sha = "sha-2";
    fetcher.text = std::string{kRemote} + "  - name: \"extra\"\n    host: \"192.0.2.11\"\n    open: [\"7301/udp\"]\n";
    auto reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && (*reports)[0].outcome == pulsa::RefreshOutcome::fetched);
    auto loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(loaded && find(*loaded, "extra") != nullptr);

    // The host and the sequence of a known site change: the copy is held, the old definition stays.
    fetcher.sha = "sha-3";
    fetcher.text = R"(version: 1
sites:
  - name: "lab"
    host: "198.51.100.10"
    open: ["7101/udp", "7109/tcp"]
    probe:
      type: tcp
      port: 2201
)";
    reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && (*reports)[0].outcome == pulsa::RefreshOutcome::held);
    PULSA_CHECK(reports && (*reports)[0].held ==
                (std::vector<pulsa::HeldSite>{{"lab", {"host", "open"}}}));
    loaded = pulsa::load_local(folder.path());
    const pulsa::LocalSite* lab = loaded ? find(*loaded, "lab") : nullptr;
    PULSA_CHECK(lab && lab->held && lab->site.host == "192.0.2.10");
    PULSA_CHECK(loaded && find(*loaded, "extra") != nullptr);  // the rest of the update waits too
    auto state = pulsa::source_state(folder.path(), "team");
    PULSA_CHECK(state && state->held.size() == 1);
    // What a refresh or a message says never repeats the values.
    PULSA_CHECK(loaded && loaded->problems.size() == 1 && loaded->problems[0].find("198.51") == std::string::npos);

    // Asking again keeps it held; accepting releases it.
    reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && (*reports)[0].outcome == pulsa::RefreshOutcome::held);
    auto accepted = pulsa::accept_source(folder.path(), "team");
    PULSA_CHECK(accepted && accepted->size() == 1);
    loaded = pulsa::load_local(folder.path());
    lab = loaded ? find(*loaded, "lab") : nullptr;
    PULSA_CHECK(lab && !lab->held && lab->site.host == "198.51.100.10");
    PULSA_CHECK(loaded && find(*loaded, "extra") == nullptr);  // removed upstream
    PULSA_CHECK(!pulsa::accept_source(folder.path(), "team").has_value());
    reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && (*reports)[0].outcome == pulsa::RefreshOutcome::unchanged);
}

PULSA_TEST(a_renamed_site_that_keeps_its_server_is_held) {
    Folder folder;
    write(folder.path() / "pulsa.yaml", kHandWithSource);
    ScriptedFetcher fetcher;
    PULSA_CHECK(pulsa::refresh_sources(folder.path(), fetcher).has_value());

    // lab goes and lab-2 comes with its sequence and another host: the same site, renamed and moved.
    fetcher.sha = "sha-2";
    fetcher.text = R"(version: 1
sites:
  - name: "lab-2"
    host: "198.51.100.10"
    open: ["7101/udp", "7102/tcp"]
    probe:
      type: tcp
      port: 2201
)";
    auto reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && (*reports)[0].outcome == pulsa::RefreshOutcome::held);
    PULSA_CHECK(reports && (*reports)[0].held == (std::vector<pulsa::HeldSite>{{"lab", {"name", "host"}}}));
    auto loaded = pulsa::load_local(folder.path());
    const pulsa::LocalSite* lab = loaded ? find(*loaded, "lab") : nullptr;
    PULSA_CHECK(lab && lab->held && lab->site.host == "192.0.2.10");
    PULSA_CHECK(loaded && find(*loaded, "lab-2") == nullptr);

    PULSA_CHECK(pulsa::accept_source(folder.path(), "team").has_value());
    loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(loaded && find(*loaded, "lab") == nullptr);
    const pulsa::LocalSite* renamed = loaded ? find(*loaded, "lab-2") : nullptr;
    PULSA_CHECK(renamed && !renamed->held);

    // A site that shares nothing with the one that went is new, and applies at once.
    fetcher.sha = "sha-3";
    fetcher.text = R"(version: 1
sites:
  - name: "other"
    host: "203.0.113.7"
    open: ["7201/udp"]
)";
    reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && (*reports)[0].outcome == pulsa::RefreshOutcome::fetched);
}

PULSA_TEST(a_source_no_longer_named_leaves_the_cache) {
    Folder folder;
    write(folder.path() / "pulsa.yaml", kHandWithSource);
    ScriptedFetcher fetcher;
    PULSA_CHECK(pulsa::refresh_sources(folder.path(), fetcher).has_value());
    const auto cache = folder.path() / "cache";
    PULSA_CHECK(std::filesystem::exists(cache / "team.yaml") && std::filesystem::exists(cache / "team.state"));
    write(cache / "notes.txt", "mine\n");

    // The source is renamed in pulsa.yaml: the new name is read, the old name's files go.
    std::string text = read(folder.path() / "pulsa.yaml");
    text.replace(text.find("name: team"), 10, "name: crew");
    write(folder.path() / "pulsa.yaml", text);
    // A refresh of one source never cleans.
    PULSA_CHECK(pulsa::refresh_sources(folder.path(), fetcher, "crew").has_value());
    PULSA_CHECK(std::filesystem::exists(cache / "team.yaml"));
    PULSA_CHECK(pulsa::refresh_sources(folder.path(), fetcher).has_value());
    PULSA_CHECK(!std::filesystem::exists(cache / "team.yaml") && !std::filesystem::exists(cache / "team.state"));
    PULSA_CHECK(std::filesystem::exists(cache / "crew.yaml") && std::filesystem::exists(cache / "crew.state"));
    PULSA_CHECK(std::filesystem::exists(cache / "notes.txt"));
}

PULSA_TEST(a_github_link_is_read_every_way_a_branch_allows) {
    auto one = pulsa::parse_github_link("https://github.com/example-org/knock-config/blob/main/pulsa/sites.yaml");
    PULSA_CHECK(one && one->size() == 2);
    PULSA_CHECK(one && (*one)[0] == (pulsa::GithubLink{"github.com", "example-org/knock-config", "main",
                                                        "pulsa/sites.yaml"}));
    PULSA_CHECK(one && (*one)[1].ref == "main/pulsa" && (*one)[1].path == "sites.yaml");
    PULSA_CHECK(one && pulsa::default_source_name((*one)[0]) == "sites");
    for (auto raw : {"https://raw.githubusercontent.com/example-org/knock-config/main/pulsa/sites.yaml",
                     "https://raw.githubusercontent.com/example-org/knock-config/refs/heads/main/pulsa/sites.yaml",
                     "https://github.com/example-org/knock-config/raw/main/pulsa/sites.yaml",
                     "https://github.com/example-org/knock-config/raw/refs/heads/main/pulsa/sites.yaml?plain=1#L3"}) {
        PULSA_CHECK(pulsa::parse_github_link(raw) == one);
    }
    PULSA_CHECK(pulsa::parse_github_link("https://raw.githubusercontent.com/o/r/refs/tags/v1/a%20b.yaml") ==
                pulsa::parse_github_link("https://github.com/o/r/blob/v1/a%20b.yaml"));
    auto encoded = github_source();
    encoded.ref = "build#1";
    encoded.path = "dir/a ?%.yaml";
    PULSA_CHECK(pulsa::github_link(encoded) ==
                "https://github.com/example-org/knock-config/blob/build%231/dir/a%20%3F%25.yaml");
    PULSA_CHECK(pulsa::parse_github_link(pulsa::github_link(encoded)) ==
                pulsa::parse_github_link("https://raw.githubusercontent.com/example-org/knock-config/"
                                         "build%231/dir/a%20%3F%25.yaml?token=discard-query"));

    auto enterprise = pulsa::parse_github_link(" https://git.example.org/team/conf/blob/v1.2/a%20b.yaml?plain=1#L3 ");
    PULSA_CHECK(enterprise && enterprise->size() == 1);
    PULSA_CHECK(enterprise && (*enterprise)[0] == (pulsa::GithubLink{"git.example.org", "team/conf", "v1.2", "a b.yaml"}));

    PULSA_CHECK(!pulsa::parse_github_link("http://github.com/o/r/blob/main/f.yaml"));
    PULSA_CHECK(!pulsa::parse_github_link("https://github.com/o/r/tree/main/dir"));
    PULSA_CHECK(!pulsa::parse_github_link("https://github.com/o/r/blob/main"));
    PULSA_CHECK(!pulsa::parse_github_link("https://github.com/o/r"));
    PULSA_CHECK(!pulsa::parse_github_link("https://github.com/o/r/raw/refs"));
    PULSA_CHECK(!pulsa::parse_github_link("https://raw.githubusercontent.com/o/r/refs/heads/main"));
    PULSA_CHECK(!pulsa::parse_github_link("https://raw.githubusercontent.com/o/r/main/dir/"));
    PULSA_CHECK(!pulsa::parse_github_link("https://raw.githubusercontent.com/o/r/main/%00.yaml"));
    PULSA_CHECK(!pulsa::parse_github_link("https://raw.githubusercontent.com.example.org/o/r/main/sites.yaml"));
    PULSA_CHECK(!pulsa::parse_github_link("https://git.example.org/o/r/raw/main/sites.yaml"));
}

PULSA_TEST(a_raw_link_uses_gh_without_its_query_or_fragment) {
    Folder folder;
    FakeGh gh{kLoggedIn};
    pulsa::GhFetcher fetcher{gh.options};
    auto added = pulsa::save_github_source(
        folder.path(), {}, "example-user",
        "https://raw.githubusercontent.com/example-org/knock-config/refs/heads/main/pulsa/sites.yaml"
        "?token=discard-query#discard-fragment", {}, fetcher);
    PULSA_CHECK(added && added->source.host == "github.com" && added->source.ref == "main");
    const auto log = gh.log();
    PULSA_CHECK(log.find("[repos/example-org/knock-config/contents/pulsa/sites.yaml?ref=main]") != std::string::npos);
    PULSA_CHECK(!log.contains("discard-") && !log.contains("raw.githubusercontent.com"));
    PULSA_CHECK(!read(folder.path() / "sites.yaml").contains("discard-"));
}

PULSA_TEST(a_source_added_from_a_link_is_read_before_it_is_written) {
    Folder folder;
    const std::string link = "https://github.com/example-org/knock-config/blob/main/pulsa/team.knock.yaml";
    ScriptedFetcher fetcher;

    // An account without access, or a file that is not a site file, writes nothing.
    fetcher.error = pulsa::FetchError{pulsa::FetchFailure::not_logged_in, "gh: example-user is not logged in"};
    auto refused = pulsa::save_github_source(folder.path(), {}, "example-user", link, {}, fetcher);
    // In plain words, naming the account and what to run.
    PULSA_CHECK(!refused && refused.error().starts_with("gh is not signed in as example-user on github.com.") &&
                refused.error().find("gh auth login --hostname github.com") != std::string::npos);
    PULSA_CHECK(fetcher.calls == 1);  // only "not found" tries another reading
    fetcher.error.reset();
    fetcher.text = "version: 1\nsites: nope\n";
    auto invalid = pulsa::save_github_source(folder.path(), {}, "example-user", link, {}, fetcher);
    PULSA_CHECK(!invalid && invalid.error().starts_with("The file is not a Pulsa sites file: "));
    PULSA_CHECK(!std::filesystem::exists(folder.path() / pulsa::kSitesFileName));

    fetcher.text = std::string{kRemote};
    auto added = pulsa::save_github_source(folder.path(), {}, "example-user", link, {}, fetcher);
    PULSA_CHECK(added && added->source.name == "team" && added->sites == 1);
    PULSA_CHECK(added && added->source.ref == "main" && added->source.path == "pulsa/team.knock.yaml");
    auto loaded = pulsa::load_local(folder.path());
    const pulsa::LocalSite* lab = loaded ? find(*loaded, "lab") : nullptr;
    PULSA_CHECK(lab && lab->origin == pulsa::SiteOrigin::source && lab->source == "team" && !lab->held);
    PULSA_CHECK(loaded && loaded->own_sources == std::vector<std::string>{"team"});

    // A site added later keeps the source in sites.yaml, and the name is taken.
    pulsa::Site own;
    own.name = "own";
    own.host = "192.0.2.40";
    own.open = {{7400, pulsa::Protocol::udp}};
    PULSA_CHECK(pulsa::add_site(folder.path(), own).has_value());
    loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(loaded && loaded->sources.size() == 1 && find(*loaded, "lab") != nullptr);
    PULSA_CHECK(!pulsa::save_github_source(folder.path(), {}, "example-user", link, {}, fetcher));

    // Removing it takes its sites and its cache.
    PULSA_CHECK(pulsa::remove_source(folder.path(), "team").has_value());
    loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(loaded && loaded->sources.empty() && find(*loaded, "lab") == nullptr && find(*loaded, "own") != nullptr);
    PULSA_CHECK(!std::filesystem::exists(folder.path() / "cache" / "team.yaml"));
    PULSA_CHECK(!pulsa::remove_source(folder.path(), "team"));
}

PULSA_TEST(a_branch_with_slashes_is_found_and_a_hand_source_stays) {
    Folder folder;
    // "release" does not exist, "release/2" does: the first reading is not found, the second one is.
    class Branches final : public pulsa::Fetcher {
    public:
        std::vector<std::string> asked;
        std::expected<pulsa::RemoteFile, pulsa::FetchError> fetch(const pulsa::Source& source) override {
            asked.push_back(source.ref);
            if (source.ref != "release/2") {
                return std::unexpected(pulsa::FetchError{pulsa::FetchFailure::no_access, "not found"});
            }
            return pulsa::RemoteFile{"sha-1", std::string{kRemote}};
        }
    } branches;
    auto added = pulsa::save_github_source(folder.path(), {}, "example-user",
                                           "https://github.com/example-org/knock-config/blob/release/2/sites.yaml",
                                           "mine", branches);
    PULSA_CHECK(added && added->source.ref == "release/2" && added->source.path == "sites.yaml");
    PULSA_CHECK(branches.asked == (std::vector<std::string>{"release", "release/2"}));

    // Changing the account and the link reads the new file and replaces what the cache held.
    ScriptedFetcher other;
    other.sha = "sha-9";
    other.text = "version: 1\nsites:\n  - name: \"far\"\n    host: \"192.0.2.31\"\n    open: [\"7300/udp\"]\n";
    auto changed = pulsa::save_github_source(folder.path(), "mine", "example-other",
                                             "https://github.com/example-org/other/blob/main/x.yaml", {}, other);
    PULSA_CHECK(changed && changed->source.name == "mine" && changed->source.account == "example-other");
    auto loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(loaded && find(*loaded, "far") != nullptr && find(*loaded, "lab") == nullptr);
    PULSA_CHECK(loaded && loaded->sources.size() == 1 && loaded->sources[0].repo == "example-org/other");
    // A change that fails changes nothing.
    other.error = pulsa::FetchError{pulsa::FetchFailure::no_access, "HTTP 404"};
    auto kept = pulsa::save_github_source(folder.path(), "mine", "example-user",
                                          "https://github.com/example-org/gone/blob/main/y.yaml", {}, other);
    PULSA_CHECK(!kept && kept.error().find("example-user cannot open y.yaml in example-org/gone") != std::string::npos);
    loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(loaded && loaded->sources[0].repo == "example-org/other" && find(*loaded, "far") != nullptr);

    write(folder.path() / "pulsa.yaml", std::string{kHandWithSource});
    PULSA_CHECK(!pulsa::remove_source(folder.path(), "team"));  // pulsa.yaml is never rewritten
}

PULSA_TEST(a_failure_reads_in_plain_words_and_its_kind_is_kept) {
    pulsa::Source source;
    source.name = "team";
    source.host = "github.com";
    source.account = "example-user";
    source.repo = "example-org/knock-config";
    source.path = "pulsa/sites.yaml";
    source.ref = "main";
    using pulsa::FetchFailure;
    for (FetchFailure kind : {FetchFailure::missing, FetchFailure::too_old, FetchFailure::not_logged_in,
                              FetchFailure::no_access, FetchFailure::too_large, FetchFailure::invalid,
                              FetchFailure::timeout, FetchFailure::failed}) {
        const std::string brief = pulsa::short_reason(kind, source);
        PULSA_CHECK(!brief.empty() && brief.size() < 50);
        PULSA_CHECK(!pulsa::explain({kind, "detail"}, source).empty());
        PULSA_CHECK(pulsa::fetch_failure_from(pulsa::to_string(kind)) == kind);
    }
    PULSA_CHECK(pulsa::short_reason(FetchFailure::not_logged_in, source) == "gh is not signed in as example-user");
    PULSA_CHECK(pulsa::github_link(source) == "https://github.com/example-org/knock-config/blob/main/pulsa/sites.yaml");
    auto back = pulsa::parse_github_link(pulsa::github_link(source));
    PULSA_CHECK(back && (*back)[0].repo == source.repo && (*back)[0].path == source.path);

    // The state keeps the kind, so the menu says it shortly without asking gh again.
    Folder folder;
    write(folder.path() / "pulsa.yaml", kHandWithSource);
    ScriptedFetcher fetcher;
    fetcher.error = pulsa::FetchError{FetchFailure::not_logged_in, "no login"};
    auto reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && (*reports)[0].failure == FetchFailure::not_logged_in);
    auto state = pulsa::source_state(folder.path(), "team");
    PULSA_CHECK(state && state->failure == FetchFailure::not_logged_in);
    auto loaded = pulsa::load_local(folder.path());
    PULSA_CHECK(loaded && loaded->problems.size() == 1 &&
                loaded->problems[0] == "Source team: gh is not signed in as example-user. See Settings.");
}

PULSA_TEST(an_invalid_remote_file_never_reaches_the_cache) {
    Folder folder;
    write(folder.path() / "pulsa.yaml", kHandWithSource);
    ScriptedFetcher fetcher;
    PULSA_CHECK(pulsa::refresh_sources(folder.path(), fetcher).has_value());
    const std::string cached = read(folder.path() / "cache" / "team.yaml");
    fetcher.sha = "sha-bad";
    fetcher.text = std::string{kRemote} + "    on_network_change: knock\n";
    auto reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && (*reports)[0].outcome == pulsa::RefreshOutcome::failed);
    PULSA_CHECK(read(folder.path() / "cache" / "team.yaml") == cached);
}

PULSA_TEST(a_taken_name_and_a_file_source_load_as_they_should) {
    Folder folder;
    write(folder.path() / "more.yaml", "version: 1\nsites:\n  - name: \"more\"\n    host: \"192.0.2.30\"\n    open: [\"7401/udp\"]\n");
    write(folder.path() / "pulsa.yaml", std::string{kHandWithSource} +
                                            "  - name: \"lab\"\n    host: \"192.0.2.21\"\n    open: [\"7202/udp\"]\n");
    {
        std::string text = read(folder.path() / "pulsa.yaml");
        const std::string anchor = "sites:\n  - name: \"home\"";
        text.replace(text.find(anchor), 0, "  - name: local\n    type: file\n    path: more.yaml\n");
        write(folder.path() / "pulsa.yaml", text);
    }
    ScriptedFetcher fetcher;
    auto reports = pulsa::refresh_sources(folder.path(), fetcher);
    PULSA_CHECK(reports && reports->size() == 2 && (*reports)[1].outcome == pulsa::RefreshOutcome::local);
    PULSA_CHECK(fetcher.calls == 1);
    auto loaded = pulsa::load_local(folder.path());
    const pulsa::LocalSite* lab = loaded ? find(*loaded, "lab") : nullptr;
    PULSA_CHECK(lab && lab->origin == pulsa::SiteOrigin::hand);  // the local one wins
    PULSA_CHECK(loaded && loaded->problems.size() == 1 && loaded->problems[0].find("left out") != std::string::npos);
    const pulsa::LocalSite* more = loaded ? find(*loaded, "more") : nullptr;
    PULSA_CHECK(more && more->origin == pulsa::SiteOrigin::source && more->source == "local");
}

PULSA_TEST(refresh_names_an_unknown_source) {
    Folder folder;
    write(folder.path() / "pulsa.yaml", kHandWithSource);
    ScriptedFetcher fetcher;
    PULSA_CHECK(!pulsa::refresh_sources(folder.path(), fetcher, "nobody").has_value());
    PULSA_CHECK(pulsa::refresh_sources(folder.path(), fetcher, "team").has_value());
}
