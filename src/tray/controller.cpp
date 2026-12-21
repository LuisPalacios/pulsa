// The tray's controller: the configuration folder, the core's Service and the network monitor, and
// the view that follows them (design, sections 3.1, 3.5 and 4.2).
#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include "pulsa/site_state.hpp"
#include "pulsa/sources.hpp"
#include "pulsa/store.hpp"
#include "pulsa/tray.hpp"

namespace pulsa::tray {

namespace {

// The reading of the sources, on a thread of its own: gh can take a minute, and the UI never waits.
// The thread is detached and shares only this block, so the controller can end while gh still runs;
// done is cleared then, under the mutex, and the thread finds nothing to call.
struct Refresh {
    std::mutex mutex;
    std::function<void()> done;
    bool running = false;
    bool again = false;
};

}  // namespace

struct TrayController::Impl {
    Network& network;
    std::filesystem::path folder;
    Presenter presenter;
    ControllerOptions options;

    // The members below the mutex outlive the service and the monitor, which call back into them
    // until they stop: members are destroyed in the reverse order of their declaration.
    mutable std::mutex mutex;
    std::vector<Site> sites;
    SiteStatePublisher publisher{folder};
    std::vector<std::uint64_t> state_keys;
    std::string problem;
    SourceView sources;
    std::vector<std::filesystem::path> file_sources;
    std::vector<Source> remote_sources;
    std::vector<Source> requested;
    std::shared_ptr<const Snapshot> snapshot = std::make_shared<Snapshot>();
    std::optional<View> shown;

    Service service;
    std::optional<NetworkMonitor> monitor;

    Impl(Network& net, std::filesystem::path config_folder, Presenter callback, ControllerOptions chosen)
        : network(net),
          folder(std::move(config_folder)),
          presenter(std::move(callback)),
          options(std::move(chosen)),
          service(net, [this](std::shared_ptr<const Snapshot> latest) { on_snapshot(std::move(latest)); },
                  options.service) {}

    std::shared_ptr<Refresh> refresh = std::make_shared<Refresh>();

    // The folder's watcher: it reloads when a file of the configuration or the cache changes.
    std::mutex watch_mutex;
    std::condition_variable watch_wake;
    bool watch_stop = false;
    std::thread watcher;

    // The size and the time of each file that a load reads; any difference is a change.
    struct FileStamp {
        std::filesystem::path path;
        std::uintmax_t size;
        std::filesystem::file_time_type time;

        bool operator==(const FileStamp&) const = default;
    };

    std::vector<FileStamp> fingerprint() const {
        std::vector<FileStamp> out;
        std::error_code error;
        auto note = [&](const std::filesystem::path& path) {
            out.push_back({path, std::filesystem::file_size(path, error), std::filesystem::last_write_time(path, error)});
        };
        note(folder / kHandFileName);
        note(folder / kSitesFileName);
        std::vector<std::filesystem::path> paths;
        {
            std::scoped_lock lock{mutex};
            paths = file_sources;
        }
        for (const auto& path : paths) {
            note(path);
        }
        std::vector<std::filesystem::path> cached;
        for (const auto& entry : std::filesystem::directory_iterator(folder / kCacheFolderName, error)) {
            cached.push_back(entry.path());
        }
        std::ranges::sort(cached);
        for (const auto& path : cached) {
            note(path);
        }
        return out;
    }

    void watch(std::vector<FileStamp> seen) {
        std::unique_lock lock{watch_mutex};
        while (!watch_wake.wait_for(lock, options.watch_interval, [this] { return watch_stop; })) {
            lock.unlock();
            auto now = fingerprint();
            if (now != seen) {
                seen = std::move(now);
                reload(false);
                start_refresh(false);
            }
            lock.lock();
        }
    }

    View current() const { return build_view(*snapshot, sites, problem, sources); }

    // A native menu can still be open when a new snapshot arrives. Never invert a stale click.
    bool enabled(std::string_view id) const {
        std::scoped_lock lock{mutex};
        return shown && std::ranges::any_of(shown->menu, [&](const MenuItem& item) {
            return item.id == id && item.enabled && item.switch_state != SwitchState::none;
        });
    }

    // Reads the sources again unless a reading runs; then that one reads once more when it ends.
    void start_refresh(bool force = true) {
        {
            std::scoped_lock lock{mutex};
            // Cache writes wake the watcher too. Only a new source definition warrants another fetch.
            if (!options.fetcher || (!force && requested == remote_sources)) {
                return;
            }
            requested = remote_sources;
            if (requested.empty()) {
                return;
            }
        }
        std::shared_ptr<Refresh> shared = refresh;
        {
            std::scoped_lock lock{shared->mutex};
            if (!shared->done) {
                shared->done = [this] { reload(false); };
            }
            if (shared->running) {
                shared->again = true;
                return;
            }
            shared->running = true;
        }
        std::thread([shared, folder = folder, make = options.fetcher] {
            for (;;) {
                if (std::unique_ptr<Fetcher> fetcher = make()) {
                    (void)refresh_sources(folder, *fetcher);
                }
                std::scoped_lock lock{shared->mutex};
                if (shared->done) {
                    shared->done();
                }
                if (shared->again && shared->done) {
                    shared->again = false;
                    continue;
                }
                shared->running = false;
                return;
            }
        }).detach();
    }

    void on_snapshot(std::shared_ptr<const Snapshot> latest) {
        std::scoped_lock lock{mutex};
        if (latest->revision < snapshot->revision) {
            return;
        }
        snapshot = std::move(latest);
        present_locked();
    }

    // The presenter runs under the lock, so views reach it in the order they were built. It must not
    // call back into the controller.
    void present_locked() {
        View view = current();
        if (shown == view) {
            return;
        }
        std::vector<SiteState> states;
        states.reserve(state_keys.size());
        for (const auto& item : view.menu) {
            switch (item.switch_state) {
                case SwitchState::none: break;
                case SwitchState::on: states.push_back(SiteState::open); break;
                case SwitchState::off: states.push_back(SiteState::closed); break;
                case SwitchState::busy: states.push_back(SiteState::busy); break;
                case SwitchState::unknown: states.push_back(SiteState::unknown); break;
            }
        }
        publisher.publish(state_keys, states);
        shown = view;
        if (presenter) {
            presenter(view);
        }
    }

    // check_all: every site is probed, as at start and on a reload a person asked for. Otherwise only
    // a site that is new or whose definition changed, as after the sources were read again.
    // The interface, the reading of the sources and the watcher all reload: one at a time.
    std::mutex reload_mutex;

    void reload(bool check_all) {
        std::scoped_lock serial{reload_mutex};
        auto loaded = load_local(folder);
        if (!loaded) {
            std::scoped_lock lock{mutex};
            problem = loaded.error();
            present_locked();
            return;
        }
        std::vector<Site> next;
        SourceView next_sources;
        next.reserve(loaded->sites.size());
        for (const LocalSite& local : loaded->sites) {
            next.push_back(local.site);
            if (local.origin == SiteOrigin::source && local.held) {
                next_sources.held_sites.push_back(local.site.name);
                if (std::ranges::find(next_sources.held, local.source) == next_sources.held.end()) {
                    next_sources.held.push_back(local.source);
                }
            }
        }
        next_sources.problems = loaded->problems;
        auto keys = site_state_keys(next);
        {
            std::scoped_lock lock{mutex};
            auto before = std::exchange(sites, std::move(next));
            if (state_keys != keys) shown.reset();
            state_keys = std::move(keys);
            problem.clear();
            sources = std::move(next_sources);
            file_sources.clear();
            remote_sources.clear();
            for (const auto& source : loaded->sources) {
                if (source.type == SourceType::file) {
                    file_sources.push_back(folder / source.path);
                } else {
                    remote_sources.push_back(source);
                }
            }
            // Associate the new rows only with a snapshot of these definitions. Older callbacks
            // waiting on this lock cannot restore a previous confirmation under the new key.
            service.set_sites(sites);
            for (const Site& site : sites) {
                if (check_all || std::ranges::find(before, site) == before.end()) {
                    service.check(site.name);
                }
            }
            snapshot = service.snapshot();
            present_locked();
        }
    }
};

TrayController::TrayController(Network& network, std::filesystem::path folder, Presenter presenter,
                               ControllerOptions options)
    : impl_(std::make_unique<Impl>(network, std::move(folder), std::move(presenter), std::move(options))) {
    const bool watch = impl_->options.watch_interval.count() > 0;
    auto seen = watch ? impl_->fingerprint() : std::vector<Impl::FileStamp>{};
    impl_->reload(true);
    impl_->start_refresh();
    if (watch) {
        impl_->watcher = std::thread(&Impl::watch, impl_.get(), std::move(seen));
    }
    if (impl_->options.watch_network) {
        Impl* impl = impl_.get();
        impl_->monitor.emplace([impl](Change, const NetworkState&) { impl->service.network_changed(); },
                               impl_->options.monitor);
    }
}

TrayController::~TrayController() {
    {
        std::scoped_lock lock{impl_->watch_mutex};
        impl_->watch_stop = true;
    }
    impl_->watch_wake.notify_all();
    if (impl_->watcher.joinable()) {
        impl_->watcher.join();
    }
    // A reading of the sources that still runs finds nothing to call when it ends.
    std::scoped_lock lock{impl_->refresh->mutex};
    impl_->refresh->done = nullptr;
}

void TrayController::reload() {
    impl_->reload(true);
    impl_->start_refresh();
}

bool TrayController::choose(std::string_view id) {
    auto action = parse_action(id);
    if (!action) {
        return false;
    }
    switch (action->verb) {
        case Verb::settings:
        case Verb::about:
        case Verb::quit:
        case Verb::accept:
            return false;
        case Verb::open:
        case Verb::close: {
            if (!impl_->enabled(id)) {
                return false;
            }
            const auto result = action->verb == Verb::open ? impl_->service.open(action->site)
                                                           : impl_->service.close(action->site);
            if (result != Accepted::yes) {
                return false;
            }
            // Reflect the click even while the worker is waiting for another site's probe.
            impl_->on_snapshot(impl_->service.snapshot());
            return true;
        }
    }
    return false;
}

std::string TrayController::describe_change(std::string_view source) const {
    auto state = source_state(impl_->folder, source);
    if (!state) {
        return state.error();
    }
    std::string text;
    for (const HeldSite& site : state->held) {
        text += site.name + ":";
        for (const std::string& field : site.fields) {
            text += " " + field;
        }
        text += "\n";
    }
    return text;
}

bool TrayController::accept(std::string_view source) {
    const bool done = accept_source(impl_->folder, source).has_value();
    impl_->reload(false);
    return done;
}

View TrayController::view() const {
    std::scoped_lock lock{impl_->mutex};
    return impl_->current();
}

}  // namespace pulsa::tray
