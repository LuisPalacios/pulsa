#include "pulsa/monitor.hpp"

#include <condition_variable>
#include <cstring>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
// After winsock2.h, which it needs.
#include <iphlpapi.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#if defined(__linux__)
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#elif defined(__APPLE__)
#include <net/route.h>
#endif
#endif

namespace pulsa {

std::string_view to_string(Change change) { return change == Change::resume ? "resume" : "network change"; }

namespace {

using Steady = std::chrono::steady_clock;

// The native event source: it calls poke for every event and nothing else.
class EventSource {
public:
    virtual ~EventSource() = default;
};

#if defined(_WIN32)

class WindowsSource final : public EventSource {
public:
    explicit WindowsSource(std::function<void()> poke) : poke_(std::move(poke)) {
        // The callbacks run on a thread of the system's pool; they only poke.
        if (NotifyUnicastIpAddressChange(AF_UNSPEC, &WindowsSource::on_address, this, FALSE, &address_) != NO_ERROR) {
            address_ = nullptr;
        }
        if (NotifyRouteChange2(AF_UNSPEC, &WindowsSource::on_route, this, FALSE, &route_) != NO_ERROR) {
            route_ = nullptr;
        }
    }
    ~WindowsSource() override {
        // Cancelling waits for a callback in flight, so none runs after this object is gone.
        if (address_) {
            CancelMibChangeNotify2(address_);
        }
        if (route_) {
            CancelMibChangeNotify2(route_);
        }
    }
    bool ok() const { return address_ != nullptr && route_ != nullptr; }

private:
    static void WINAPI on_address(PVOID self, PMIB_UNICASTIPADDRESS_ROW, MIB_NOTIFICATION_TYPE) {
        static_cast<WindowsSource*>(self)->poke_();
    }
    static void WINAPI on_route(PVOID self, PMIB_IPFORWARD_ROW2, MIB_NOTIFICATION_TYPE) {
        static_cast<WindowsSource*>(self)->poke_();
    }

    std::function<void()> poke_;
    HANDLE address_ = nullptr;
    HANDLE route_ = nullptr;
};

std::unique_ptr<EventSource> start_source(std::function<void()> poke) {
    auto source = std::make_unique<WindowsSource>(std::move(poke));
    if (!source->ok()) {
        return nullptr;
    }
    return source;
}

#else

// A socket of the system's routing messages, read on a thread of its own until a byte on the stop
// pipe ends it.
class SocketSource final : public EventSource {
public:
    SocketSource(int fd, std::function<void()> poke) : fd_(fd), poke_(std::move(poke)) {
        if (::pipe(stop_) != 0) {
            stop_[0] = stop_[1] = -1;
            return;
        }
        for (int end : stop_) {
            ::fcntl(end, F_SETFD, FD_CLOEXEC);
        }
        ::fcntl(fd_, F_SETFL, ::fcntl(fd_, F_GETFL, 0) | O_NONBLOCK);
        reader_ = std::jthread{[this] { read_loop(); }};
    }
    ~SocketSource() override {
        if (stop_[1] >= 0) {
            char byte = 0;
            [[maybe_unused]] auto written = ::write(stop_[1], &byte, 1);
        }
        if (reader_.joinable()) {
            reader_.join();
        }
        for (int end : stop_) {
            if (end >= 0) {
                ::close(end);
            }
        }
        ::close(fd_);
    }
    bool ok() const { return reader_.joinable(); }

private:
    void read_loop() {
        alignas(8) char buffer[16384];
        for (;;) {
            pollfd fds[2] = {{fd_, POLLIN, 0}, {stop_[0], POLLIN, 0}};
            if (::poll(fds, 2, -1) < 0) {
                if (errno == EINTR) {
                    continue;
                }
                return;
            }
            if (fds[1].revents != 0) {
                return;
            }
            bool relevant = false;
            for (;;) {
                ssize_t n = ::recv(fd_, buffer, sizeof buffer, 0);
                if (n < 0) {
                    // An overflow lost messages: read the whole state anyway.
                    relevant = relevant || errno == ENOBUFS;
                    if (errno == EINTR || errno == ENOBUFS) {
                        continue;
                    }
                    break;
                }
                relevant = relevant || matters(buffer, static_cast<std::size_t>(n));
            }
            if (relevant) {
                poke_();
            }
        }
    }

    static bool matters(const char* message, std::size_t size);

    int fd_;
    std::function<void()> poke_;
    int stop_[2] = {-1, -1};
    std::jthread reader_;
};

#if defined(__linux__)

// The groups carry only links, addresses and routes, and every one of them may matter.
bool SocketSource::matters(const char*, std::size_t size) { return size > 0; }

std::unique_ptr<EventSource> start_source(std::function<void()> poke) {
    int fd = ::socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
    if (fd < 0) {
        return nullptr;
    }
    sockaddr_nl address{};
    address.nl_family = AF_NETLINK;
    address.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR | RTMGRP_IPV4_ROUTE | RTMGRP_IPV6_ROUTE;
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
        ::close(fd);
        return nullptr;
    }
    auto source = std::make_unique<SocketSource>(fd, std::move(poke));
    if (!source->ok()) {
        return nullptr;
    }
    return source;
}

#elif defined(__APPLE__)

// The routing socket also carries neighbour entries by the dozen. An address or interface message
// matters; a route message matters when it is a route through a gateway, which a default route is.
bool SocketSource::matters(const char* message, std::size_t size) {
    if (size < sizeof(rt_msghdr)) {
        return false;
    }
    rt_msghdr header{};
    std::memcpy(&header, message, sizeof header);
    switch (header.rtm_type) {
        case RTM_NEWADDR:
        case RTM_DELADDR:
        case RTM_IFINFO:
            return true;
        case RTM_ADD:
        case RTM_DELETE:
        case RTM_CHANGE:
            return (header.rtm_flags & RTF_GATEWAY) != 0 && (header.rtm_flags & RTF_WASCLONED) == 0;
        default:
            return false;
    }
}

std::unique_ptr<EventSource> start_source(std::function<void()> poke) {
    int fd = ::socket(PF_ROUTE, SOCK_RAW, AF_UNSPEC);
    if (fd < 0) {
        return nullptr;
    }
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    auto source = std::make_unique<SocketSource>(fd, std::move(poke));
    if (!source->ok()) {
        return nullptr;
    }
    return source;
}

#else

bool SocketSource::matters(const char*, std::size_t) { return false; }
std::unique_ptr<EventSource> start_source(std::function<void()>) { return nullptr; }

#endif
#endif

}  // namespace

struct NetworkMonitor::Impl {
    Impl(ChangeObserver callback, MonitorOptions chosen)
        : observer(std::move(callback)), options(std::move(chosen)), last(options.read()) {}

    ChangeObserver observer;
    MonitorOptions options;

    mutable std::mutex mutex;
    std::condition_variable_any wake;
    bool poked = false;
    NetworkState last;

    std::unique_ptr<EventSource> source;
    std::jthread worker;

    void poke() {
        {
            std::scoped_lock lock{mutex};
            poked = true;
        }
        wake.notify_all();
    }

    void loop(std::stop_token stop) {
        std::unique_lock lock{mutex};
        auto last_wall = options.wall();
        auto next_tick = Steady::now() + options.tick;
        while (!stop.stop_requested()) {
            wake.wait_until(lock, stop, next_tick, [&] { return poked; });
            if (stop.stop_requested()) {
                break;
            }
            if (poked) {
                // The pause: the rest of a burst lands in it and costs nothing more.
                wake.wait_for(lock, stop, options.pause, [] { return false; });
                if (stop.stop_requested()) {
                    break;
                }
                poked = false;
            }
            if (Steady::now() >= next_tick) {
                next_tick = Steady::now() + options.tick;
            }
            // Between two passes the wall clock moves by a tick and a pause at most, unless the
            // machine slept, or the clock was set.
            auto wall = options.wall();
            auto moved = wall - last_wall;
            last_wall = wall;
            bool resumed = moved > 2 * (options.tick + options.pause) || moved < -options.tick;

            lock.unlock();
            NetworkState state = options.read();
            lock.lock();
            bool changed = state != last;
            last = state;
            if (changed || resumed) {
                lock.unlock();
                observer(resumed ? Change::resume : Change::network, state);
                lock.lock();
            }
        }
    }
};

NetworkMonitor::NetworkMonitor(ChangeObserver observer, MonitorOptions options)
    : impl_(std::make_unique<Impl>(std::move(observer), std::move(options))) {
    impl_->worker = std::jthread{[impl = impl_.get()](std::stop_token stop) { impl->loop(std::move(stop)); }};
    if (impl_->options.native_events) {
        impl_->source = start_source([impl = impl_.get()] { impl->poke(); });
    }
}

NetworkMonitor::~NetworkMonitor() {
    impl_->source.reset();  // no event arrives after this
    impl_->worker.request_stop();
    impl_->worker.join();
}

bool NetworkMonitor::listening() const { return impl_->source != nullptr; }

void NetworkMonitor::poke() { impl_->poke(); }

NetworkState NetworkMonitor::current() const {
    std::scoped_lock lock{impl_->mutex};
    return impl_->last;
}

}  // namespace pulsa
