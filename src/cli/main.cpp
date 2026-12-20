// pulsa: the command-line program, a thin layer over the core (design, section 3.1).
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <optional>
#include <print>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "pulsa/config.hpp"
#include "pulsa/engine.hpp"
#include "pulsa/gh.hpp"
#include "pulsa/monitor.hpp"
#include "pulsa/net.hpp"
#include "pulsa/paths.hpp"
#include "pulsa/sources.hpp"
#include "pulsa/store.hpp"
#include "pulsa/version.hpp"

namespace {

using Args = std::span<char* const>;

constexpr std::string_view kUsage = R"(usage: pulsa [--config-dir <folder>] <command>

commands:
  list                       the sites, where each comes from, and the shape of its sequences
  status [<site>...]         probe each site, or the ones named, and send nothing
  open <site> [--again]      probe, knock if it does not answer, and probe until it does;
                             --again knocks even when it answers
  close <site>               send the close sequence and probe until it stops answering
  check [<file>]             validate a file, or the configuration folder's files
  site add <name> --host <host> --open <steps> [options]
  site edit <name> [options] [--name <new name>]
  site remove <name>
  source add <account> <link> [--name <name>]
                             add the file a GitHub link names, read as that gh account; it is read
                             at once, so a wrong link or an account without access changes nothing
  source edit <name> [--account <account>] [--link <link>]
                             change the account or the link of a source that was added; the file
                             is read first, so a change that does not work changes nothing
  source remove <name>       remove a source that was added, and what the cache keeps of it
  source list                the sources and what the cache holds of each
  source refresh [<name>]    read each source, or the one named, through gh
  source accept <name> [--yes]
                             take a change that waits: it names the sites and fields, never values
  network [--watch]          the routable addresses and the default route of each family;
                             --watch prints every change and resume until it is stopped
  version                    the version and the commit

site options:
  --host <host>              a host name or a literal address
  --open <steps>             steps separated by commas, such as 7000/udp,8000/tcp
  --close <steps> | --no-close
  --delay <duration>         between knocks, such as 200ms
  --family auto|ipv4|ipv6
  --source-address <address> | --no-source-address
  --payload <hex>            the UDP payload; one zero byte by default
  --open-for <duration> | --no-open-for
  --on-network-change probe|knock
  --probe-port <port> [--probe-timeout <duration>] | --no-probe

A value given as "-" is read from the standard input. Other processes of this machine can read the
command line, so on a shared machine pass the host and the steps that way.

The configuration folder holds pulsa.yaml, written by hand and never rewritten by Pulsa, and
sites.yaml, Pulsa's own, which the site commands rewrite whole. The sites of the sources that
pulsa.yaml names come from a cache in the same folder, which only "source refresh" and the tray
update; gh reads a GitHub source as the account the source names.

exit codes: 0 confirmed, 1 failed, 2 usage, 3 sent to a site without a probe, so not confirmed.
)";

int usage_error(std::string_view message) {
    std::println(stderr, "pulsa: {}", message);
    std::println(stderr, "run \"pulsa help\" for the commands");
    return pulsa::kExitUsage;
}

int failure(std::string_view message) {
    std::println(stderr, "pulsa: {}", message);
    return pulsa::kExitFailed;
}

std::vector<std::string> split_steps(std::string_view text) {
    std::vector<std::string> steps;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t comma = text.find(',', start);
        std::string_view part = text.substr(start, comma == std::string_view::npos ? std::string_view::npos : comma - start);
        while (!part.empty() && part.front() == ' ') {
            part.remove_prefix(1);
        }
        while (!part.empty() && part.back() == ' ') {
            part.remove_suffix(1);
        }
        steps.emplace_back(part);
        if (comma == std::string_view::npos) {
            break;
        }
        start = comma + 1;
    }
    return steps;
}

// "-" reads one line from the standard input, so a secret stays off the command line.
std::optional<std::string> value_of(std::string_view raw) {
    if (raw != "-") {
        return std::string{raw};
    }
    std::string line;
    if (!std::getline(std::cin, line)) {
        return std::nullopt;
    }
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

// Parses the site options that follow the name; returns an error message on a bad one.
std::optional<std::string> parse_site_options(Args args, pulsa::SiteChange& change, bool allow_rename) {
    pulsa::SiteText& set = change.set;
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string_view arg = args[i];
        std::string_view name = arg;
        std::optional<std::string_view> inline_value;
        if (auto eq = arg.find('='); eq != std::string_view::npos && arg.starts_with("--")) {
            name = arg.substr(0, eq);
            inline_value = arg.substr(eq + 1);
        }
        auto flag = [&](bool& target) -> std::optional<std::string> {
            if (inline_value) {
                return std::string{name} + " takes no value";
            }
            target = true;
            return std::nullopt;
        };
        if (name == "--no-close") {
            if (auto e = flag(change.no_close)) {
                return e;
            }
            continue;
        }
        if (name == "--no-source-address") {
            if (auto e = flag(change.no_source_address)) {
                return e;
            }
            continue;
        }
        if (name == "--no-open-for") {
            if (auto e = flag(change.no_open_for)) {
                return e;
            }
            continue;
        }
        if (name == "--no-probe") {
            if (auto e = flag(change.no_probe)) {
                return e;
            }
            continue;
        }
        std::string_view raw;
        if (inline_value) {
            raw = *inline_value;
        } else if (i + 1 < args.size()) {
            raw = args[++i];
        } else {
            return std::string{name} + " needs a value";
        }
        auto value = value_of(raw);
        if (!value) {
            return std::string{name} + ": nothing to read on the standard input";
        }
        if (name == "--host") {
            set.host = *value;
        } else if (name == "--open") {
            set.open = split_steps(*value);
        } else if (name == "--close") {
            set.close = split_steps(*value);
        } else if (name == "--delay") {
            set.delay = *value;
        } else if (name == "--family") {
            set.family = *value;
        } else if (name == "--source-address") {
            set.source_address = *value;
        } else if (name == "--payload") {
            set.payload = *value;
        } else if (name == "--open-for") {
            set.open_for = *value;
        } else if (name == "--on-network-change") {
            set.on_network_change = *value;
        } else if (name == "--probe-port") {
            set.probe_port = *value;
        } else if (name == "--probe-timeout") {
            set.probe_timeout = *value;
        } else if (name == "--name" && allow_rename) {
            set.name = *value;
        } else {
            return "unknown option: " + std::string{name};
        }
    }
    return std::nullopt;
}

std::string shape(const pulsa::Site& site) {
    std::string text = std::to_string(site.open.size()) + " open step(s)";
    text += site.close.empty() ? ", no close" : ", " + std::to_string(site.close.size()) + " close step(s)";
    text += site.probe ? ", probe" : ", no probe";
    return text;
}

class Cli {
public:
    explicit Cli(std::filesystem::path folder) : folder_(std::move(folder)) {}

    int list() {
        auto config = pulsa::load_local(folder_);
        if (!config) {
            return failure(config.error());
        }
        if (config->sites.empty()) {
            std::println("no sites in {}; add one with \"pulsa site add\" or write {}", folder_.generic_string(),
                         pulsa::kHandFileName);
            return pulsa::kExitConfirmed;
        }
        for (const pulsa::LocalSite& entry : config->sites) {
            std::println("{}  ({}; {}){}", entry.site.name, where(entry), shape(entry.site), marks(entry));
        }
        print_problems(*config);
        return pulsa::kExitConfirmed;
    }

    int source(Args args) {
        if (args.empty()) {
            return usage_error("source needs list, refresh or accept");
        }
        std::string_view action = args[0];
        Args rest = args.subspan(1);
        if (action == "list") {
            if (!rest.empty()) {
                return usage_error("source list takes no argument");
            }
            return source_list();
        }
        if (action == "refresh") {
            if (rest.size() > 1) {
                return usage_error("source refresh takes at most one source");
            }
            return source_refresh(rest.empty() ? std::string_view{} : std::string_view{rest[0]});
        }
        if (action == "accept") {
            std::optional<std::string_view> name;
            bool yes = false;
            for (std::string_view arg : rest) {
                if (arg == "--yes") {
                    yes = true;
                } else if (!name && !arg.starts_with("--")) {
                    name = arg;
                } else {
                    return usage_error("source accept takes one source and --yes");
                }
            }
            if (!name) {
                return usage_error("source accept needs a source");
            }
            return source_accept(*name, yes);
        }
        if (action == "add") {
            return source_add(rest);
        }
        if (action == "edit") {
            return source_edit(rest);
        }
        if (action == "remove") {
            if (rest.size() != 1) {
                return usage_error("source remove takes one source");
            }
            if (auto done = pulsa::remove_source(folder_, rest[0]); !done) {
                return failure(done.error());
            }
            std::println("removed the source {}", std::string_view{rest[0]});
            return pulsa::kExitConfirmed;
        }
        return usage_error("unknown source action: " + std::string{action});
    }

    int status(Args names) {
        auto config = pulsa::load_local(folder_);
        if (!config) {
            return failure(config.error());
        }
        std::vector<const pulsa::Site*> sites;
        if (names.empty()) {
            for (const pulsa::LocalSite& entry : config->sites) {
                sites.push_back(&entry.site);
            }
        } else {
            for (std::string_view name : names) {
                const pulsa::LocalSite* entry = find(*config, name);
                if (entry == nullptr) {
                    return failure("no site is named " + std::string{name});
                }
                sites.push_back(&entry->site);
            }
        }
        auto network = pulsa::system_network();
        pulsa::Engine engine{*network, final_only()};
        int code = pulsa::kExitConfirmed;
        for (const pulsa::Site* site : sites) {
            for (const pulsa::Status& s : engine.check(*site)) {
                if (s.state() == pulsa::State::failed) {
                    code = pulsa::kExitFailed;
                }
            }
        }
        return code;
    }

    int open(Args args) {
        bool again = false;
        std::optional<std::string_view> name;
        for (std::string_view arg : args) {
            if (arg == "--again") {
                again = true;
            } else if (!name && !arg.starts_with("--")) {
                name = arg;
            } else {
                return usage_error("open takes one site and --again");
            }
        }
        if (!name) {
            return usage_error("open needs a site");
        }
        return operate(*name, true, [&](pulsa::Engine& engine, const pulsa::Site& site) {
            return pulsa::exit_code_for_open(engine.open(site, again));
        });
    }

    int close(Args args) {
        if (args.size() != 1) {
            return usage_error("close takes one site");
        }
        return operate(args[0], false, [](pulsa::Engine& engine, const pulsa::Site& site) {
            return pulsa::exit_code_for_close(engine.close(site));
        });
    }

    int check(Args args) {
        if (args.size() > 1) {
            return usage_error("check takes at most one file");
        }
        if (args.size() == 1) {
            std::filesystem::path file{args[0]};
            auto config = pulsa::load_config_file(file, pulsa::Origin::local);
            if (!config) {
                return failure(pulsa::to_string(config.error()));
            }
            std::println("{}: valid, {} site(s), {} source(s)", file.generic_string(), config->sites.size(),
                         config->sources.size());
            return pulsa::kExitConfirmed;
        }
        auto config = pulsa::load_local(folder_);
        if (!config) {
            return failure(config.error());
        }
        if (!config->hand_file && !config->sites_file) {
            return failure("no configuration in " + folder_.generic_string());
        }
        std::println("{}: valid, {} site(s), {} source(s)", folder_.generic_string(), config->sites.size(),
                     config->sources.size());
        return pulsa::kExitConfirmed;
    }

    int site(Args args) {
        if (args.size() < 2) {
            return usage_error("site needs add, edit or remove, and a name");
        }
        std::string_view action = args[0];
        std::string name{args[1]};
        Args rest = args.subspan(2);
        if (action == "add") {
            pulsa::SiteChange change;
            change.set.name = name;
            if (auto error = parse_site_options(rest, change, false)) {
                return usage_error(*error);
            }
            auto site = pulsa::build_site(change);
            if (!site) {
                return failure(site.error());
            }
            if (auto done = pulsa::add_site(folder_, *site); !done) {
                return failure(done.error());
            }
            std::println("added {} to {} ({})", site->name, pulsa::kSitesFileName, shape(*site));
            return pulsa::kExitConfirmed;
        }
        if (action == "edit") {
            auto config = pulsa::load_local(folder_);
            if (!config) {
                return failure(config.error());
            }
            const pulsa::LocalSite* entry = find(*config, name);
            if (entry == nullptr) {
                return failure("no site is named " + name);
            }
            if (entry->origin == pulsa::SiteOrigin::source) {
                return failure("the site " + name + " comes from the source " + entry->source +
                               "; it is changed there, not here");
            }
            const pulsa::Site* base = &entry->site;
            pulsa::SiteChange change;
            if (auto error = parse_site_options(rest, change, true)) {
                return usage_error(*error);
            }
            auto site = pulsa::build_site(change, base);
            if (!site) {
                return failure(site.error());
            }
            if (auto done = pulsa::replace_site(folder_, name, *site); !done) {
                return failure(done.error());
            }
            std::println("changed {} in {} ({})", site->name, pulsa::kSitesFileName, shape(*site));
            return pulsa::kExitConfirmed;
        }
        if (action == "remove") {
            if (!rest.empty()) {
                return usage_error("site remove takes a name and nothing else");
            }
            if (auto done = pulsa::remove_site(folder_, name); !done) {
                return failure(done.error());
            }
            std::println("removed {} from {}", name, pulsa::kSitesFileName);
            return pulsa::kExitConfirmed;
        }
        return usage_error("unknown site action: " + std::string{action});
    }

private:
    static const pulsa::LocalSite* find(const pulsa::LocalConfig& config, std::string_view name) {
        for (const pulsa::LocalSite& entry : config.sites) {
            if (entry.site.name == name) {
                return &entry;
            }
        }
        return nullptr;
    }

    static std::string where(const pulsa::LocalSite& entry) {
        if (entry.origin == pulsa::SiteOrigin::source) {
            return "source " + entry.source;
        }
        return std::string{pulsa::file_name(entry.origin)};
    }

    static std::string marks(const pulsa::LocalSite& entry) {
        std::string out;
        if (entry.held) {
            out += ", changed upstream: run pulsa source accept " + entry.source;
        }
        if (entry.stale) {
            out += ", from the cache";
        }
        return out;
    }

    static void print_problems(const pulsa::LocalConfig& config) {
        for (const std::string& problem : config.problems) {
            std::println(stderr, "pulsa: {}", problem);
        }
    }

    static std::string held_text(const std::vector<pulsa::HeldSite>& held) {
        std::string out;
        for (const pulsa::HeldSite& site : held) {
            out += "  " + site.name + ":";
            for (const std::string& field : site.fields) {
                out += " " + field;
            }
            out += "\n";
        }
        return out;
    }

    int source_list() {
        auto config = pulsa::load_local(folder_);
        if (!config) {
            return failure(config.error());
        }
        if (config->sources.empty()) {
            std::println("no sources in {}", pulsa::kHandFileName);
            return pulsa::kExitConfirmed;
        }
        for (const pulsa::Source& source : config->sources) {
            if (source.type == pulsa::SourceType::file) {
                std::println("{}  (file {})", source.name, source.path);
                continue;
            }
            const bool own = std::ranges::find(config->own_sources, source.name) != config->own_sources.end();
            std::println("{}  (github {} as {}: {} {} at {}; in {})", source.name, source.host, source.account,
                         source.repo, source.path, source.ref, own ? pulsa::kSitesFileName : pulsa::kHandFileName);
            auto state = pulsa::source_state(folder_, source.name);
            if (!state) {
                std::println("  cache: {}", state.error());
                continue;
            }
            if (state->cached) {
                std::println("  cached: blob {}, read {}", state->sha.substr(0, 12), state->fetched);
            } else {
                std::println("  not read yet");
            }
            if (!state->error.empty()) {
                std::println("  last refresh failed: {}", state->error);
            }
            if (!state->held.empty()) {
                std::print("  a change waits: run pulsa source accept {}\n{}", source.name, held_text(state->held));
            }
        }
        return pulsa::kExitConfirmed;
    }

    int source_add(Args args) {
        std::vector<std::string_view> plain;
        std::string_view name;
        for (std::size_t i = 0; i < args.size(); ++i) {
            std::string_view arg = args[i];
            if (arg == "--name" && i + 1 < args.size()) {
                name = args[++i];
            } else if (arg.starts_with("--name=")) {
                name = arg.substr(7);
            } else if (arg.starts_with("--")) {
                return usage_error("unknown option: " + std::string{arg});
            } else {
                plain.push_back(arg);
            }
        }
        if (plain.size() != 2) {
            return usage_error("source add takes an account and a link");
        }
        pulsa::GhFetcher fetcher;
        auto added = pulsa::save_github_source(folder_, {}, plain[0], plain[1], name, fetcher);
        if (!added) {
            return failure(added.error());
        }
        std::println("added the source {} to {}: {} site(s), read as {}", added->source.name, pulsa::kSitesFileName,
                     added->sites, added->source.account);
        return pulsa::kExitConfirmed;
    }

    int source_edit(Args args) {
        if (args.empty() || std::string_view{args[0]}.starts_with("--")) {
            return usage_error("source edit needs a source");
        }
        const std::string name{args[0]};
        std::optional<std::string> account;
        std::optional<std::string> link;
        for (std::size_t i = 1; i < args.size(); ++i) {
            std::string_view arg = args[i];
            if ((arg == "--account" || arg == "--link") && i + 1 < args.size()) {
                (arg == "--account" ? account : link) = std::string{args[++i]};
            } else if (arg.starts_with("--account=")) {
                account = std::string{arg.substr(10)};
            } else if (arg.starts_with("--link=")) {
                link = std::string{arg.substr(7)};
            } else {
                return usage_error("source edit takes a source, --account and --link");
            }
        }
        if (!account && !link) {
            return usage_error("source edit needs --account, --link or both");
        }
        auto config = pulsa::load_local(folder_);
        if (!config) {
            return failure(config.error());
        }
        auto found = std::ranges::find(config->sources, name, &pulsa::Source::name);
        if (found == config->sources.end()) {
            return failure("no source is named " + name);
        }
        pulsa::GhFetcher fetcher;
        auto saved = pulsa::save_github_source(folder_, name, account.value_or(found->account),
                                               link.value_or(pulsa::github_link(*found)), name, fetcher);
        if (!saved) {
            return failure(saved.error());
        }
        std::println("changed the source {}: {} site(s), read as {}", name, saved->sites, saved->source.account);
        return pulsa::kExitConfirmed;
    }

    int source_refresh(std::string_view only) {
        pulsa::GhFetcher fetcher;
        auto reports = pulsa::refresh_sources(folder_, fetcher, only);
        if (!reports) {
            return failure(reports.error());
        }
        if (reports->empty()) {
            std::println("no sources in {}", pulsa::kHandFileName);
            return pulsa::kExitConfirmed;
        }
        int code = pulsa::kExitConfirmed;
        for (const pulsa::RefreshReport& report : *reports) {
            switch (report.outcome) {
                case pulsa::RefreshOutcome::fetched:
                    std::println("{}: read, and the cache updated", report.source);
                    break;
                case pulsa::RefreshOutcome::unchanged:
                    std::println("{}: unchanged", report.source);
                    break;
                case pulsa::RefreshOutcome::local:
                    std::println("{}: a local file, read where it is", report.source);
                    break;
                case pulsa::RefreshOutcome::held:
                    std::print("{}: a change to known sites waits; review it and run pulsa source accept {}\n{}",
                               report.source, report.source, held_text(report.held));
                    break;
                case pulsa::RefreshOutcome::failed:
                    std::println(stderr, "pulsa: {}: {}", report.source, report.message);
                    code = pulsa::kExitFailed;
                    break;
            }
        }
        return code;
    }

    int source_accept(std::string_view name, bool yes) {
        auto state = pulsa::source_state(folder_, name);
        if (!state) {
            return failure(state.error());
        }
        if (state->held.empty()) {
            return failure("no change of the source " + std::string{name} + " waits to be accepted");
        }
        std::print("the source {} changes these sites:\n{}", name, held_text(state->held));
        if (!yes) {
            std::print("accept the change? [y/N] ");
            std::fflush(stdout);
            std::string answer;
            if (!std::getline(std::cin, answer) || (answer != "y" && answer != "Y" && answer != "yes")) {
                std::println("not accepted");
                return pulsa::kExitFailed;
            }
        }
        auto accepted = pulsa::accept_source(folder_, name);
        if (!accepted) {
            return failure(accepted.error());
        }
        std::println("accepted the change of {}", name);
        return pulsa::kExitConfirmed;
    }

    // Every state change, one line each.
    static pulsa::Observer progress() {
        return [](std::string_view site, const pulsa::Status& status) {
            std::println("{}: {}", site, pulsa::describe(status));
            std::fflush(stdout);
        };
    }

    // Only the end state of each family: status prints one line per site and family.
    static pulsa::Observer final_only() {
        return [](std::string_view site, const pulsa::Status& status) {
            switch (status.state()) {
                case pulsa::State::checking:
                case pulsa::State::knocking:
                case pulsa::State::verifying:
                    return;
                default:
                    std::println("{}: {}", site, pulsa::describe(status));
            }
        };
    }

    template <typename Operation>
    int operate(std::string_view name, bool opens, Operation operation) {
        auto config = pulsa::load_local(folder_);
        if (!config) {
            return failure(config.error());
        }
        const pulsa::LocalSite* entry = find(*config, name);
        if (entry == nullptr) {
            return failure("no site is named " + std::string{name});
        }
        if (opens && entry->held) {
            return failure("the site " + std::string{name} + " changed in the source " + entry->source +
                           "; review the change and run pulsa source accept " + entry->source + " first");
        }
        auto network = pulsa::system_network();
        pulsa::Engine engine{*network, progress()};
        return operation(engine, entry->site);
    }

    std::filesystem::path folder_;
};

// The network as the monitor sees it, once or on every change.
int network(Args rest) {
    bool watch = rest.size() == 1 && std::string_view{rest[0]} == "--watch";
    if (!rest.empty() && !watch) {
        return usage_error("network takes no argument but --watch");
    }
    if (!watch) {
        std::print("{}", pulsa::describe(pulsa::read_network_state()));
        return pulsa::kExitConfirmed;
    }
    pulsa::NetworkMonitor monitor{[](pulsa::Change change, const pulsa::NetworkState& state) {
        std::println("{}:", pulsa::to_string(change));
        std::print("{}", pulsa::describe(state));
        std::fflush(stdout);
    }};
    std::println("watching{}:", monitor.listening() ? "" : " without system events, by the periodic check alone");
    std::print("{}", pulsa::describe(monitor.current()));
    std::fflush(stdout);
    for (;;) {
        std::this_thread::sleep_for(std::chrono::hours{1});
    }
}

}  // namespace

int main(int argc, char** argv) {
    Args args{argv, static_cast<std::size_t>(argc)};
    args = args.subspan(1);
    std::optional<std::filesystem::path> folder;
    while (!args.empty() && std::string_view{args[0]}.starts_with("--config-dir")) {
        std::string_view arg = args[0];
        if (arg == "--config-dir" && args.size() >= 2) {
            folder = std::filesystem::path{args[1]};
            args = args.subspan(2);
        } else if (arg.starts_with("--config-dir=")) {
            folder = std::filesystem::path{std::string{arg.substr(13)}};
            args = args.subspan(1);
        } else {
            return usage_error("--config-dir needs a folder");
        }
    }
    if (args.empty()) {
        std::print(stderr, "{}", kUsage);
        return pulsa::kExitUsage;
    }
    std::string_view command = args[0];
    Args rest = args.subspan(1);
    if (command == "help" || command == "--help" || command == "-h") {
        std::print("{}", kUsage);
        return pulsa::kExitConfirmed;
    }
    if (command == "version" || command == "--version") {
        std::println("pulsa {} ({})", pulsa::kVersion, pulsa::kCommit.substr(0, 7));
        return pulsa::kExitConfirmed;
    }
    if (command == "network") {
        return network(rest);
    }
    if (!folder) {
        auto standard = pulsa::config_folder();
        if (!standard) {
            return failure("no configuration folder: " + standard.error());
        }
        folder = *standard;
    }
    Cli cli{*folder};
    if (command == "list" && rest.empty()) {
        return cli.list();
    }
    if (command == "status") {
        return cli.status(rest);
    }
    if (command == "open") {
        return cli.open(rest);
    }
    if (command == "close") {
        return cli.close(rest);
    }
    if (command == "check") {
        return cli.check(rest);
    }
    if (command == "site") {
        return cli.site(rest);
    }
    if (command == "source") {
        return cli.source(rest);
    }
    return usage_error("unknown command: " + std::string{command});
}
