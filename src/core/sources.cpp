#include "pulsa/sources.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <format>
#include <optional>
#include <system_error>

#include "pulsa/files.hpp"
#include "pulsa/store.hpp"

namespace pulsa {
namespace {

std::filesystem::path cache_folder(const std::filesystem::path& folder) { return folder / kCacheFolderName; }

std::filesystem::path copy_path(const std::filesystem::path& folder, std::string_view name) {
    return cache_folder(folder) / (std::string{name} + ".yaml");
}
std::filesystem::path pending_path(const std::filesystem::path& folder, std::string_view name) {
    return cache_folder(folder) / (std::string{name} + ".pending.yaml");
}
std::filesystem::path state_path(const std::filesystem::path& folder, std::string_view name) {
    return cache_folder(folder) / (std::string{name} + ".state");
}

// The state file: one "key=value" per line, values on one line.
struct StateFile {
    std::string sha;
    std::string pending;
    std::string fetched;
    std::string error;
    std::string kind;  // the FetchFailure of error, when known
};

std::string one_line(std::string text) {
    std::ranges::replace(text, '\n', ' ');
    std::ranges::replace(text, '\r', ' ');
    return text;
}

std::expected<StateFile, std::string> read_state(const std::filesystem::path& folder, std::string_view name) {
    auto text = read_optional_file(state_path(folder, name), 64 * 1024);
    if (!text) {
        return std::unexpected(text.error());
    }
    StateFile state;
    if (!*text) {
        return state;
    }
    std::string_view rest = **text;
    while (!rest.empty()) {
        const auto end = std::min(rest.find('\n'), rest.size());
        std::string_view line = rest.substr(0, end);
        rest.remove_prefix(std::min(end + 1, rest.size()));
        const auto equals = line.find('=');
        if (equals == std::string_view::npos) {
            continue;
        }
        const std::string_view key = line.substr(0, equals);
        std::string value{line.substr(equals + 1)};
        if (key == "sha") state.sha = value;
        else if (key == "pending") state.pending = value;
        else if (key == "fetched") state.fetched = value;
        else if (key == "error") state.error = value;
        else if (key == "kind") state.kind = value;
    }
    return state;
}

std::expected<void, std::string> write_state(const std::filesystem::path& folder, std::string_view name,
                                             const StateFile& state) {
    const std::string text = "sha=" + one_line(state.sha) + "\npending=" + one_line(state.pending) +
                             "\nfetched=" + one_line(state.fetched) + "\nerror=" + one_line(state.error) +
                             "\nkind=" + one_line(state.kind) + "\n";
    return write_private_file(state_path(folder, name), text);
}

std::string now_utc() {
    return std::format("{:%Y-%m-%d %H:%M:%S} UTC",
                       std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now()));
}

std::string label(std::string_view name) { return "source " + std::string{name}; }

std::expected<std::optional<Config>, std::string> read_copy(const std::filesystem::path& path, std::string_view name) {
    auto text = read_optional_file(path, kMaxFileBytes);
    if (!text) {
        return std::unexpected(text.error());
    }
    if (!*text) {
        return std::optional<Config>{};
    }
    auto config = load_config(**text, label(name), Origin::remote);
    if (!config) {
        return std::unexpected(to_string(config.error()));
    }
    return std::optional<Config>{std::move(*config)};
}

void remove_quietly(const std::filesystem::path& path) {
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
}

RefreshReport refresh_one(const std::filesystem::path& folder, const Source& source, Fetcher& fetcher) {
    RefreshReport report{source.name, RefreshOutcome::failed, {}, std::nullopt, {}};
    if (source.type == SourceType::file) {
        report.outcome = RefreshOutcome::local;
        return report;
    }
    auto state = read_state(folder, source.name);
    if (!state) {
        report.message = state.error();
        return report;
    }
    auto fail = [&](std::string message, std::optional<FetchFailure> kind = std::nullopt) {
        state->error = message;
        state->kind = kind ? std::string{to_string(*kind)} : std::string{};
        report.failure = kind;
        state->fetched = now_utc();
        if (auto written = write_state(folder, source.name, *state); !written) {
            message += "; and the cache could not be written: " + written.error();
        }
        report.message = std::move(message);
        return report;
    };
    if (auto ready = ensure_private_folder(cache_folder(folder)); !ready) {
        report.message = ready.error();
        return report;
    }

    auto file = fetcher.fetch(source);
    if (!file) {
        return fail(explain(file.error(), source), file.error().failure);
    }
    auto incoming = load_config(file->text, label(source.name), Origin::remote);
    if (!incoming) {
        return fail(explain(FetchError{FetchFailure::invalid, to_string(incoming.error())}, source),
                    FetchFailure::invalid);
    }
    auto accepted = read_copy(copy_path(folder, source.name), source.name);
    if (!accepted) {
        return fail("the cached copy cannot be read: " + accepted.error());
    }

    auto take = [&](RefreshOutcome outcome) {
        if (auto written = write_private_file(copy_path(folder, source.name), file->text); !written) {
            return fail(written.error());
        }
        remove_quietly(pending_path(folder, source.name));
        state->sha = file->sha;
        state->pending.clear();
        state->error.clear();
        state->kind.clear();
        state->fetched = now_utc();
        if (auto written = write_state(folder, source.name, *state); !written) {
            report.message = written.error();
            return report;
        }
        report.outcome = outcome;
        return report;
    };

    if (!*accepted) {
        return take(RefreshOutcome::fetched);
    }
    if (file->sha == state->sha && state->pending.empty()) {
        return take(RefreshOutcome::unchanged);
    }
    std::vector<HeldSite> held = held_changes(**accepted, *incoming);
    if (held.empty()) {
        return take(file->sha == state->sha ? RefreshOutcome::unchanged : RefreshOutcome::fetched);
    }
    if (auto written = write_private_file(pending_path(folder, source.name), file->text); !written) {
        return fail(written.error());
    }
    state->pending = file->sha;
    state->error.clear();
    state->kind.clear();
    state->fetched = now_utc();
    if (auto written = write_state(folder, source.name, *state); !written) {
        report.message = written.error();
        return report;
    }
    report.outcome = RefreshOutcome::held;
    report.held = std::move(held);
    return report;
}

std::expected<Source, std::string> find_source(const std::filesystem::path& folder, std::string_view name) {
    auto local = load_local(folder);
    if (!local) {
        return std::unexpected(local.error());
    }
    for (const Source& source : local->sources) {
        if (source.name == name) {
            return source;
        }
    }
    return std::unexpected("no source is named " + std::string{name} + " in " + kHandFileName);
}

}  // namespace

std::string_view to_string(RefreshOutcome outcome) {
    switch (outcome) {
        case RefreshOutcome::fetched: return "fetched";
        case RefreshOutcome::unchanged: return "unchanged";
        case RefreshOutcome::held: return "held";
        case RefreshOutcome::failed: return "failed";
        case RefreshOutcome::local: return "local";
    }
    return "failed";
}

void add_source_sites(const std::filesystem::path& folder, LocalConfig& config) {
    for (const Source& source : config.sources) {
        Config sites;
        std::vector<std::string> held;
        bool stale = false;
        if (source.type == SourceType::file) {
            std::filesystem::path path{source.path};
            if (path.is_relative()) {
                path = folder / path;
            }
            auto loaded = load_config_file(path, Origin::local);
            if (!loaded) {
                config.problems.push_back(label(source.name) + ": " + to_string(loaded.error()));
                continue;
            }
            if (!loaded->sources.empty()) {
                config.problems.push_back(label(source.name) + ": its file names sources, and a source cannot");
                continue;
            }
            sites = std::move(*loaded);
        } else {
            auto state = source_state(folder, source.name);
            if (!state) {
                config.problems.push_back(label(source.name) + ": " + state.error());
                continue;
            }
            // A menu line: short, in plain words; the settings window and the CLI say the rest.
            const std::string reason = state->failure ? short_reason(*state->failure, source)
                                                      : std::string{"could not be read"};
            if (!state->cached) {
                config.problems.push_back("Source " + source.name + ": " +
                                          (state->error.empty() ? std::string{"not read yet"} : reason) +
                                          (state->error.empty() ? "" : ". See Settings."));
                continue;
            }
            auto copy = read_copy(copy_path(folder, source.name), source.name);
            if (!copy || !*copy) {
                config.problems.push_back(label(source.name) + ": " + (copy ? std::string{"no cached copy"} : copy.error()));
                continue;
            }
            sites = std::move(**copy);
            for (const HeldSite& site : state->held) {
                held.push_back(site.name);
            }
            if (!state->error.empty()) {
                stale = true;
                config.problems.push_back("Source " + source.name + ": the saved copy, as " + reason +
                                          ". See Settings.");
            }
            if (!state->held.empty()) {
                config.problems.push_back(label(source.name) + ": a change to " + std::to_string(state->held.size()) +
                                          " known site(s) waits to be accepted");
            }
        }
        for (Site& site : sites.sites) {
            const bool taken = std::ranges::any_of(config.sites, [&](const LocalSite& other) {
                return other.site.name == site.name;
            });
            if (taken) {
                config.problems.push_back(label(source.name) + ": the site " + site.name +
                                          " is left out, because another site has that name");
                continue;
            }
            const bool is_held = std::ranges::find(held, site.name) != held.end();
            config.sites.push_back({std::move(site), SiteOrigin::source, source.name, is_held, stale});
        }
    }
}

namespace {

void add_changed_fields(const Site& known, const Site& next, std::vector<std::string>& fields) {
    if (known.host != next.host) fields.emplace_back("host");
    if (known.open != next.open) fields.emplace_back("open");
    if (known.close != next.close) fields.emplace_back("close");
    if (known.probe != next.probe) fields.emplace_back("probe");
}

// A new site that keeps the host, the open sequence or the close sequence of a site gone in the same
// reading is that site renamed: otherwise a rename would carry a changed host or sequence in unheld.
bool same_server(const Site& gone, const Site& added) {
    return gone.host == added.host || gone.open == added.open || (!gone.close.empty() && gone.close == added.close);
}

}  // namespace

std::vector<HeldSite> held_changes(const Config& accepted, const Config& incoming) {
    std::vector<HeldSite> held;
    for (const Site& next : incoming.sites) {
        auto known = std::ranges::find(accepted.sites, next.name, &Site::name);
        if (known == accepted.sites.end()) {
            continue;
        }
        HeldSite change{next.name, {}};
        add_changed_fields(*known, next, change.fields);
        if (!change.fields.empty()) {
            held.push_back(std::move(change));
        }
    }
    // A renamed site is held under its old name, the one the menu shows until the change is accepted.
    std::vector<const Site*> added;
    for (const Site& next : incoming.sites) {
        if (std::ranges::find(accepted.sites, next.name, &Site::name) == accepted.sites.end()) {
            added.push_back(&next);
        }
    }
    for (const Site& known : accepted.sites) {
        if (std::ranges::find(incoming.sites, known.name, &Site::name) != incoming.sites.end()) {
            continue;
        }
        auto renamed = std::ranges::find_if(added, [&](const Site* next) { return same_server(known, *next); });
        if (renamed == added.end()) {
            continue;
        }
        HeldSite change{known.name, {"name"}};
        add_changed_fields(known, **renamed, change.fields);
        held.push_back(std::move(change));
        added.erase(renamed);
    }
    return held;
}

namespace {

// Removes what the cache keeps of a source that pulsa.yaml no longer names as a GitHub source, as
// after a rename. Only the cache's own kinds of file go; anything else in the folder stays.
void forget_gone_sources(const std::filesystem::path& folder, const std::vector<Source>& sources) {
    std::vector<std::filesystem::path> kept;
    for (const Source& source : sources) {
        if (source.type == SourceType::github) {
            kept.push_back(copy_path(folder, source.name).filename());
            kept.push_back(pending_path(folder, source.name).filename());
            kept.push_back(state_path(folder, source.name).filename());
        }
    }
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(cache_folder(folder), error)) {
        const std::filesystem::path name = entry.path().filename();
        const std::string text = name.string();
        const bool ours = text.ends_with(".yaml") || text.ends_with(".state");
        if (!ours || !entry.is_regular_file(error) || std::ranges::find(kept, name) != kept.end()) {
            continue;
        }
        std::filesystem::remove(entry.path(), error);
    }
}

}  // namespace

void forget_source(const std::filesystem::path& folder, std::string_view name) {
    std::error_code error;
    std::filesystem::remove(copy_path(folder, name), error);
    std::filesystem::remove(pending_path(folder, name), error);
    std::filesystem::remove(state_path(folder, name), error);
}

std::expected<std::vector<RefreshReport>, std::string> refresh_sources(const std::filesystem::path& folder,
                                                                      Fetcher& fetcher, std::string_view only) {
    auto local = load_local(folder);
    if (!local) {
        return std::unexpected(local.error());
    }
    std::vector<RefreshReport> reports;
    for (const Source& source : local->sources) {
        if (!only.empty() && source.name != only) {
            continue;
        }
        reports.push_back(refresh_one(folder, source, fetcher));
    }
    if (!only.empty() && reports.empty()) {
        return std::unexpected("no source is named " + std::string{only} + " in " + kHandFileName);
    }
    if (only.empty()) {
        forget_gone_sources(folder, local->sources);
    }
    return reports;
}

std::expected<SourceState, std::string> source_state(const std::filesystem::path& folder, std::string_view name) {
    auto state = read_state(folder, name);
    if (!state) {
        return std::unexpected(state.error());
    }
    SourceState out;
    out.sha = state->sha;
    out.fetched = state->fetched;
    out.error = state->error;
    out.failure = fetch_failure_from(state->kind);
    auto accepted = read_copy(copy_path(folder, name), name);
    if (!accepted) {
        return std::unexpected(accepted.error());
    }
    out.cached = accepted->has_value();
    if (!state->pending.empty() && out.cached) {
        auto pending = read_copy(pending_path(folder, name), name);
        if (!pending) {
            return std::unexpected(pending.error());
        }
        if (*pending) {
            out.held = held_changes(**accepted, **pending);
        }
    }
    return out;
}

std::expected<std::vector<HeldSite>, std::string> accept_source(const std::filesystem::path& folder,
                                                                std::string_view name) {
    auto source = find_source(folder, name);
    if (!source) {
        return std::unexpected(source.error());
    }
    auto state = read_state(folder, name);
    if (!state) {
        return std::unexpected(state.error());
    }
    auto text = read_optional_file(pending_path(folder, name), kMaxFileBytes);
    if (!text) {
        return std::unexpected(text.error());
    }
    if (state->pending.empty() || !*text) {
        return std::unexpected("no change of the source " + std::string{name} + " waits to be accepted");
    }
    auto pending = load_config(**text, label(name), Origin::remote);
    if (!pending) {
        return std::unexpected(to_string(pending.error()));
    }
    std::vector<HeldSite> held;
    if (auto accepted = read_copy(copy_path(folder, name), name); accepted && *accepted) {
        held = held_changes(**accepted, *pending);
    }
    if (auto written = write_private_file(copy_path(folder, name), **text); !written) {
        return std::unexpected(written.error());
    }
    remove_quietly(pending_path(folder, name));
    state->sha = state->pending;
    state->pending.clear();
    if (auto written = write_state(folder, name, *state); !written) {
        return std::unexpected(written.error());
    }
    return held;
}

namespace {

std::string percent_decode(std::string_view text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            const int high = hex(text[i + 1]);
            const int low = hex(text[i + 2]);
            if (high >= 0 && low >= 0) {
                out += static_cast<char>(high * 16 + low);
                i += 2;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

std::string join(const std::vector<std::string>& parts, std::size_t from, std::size_t to) {
    std::string out;
    for (std::size_t i = from; i < to; ++i) {
        if (!out.empty()) {
            out += '/';
        }
        out += parts[i];
    }
    return out;
}

// Serves a file already read, so the first refresh of a new source does not ask gh again.
class ReadFile : public Fetcher {
public:
    explicit ReadFile(RemoteFile file) : file_(std::move(file)) {}
    std::expected<RemoteFile, FetchError> fetch(const Source&) override { return file_; }

private:
    RemoteFile file_;
};

}  // namespace

std::expected<std::vector<GithubLink>, std::string> parse_github_link(std::string_view url) {
    const std::string hint = ". Paste the GitHub file page or its raw link";
    std::string_view rest = url;
    while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t')) rest.remove_prefix(1);
    while (!rest.empty() && (rest.back() == ' ' || rest.back() == '\t' || rest.back() == '\r' || rest.back() == '\n')) {
        rest.remove_suffix(1);
    }
    if (!rest.starts_with("https://")) {
        return std::unexpected("the link must start with https://" + hint);
    }
    rest.remove_prefix(8);
    // A private raw link can carry temporary credentials. Only the repository coordinates go to gh.
    rest = rest.substr(0, rest.find_first_of("?#"));
    const std::string invalid = "the link does not name a file" + hint;
    std::vector<std::string> parts;
    for (std::size_t start = 0; start <= rest.size();) {
        std::size_t slash = rest.find('/', start);
        std::string_view part = rest.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
        auto decoded = percent_decode(part);
        if (decoded.empty() || decoded == "." || decoded == ".." ||
            std::ranges::any_of(decoded, [](unsigned char c) { return c < 32 || c == 127; })) {
            return std::unexpected(invalid);
        }
        parts.push_back(std::move(decoded));
        if (slash == std::string_view::npos) break;
        start = slash + 1;
    }
    if (parts.size() < 5 || parts[1].contains('/') || parts[2].contains('/')) {
        return std::unexpected(invalid);
    }
    GithubLink base;
    base.host = parts[0];
    std::ranges::transform(base.host, base.host.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const bool raw_host = base.host == "raw.githubusercontent.com";
    if (raw_host) {
        base.host = "github.com";
    } else if (base.host.starts_with("www.")) {
        base.host.erase(0, 4);
    }
    if (!is_valid_host(base.host)) {
        return std::unexpected("the link's host is not a host name" + hint);
    }
    const bool raw = raw_host || (base.host == "github.com" && parts[3] == "raw");
    if (!raw && parts[3] != "blob") {
        return std::unexpected(invalid);
    }
    std::size_t ref = raw_host ? 3 : 4;
    if (raw && parts.size() >= ref + 2 && parts[ref] == "refs" &&
        (parts[ref + 1] == "heads" || parts[ref + 1] == "tags")) {
        ref += 2;
    }
    if (parts.size() < ref + 2) {
        return std::unexpected(invalid);
    }
    base.repo = parts[1] + "/" + parts[2];
    std::vector<GithubLink> readings;
    for (std::size_t split = ref + 1; split < parts.size(); ++split) {
        GithubLink link = base;
        link.ref = join(parts, ref, split);
        link.path = join(parts, split, parts.size());
        readings.push_back(std::move(link));
    }
    return readings;
}

std::string default_source_name(const GithubLink& link) {
    std::string file = link.path.substr(link.path.rfind('/') == std::string::npos ? 0 : link.path.rfind('/') + 1);
    return file.substr(0, file.find('.'));
}

std::string github_link(const Source& source) {
    const std::string host = source.host.empty() ? std::string{"github.com"} : source.host;
    const std::string ref = source.ref.empty() ? std::string{"main"} : source.ref;
    std::string link = "https://" + host + "/";
    for (char c : source.repo + "/blob/" + ref + "/" + source.path) {
        if (c == ' ') link += "%20";
        else if (c == '%') link += "%25";
        else if (c == '#') link += "%23";
        else if (c == '?') link += "%3F";
        else link += c;
    }
    return link;
}

std::expected<SavedSource, std::string> save_github_source(const std::filesystem::path& folder,
                                                           std::string_view replacing, std::string_view account,
                                                           std::string_view url, std::string_view name,
                                                           Fetcher& fetcher) {
    if (account.empty()) {
        return std::unexpected(std::string{"Write the gh account that can open the file."});
    }
    if (url.empty()) {
        return std::unexpected(std::string{"Paste the GitHub file page or its raw link."});
    }
    auto readings = parse_github_link(url);
    if (!readings) {
        std::string why = readings.error();
        why.front() = static_cast<char>(std::toupper(static_cast<unsigned char>(why.front())));
        return std::unexpected(why + ".");
    }
    auto source_for = [&](const GithubLink& link) {
        Source source;
        source.name = !name.empty() ? std::string{name}
                      : !replacing.empty() ? std::string{replacing}
                                           : default_source_name(link);
        source.type = SourceType::github;
        source.host = link.host;
        source.account = std::string{account};
        source.repo = link.repo;
        source.path = link.path;
        source.ref = link.ref;
        return source;
    };
    if (!is_valid_name(source_for(readings->front()).name)) {
        return std::unexpected(std::string{"The source needs a name of 1 to 64 letters, digits, dots, hyphens or underscores."});
    }
    std::optional<std::pair<FetchError, Source>> first_error;
    for (const GithubLink& link : *readings) {
        Source source = source_for(link);
        auto file = fetcher.fetch(source);
        if (!file) {
            if (!first_error) {
                first_error.emplace(file.error(), source);
            }
            // Only "not found" can mean another reading of a branch with slashes.
            if (file.error().failure == FetchFailure::no_access) {
                continue;
            }
            break;
        }
        auto config = load_config(file->text, source.name, Origin::remote);
        if (!config) {
            return std::unexpected(explain(FetchError{FetchFailure::invalid, to_string(config.error())}, source));
        }
        auto written = replacing.empty() ? add_source(folder, source) : replace_source(folder, replacing, source);
        if (!written) {
            return std::unexpected(written.error());
        }
        // What the cache held belongs to the old account and link: the file just read replaces it.
        if (!replacing.empty()) {
            forget_source(folder, replacing);
        }
        ReadFile read{std::move(*file)};
        auto reports = refresh_sources(folder, read, source.name);
        if (!reports || reports->empty() || reports->front().outcome == RefreshOutcome::failed) {
            const std::string why = !reports ? reports.error()
                                    : reports->empty() ? std::string{"nothing was read"}
                                                       : reports->front().message;
            return std::unexpected("The source was saved, but its file could not be kept: " + why);
        }
        return SavedSource{std::move(source), config->sites.size()};
    }
    if (!first_error) {
        return std::unexpected(std::string{"The file could not be read."});
    }
    return std::unexpected(explain(first_error->first, first_error->second));
}

}  // namespace pulsa
