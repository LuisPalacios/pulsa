#include "pulsa/service.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>
#include <stop_token>
#include <thread>
#include <utility>

namespace pulsa {

namespace {

using Clock = std::chrono::system_clock;

struct Job {
    std::string name;
    std::uint64_t generation;
    Operation kind;
};

struct Entry {
    Site site;
    std::uint64_t generation = 0;
    std::vector<Status> statuses;
    std::optional<Operation> operation;  // one per site, from enqueue through completion
    std::optional<SystemTime> recheck_at;
};

std::vector<Status> initial(const Site& site) { return {Status::unknown(site.family)}; }

}  // namespace

const SiteView* Snapshot::find(std::string_view name) const {
    auto it = std::ranges::find(sites, name, &SiteView::name);
    return it == sites.end() ? nullptr : &*it;
}

std::string_view to_string(Accepted accepted) {
    switch (accepted) {
        case Accepted::yes:
            return "queued";
        case Accepted::unknown_site:
            return "no such site";
        case Accepted::busy:
            return "the site is busy with another command";
        case Accepted::no_close:
            return "the site has no close sequence";
    }
    return "queued";
}

struct Service::Impl {
    Impl(Network& net, SnapshotObserver callback, ServiceOptions chosen)
        : network(net), observer(std::move(callback)), options(chosen), latest(std::make_shared<Snapshot>()) {}

    Network& network;
    SnapshotObserver observer;
    ServiceOptions options;

    mutable std::mutex mutex;
    std::condition_variable_any wake;
    std::vector<Entry> entries;
    std::deque<Job> jobs;
    std::uint64_t next_generation = 1;
    std::uint64_t epoch = 0;  // grows on every network change
    std::optional<SystemTime> settle_at;
    bool dirty = false;
    std::shared_ptr<const Snapshot> latest;
    std::uint64_t revision = 0;

    std::jthread worker;  // last: it starts after every member above exists, and stops first

    Entry* find(std::string_view name) {
        auto it = std::ranges::find(entries, name, [](const Entry& e) -> const std::string& { return e.site.name; });
        return it == entries.end() ? nullptr : &*it;
    }

    // Under the lock: a new snapshot of every entry.
    std::shared_ptr<const Snapshot> make_snapshot() {
        auto snapshot = std::make_shared<Snapshot>();
        snapshot->revision = ++revision;
        snapshot->sites.reserve(entries.size());
        for (const Entry& entry : entries) {
            snapshot->sites.push_back(
                SiteView{entry.site.name, entry.statuses, entry.operation.has_value(), entry.operation});
        }
        return snapshot;
    }

    // Takes the lock in hand, publishes a snapshot and calls the observer without the lock. Only the
    // core's thread publishes, so the calls come one at a time and in revision order.
    void publish(std::unique_lock<std::mutex>& lock) {
        auto snapshot = make_snapshot();
        latest = snapshot;
        dirty = false;
        lock.unlock();
        if (observer) {
            observer(std::move(snapshot));
        }
    }

    Accepted enqueue(std::string_view name, Operation kind) {
        {
            std::scoped_lock lock{mutex};
            Entry* entry = find(name);
            if (!entry) {
                return Accepted::unknown_site;
            }
            if (entry->operation) {
                return Accepted::busy;
            }
            if (kind == Operation::close && entry->site.close.empty()) {
                return Accepted::no_close;
            }
            push(*entry, kind);
        }
        wake.notify_all();
        return Accepted::yes;
    }

    // Under the lock.
    void push(Entry& entry, Operation kind) {
        jobs.push_back(Job{entry.site.name, entry.generation, kind});
        entry.operation = kind;
        dirty = true;
    }

    // Under the lock: the next time a timer fires, if any.
    std::optional<SystemTime> next_deadline() const {
        std::optional<SystemTime> next = settle_at;
        for (const Entry& entry : entries) {
            if (entry.recheck_at && (!next || *entry.recheck_at < *next)) {
                next = entry.recheck_at;
            }
        }
        return next;
    }

    // Under the lock: the timers that are due become commands.
    void fire_timers(SystemTime now) {
        if (settle_at && *settle_at <= now) {
            settle_at.reset();
            for (Entry& entry : entries) {
                if (!entry.operation) {
                    bool knock = entry.site.on_network_change == NetworkChange::knock;
                    push(entry, knock ? Operation::open : Operation::check);
                }
            }
        }
        for (Entry& entry : entries) {
            if (entry.recheck_at && *entry.recheck_at <= now) {
                entry.recheck_at.reset();
                if (!entry.operation) {
                    push(entry, Operation::check);
                }
            }
        }
    }

    // Under the lock: a status from the engine, for the job of this generation and epoch.
    void apply(Entry& entry, const Status& status, bool& first) {
        if (first) {
            entry.statuses.clear();
            first = false;
        }
        auto same = std::ranges::find(entry.statuses, status.family(), &Status::family);
        if (same != entry.statuses.end()) {
            *same = status;
        } else {
            entry.statuses.push_back(status);
        }
        entry.recheck_at.reset();
        for (const Status& s : entry.statuses) {
            if (s.state() == State::open && s.estimated_until() &&
                (!entry.recheck_at || *s.estimated_until() < *entry.recheck_at)) {
                entry.recheck_at = s.estimated_until();
            }
        }
    }

    void run(const Job& job, std::uint64_t job_epoch, const Site& site, std::stop_token stop) {
        bool first = true;
        auto on_status = [&](std::string_view, const Status& status) {
            std::unique_lock lock{mutex};
            Entry* entry = find(job.name);
            if (!entry || entry->generation != job.generation || epoch != job_epoch) {
                return;  // the site changed, or the network did: this result describes neither any more
            }
            apply(*entry, status, first);
            publish(lock);
        };
        Engine engine{network, on_status, options.probe, stop};
        switch (job.kind) {
            case Operation::check:
                engine.check(site);
                break;
            case Operation::open:
                engine.open(site);
                break;
            case Operation::open_again:
                engine.open(site, true);
                break;
            case Operation::close:
                engine.close(site);
                break;
        }
    }

    void loop(std::stop_token stop) {
        std::unique_lock lock{mutex};
        while (!stop.stop_requested()) {
            auto ready = [&] {
                if (dirty || !jobs.empty()) {
                    return true;
                }
                auto next = next_deadline();
                return next.has_value() && *next <= Clock::now();
            };
            if (auto next = next_deadline()) {
                wake.wait_until(lock, stop, *next, ready);
            } else {
                wake.wait(lock, stop, ready);
            }
            if (stop.stop_requested()) {
                break;
            }
            fire_timers(Clock::now());

            std::optional<Job> job;
            Site site;
            while (!jobs.empty() && !job) {
                Job next = std::move(jobs.front());
                jobs.pop_front();
                Entry* entry = find(next.name);
                if (!entry || entry->generation != next.generation) {
                    continue;  // the site went away or changed while the command waited
                }
                site = entry->site;
                job = std::move(next);
                dirty = true;
            }
            if (dirty) {
                publish(lock);
                lock.lock();
            }
            if (!job) {
                continue;
            }

            std::uint64_t job_epoch = epoch;
            lock.unlock();
            run(*job, job_epoch, site, stop);
            lock.lock();
            if (Entry* entry = find(job->name); entry && entry->generation == job->generation) {
                entry->operation.reset();
                dirty = true;
            }
        }
        // Stopping: what an interrupted command reported is published once more, without busy flags
        // that nothing will clear.
        for (Entry& entry : entries) {
            entry.operation.reset();
        }
        jobs.clear();
        publish(lock);
    }
};

Service::Service(Network& network, SnapshotObserver observer, ServiceOptions options)
    : impl_(std::make_unique<Impl>(network, std::move(observer), options)) {
    impl_->worker = std::jthread{[impl = impl_.get()](std::stop_token stop) { impl->loop(std::move(stop)); }};
}

Service::~Service() {
    impl_->worker.request_stop();
    impl_->worker.join();
}

void Service::set_sites(std::vector<Site> sites) {
    {
        std::scoped_lock lock{impl_->mutex};
        std::vector<Entry> entries;
        entries.reserve(sites.size());
        for (Site& site : sites) {
            Entry* old = impl_->find(site.name);
            if (old && old->site == site) {
                entries.push_back(std::move(*old));
                continue;
            }
            Entry entry;
            entry.statuses = initial(site);
            entry.generation = impl_->next_generation++;
            entry.site = std::move(site);
            entries.push_back(std::move(entry));
        }
        impl_->entries = std::move(entries);
        impl_->dirty = true;
    }
    impl_->wake.notify_all();
}

Accepted Service::check(std::string_view site) { return impl_->enqueue(site, Operation::check); }

Accepted Service::open(std::string_view site, bool again) {
    return impl_->enqueue(site, again ? Operation::open_again : Operation::open);
}

Accepted Service::close(std::string_view site) { return impl_->enqueue(site, Operation::close); }

void Service::network_changed() {
    {
        std::scoped_lock lock{impl_->mutex};
        ++impl_->epoch;
        for (Entry& entry : impl_->entries) {
            entry.statuses = initial(entry.site);
            entry.recheck_at.reset();
        }
        impl_->settle_at = Clock::now() + impl_->options.settle;
        impl_->dirty = true;
    }
    impl_->wake.notify_all();
}

std::shared_ptr<const Snapshot> Service::snapshot() const {
    std::scoped_lock lock{impl_->mutex};
    // A caller can see queued work while the worker is in a probe. Leave publication to the worker.
    return impl_->dirty ? impl_->make_snapshot() : impl_->latest;
}

}  // namespace pulsa
