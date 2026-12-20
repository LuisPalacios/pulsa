#include "pulsa/net.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
// After winsock2.h, which it needs.
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace pulsa {
namespace {

using std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;

#if defined(_WIN32)
using socket_t = SOCKET;
constexpr socket_t kNoSocket = INVALID_SOCKET;
constexpr int kRefused = WSAECONNREFUSED;
constexpr int kTimedOut = WSAETIMEDOUT;

int last_error() { return WSAGetLastError(); }
bool in_progress(int error) { return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS; }
void close_socket(socket_t s) { closesocket(s); }
bool set_nonblocking(socket_t s) {
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
}

// Winsock needs WSAStartup once per process before any call.
void ensure_sockets() {
    static const bool started = [] {
        WSADATA data{};
        return WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }();
    (void)started;
}
#else
using socket_t = int;
constexpr socket_t kNoSocket = -1;
constexpr int kRefused = ECONNREFUSED;
constexpr int kTimedOut = ETIMEDOUT;

int last_error() { return errno; }
bool in_progress(int error) { return error == EINPROGRESS || error == EWOULDBLOCK || error == EAGAIN; }
void close_socket(socket_t s) { ::close(s); }
bool set_nonblocking(socket_t s) {
    int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
void ensure_sockets() {}
#endif

std::string error_text(int error) { return std::system_category().message(error); }

class Socket {
public:
    explicit Socket(socket_t s) : s_(s) {}
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    ~Socket() {
        if (s_ != kNoSocket) {
            close_socket(s_);
        }
    }
    socket_t get() const { return s_; }
    bool valid() const { return s_ != kNoSocket; }

private:
    socket_t s_;
};

struct SocketAddress {
    sockaddr_storage storage{};
    socklen_t length = 0;

    const sockaddr* get() const { return reinterpret_cast<const sockaddr*>(&storage); }
    int family() const { return storage.ss_family; }
};

SocketAddress to_socket_address(const Address& address, std::uint16_t port) {
    SocketAddress result;
    if (address.family == Family::ipv6) {
        sockaddr_in6 in6{};
        in6.sin6_family = AF_INET6;
        in6.sin6_port = htons(port);
        std::memcpy(&in6.sin6_addr, address.bytes.data(), 16);
        in6.sin6_scope_id = address.scope;
        std::memcpy(&result.storage, &in6, sizeof in6);
        result.length = sizeof in6;
    } else {
        sockaddr_in in4{};
        in4.sin_family = AF_INET;
        in4.sin_port = htons(port);
        std::memcpy(&in4.sin_addr, address.bytes.data(), 4);
        std::memcpy(&result.storage, &in4, sizeof in4);
        result.length = sizeof in4;
    }
    return result;
}

std::optional<Address> from_socket_address(const sockaddr* address) {
    Address result;
    if (address->sa_family == AF_INET) {
        sockaddr_in in4{};
        std::memcpy(&in4, address, sizeof in4);
        result.family = Family::ipv4;
        std::memcpy(result.bytes.data(), &in4.sin_addr, 4);
        return result;
    }
    if (address->sa_family == AF_INET6) {
        sockaddr_in6 in6{};
        std::memcpy(&in6, address, sizeof in6);
        result.family = Family::ipv6;
        std::memcpy(result.bytes.data(), &in6.sin6_addr, 16);
        result.scope = in6.sin6_scope_id;
        return result;
    }
    return std::nullopt;
}

int socket_family(const Address& address) { return address.family == Family::ipv6 ? AF_INET6 : AF_INET; }

// A socket of the target's family, bound to the source address with port 0 when there is one.
std::expected<socket_t, std::string> open_socket(const Address& target, const std::optional<Address>& source, int type) {
    if (source && source->family != target.family) {
        return std::unexpected(std::string{"the source address and the target are of different families"});
    }
    socket_t s = ::socket(socket_family(target), type, type == SOCK_STREAM ? IPPROTO_TCP : IPPROTO_UDP);
    if (s == kNoSocket) {
        return std::unexpected("cannot create a socket: " + error_text(last_error()));
    }
    if (source) {
        SocketAddress local = to_socket_address(*source, 0);
        if (::bind(s, local.get(), local.length) != 0) {
            int error = last_error();
            close_socket(s);
            return std::unexpected("cannot bind the source address: " + error_text(error));
        }
    }
    return s;
}

int socket_error(socket_t s) {
    int error = 0;
    socklen_t length = sizeof error;
    if (::getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&error), &length) != 0) {
        return last_error();
    }
    return error;
}

ProbeResult outcome_of(int error) {
    if (error == 0) {
        return {ProbeOutcome::answered, {}};
    }
    if (error == kRefused) {
        return {ProbeOutcome::refused, {}};
    }
    if (error == kTimedOut) {
        return {ProbeOutcome::timed_out, {}};
    }
    return {ProbeOutcome::error, error_text(error)};
}

// Waits until a connect in progress ends; returns false when the time runs out first.
bool wait_connected(socket_t s, milliseconds timeout) {
    auto deadline = Clock::now() + timeout;
    while (true) {
        auto left = std::chrono::duration_cast<milliseconds>(deadline - Clock::now());
        if (left.count() < 0) {
            left = milliseconds{0};
        }
#if defined(_WIN32)
        // select, not WSAPoll: older WSAPoll did not report a failed connect.
        fd_set writable;
        fd_set failed;
        FD_ZERO(&writable);
        FD_ZERO(&failed);
        FD_SET(s, &writable);
        FD_SET(s, &failed);
        timeval tv{static_cast<long>(left.count() / 1000), static_cast<long>((left.count() % 1000) * 1000)};
        int ready = ::select(0, nullptr, &writable, &failed, &tv);
        if (ready > 0) {
            return true;
        }
        if (ready == 0) {
            return false;
        }
#else
        pollfd entry{s, POLLOUT, 0};
        int ready = ::poll(&entry, 1, static_cast<int>(left.count()));
        if (ready > 0) {
            return true;
        }
        if (ready == 0) {
            return false;
        }
        if (errno != EINTR) {
            return true;  // the socket error tells what happened
        }
#endif
    }
}

class SystemNetwork final : public Network {
public:
    SystemNetwork() { ensure_sockets(); }

    std::expected<std::vector<Address>, std::string> resolve(std::string_view host) override {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo* list = nullptr;
        std::string name{host};
        int rc = ::getaddrinfo(name.c_str(), nullptr, &hints, &list);
        if (rc != 0) {
#if defined(_WIN32)
            return std::unexpected("cannot resolve the host: " + error_text(rc));
#else
            std::string reason = rc == EAI_SYSTEM ? error_text(errno) : std::string{::gai_strerror(rc)};
            return std::unexpected("cannot resolve the host: " + reason);
#endif
        }
        std::vector<Address> addresses;
        for (addrinfo* entry = list; entry != nullptr; entry = entry->ai_next) {
            if (auto address = from_socket_address(entry->ai_addr)) {
                if (std::ranges::find(addresses, *address) == addresses.end()) {
                    addresses.push_back(*address);
                }
            }
        }
        ::freeaddrinfo(list);
        if (addresses.empty()) {
            return std::unexpected(std::string{"the host has no IPv4 or IPv6 address"});
        }
        return addresses;
    }

    std::expected<void, std::string> knock(const Address& target, Step step, const std::optional<Address>& source,
                                           std::span<const std::byte> payload) override {
        SocketAddress to = to_socket_address(target, step.port);
        if (step.protocol == Protocol::udp) {
            auto opened = open_socket(target, source, SOCK_DGRAM);
            if (!opened) {
                return std::unexpected(opened.error());
            }
            Socket s{*opened};
            auto sent = ::sendto(s.get(), reinterpret_cast<const char*>(payload.data()), static_cast<int>(payload.size()),
                                 0, to.get(), to.length);
            if (sent < 0) {
                return std::unexpected("cannot send the datagram: " + error_text(last_error()));
            }
            return {};
        }
        // TCP: a non-blocking connect emits the SYN, and closing in SYN-SENT sends nothing more (section 3.2).
        auto opened = open_socket(target, source, SOCK_STREAM);
        if (!opened) {
            return std::unexpected(opened.error());
        }
        Socket s{*opened};
        if (!set_nonblocking(s.get())) {
            return std::unexpected("cannot make the socket non-blocking: " + error_text(last_error()));
        }
        if (::connect(s.get(), to.get(), to.length) != 0) {
            int error = last_error();
            // A refusal can only come back after the SYN went out.
            if (!in_progress(error) && error != kRefused) {
                return std::unexpected("cannot send the SYN: " + error_text(error));
            }
        }
        return {};
    }

    ProbeResult probe(const Address& target, std::uint16_t port, const std::optional<Address>& source,
                      milliseconds timeout) override {
        auto opened = open_socket(target, source, SOCK_STREAM);
        if (!opened) {
            return {ProbeOutcome::error, opened.error()};
        }
        Socket s{*opened};
        if (!set_nonblocking(s.get())) {
            return {ProbeOutcome::error, "cannot make the socket non-blocking: " + error_text(last_error())};
        }
        SocketAddress to = to_socket_address(target, port);
        if (::connect(s.get(), to.get(), to.length) == 0) {
            return {ProbeOutcome::answered, {}};
        }
        int error = last_error();
        if (!in_progress(error)) {
            return outcome_of(error);
        }
        if (!wait_connected(s.get(), timeout)) {
            return {ProbeOutcome::timed_out, {}};
        }
        return outcome_of(socket_error(s.get()));
    }

    bool sleep(milliseconds duration, std::stop_token stop) override {
        std::mutex mutex;
        std::condition_variable_any wake;
        std::unique_lock lock{mutex};
        wake.wait_for(lock, stop, duration, [] { return false; });
        return !stop.stop_requested();
    }
};

}  // namespace

std::optional<Address> parse_address(std::string_view text) {
    ensure_sockets();
    if (text.empty() || text.size() > 64) {
        return std::nullopt;
    }
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_flags = AI_NUMERICHOST;
    addrinfo* list = nullptr;
    std::string literal{text};
    if (::getaddrinfo(literal.c_str(), nullptr, &hints, &list) != 0 || list == nullptr) {
        return std::nullopt;
    }
    auto address = from_socket_address(list->ai_addr);
    ::freeaddrinfo(list);
    return address;
}

std::string to_string(const Address& address) {
    ensure_sockets();
    char text[INET6_ADDRSTRLEN] = {};
    int family = socket_family(address);
    if (::inet_ntop(family, address.bytes.data(), text, sizeof text) == nullptr) {
        return "?";
    }
    std::string result{text};
    if (address.family == Family::ipv6 && address.scope != 0) {
        result += "%" + std::to_string(address.scope);
    }
    return result;
}

std::string_view to_string(ProbeOutcome outcome) {
    switch (outcome) {
        case ProbeOutcome::answered:
            return "answered";
        case ProbeOutcome::refused:
            return "refused";
        case ProbeOutcome::timed_out:
            return "timed out";
        case ProbeOutcome::error:
            return "error";
    }
    return "error";
}

std::unique_ptr<Network> system_network() { return std::make_unique<SystemNetwork>(); }

namespace {

// Neither loopback, nor link-local, nor unspecified: an address another host could answer.
bool routable(const Address& address) {
    const auto& b = address.bytes;
    if (address.family == Family::ipv4) {
        return b[0] != 0 && b[0] != 127 && !(b[0] == 169 && b[1] == 254);
    }
    bool unspecified_or_loopback = std::all_of(b.begin(), b.begin() + 15, [](std::uint8_t x) { return x == 0; });
    bool link_local = b[0] == 0xfe && (b[1] & 0xc0) == 0x80;
    bool multicast = b[0] == 0xff;
    return !unspecified_or_loopback && !link_local && !multicast;
}

// The source the system picks toward a documentation address, through the default route. connect()
// on a datagram socket only chooses a route; nothing is sent.
std::optional<Address> default_source(Family family) {
    Address target = *parse_address(family == Family::ipv4 ? "203.0.113.1" : "2001:db8::1");
    socket_t s = ::socket(socket_family(target), SOCK_DGRAM, 0);
    if (s == kNoSocket) {
        return std::nullopt;
    }
    Socket guard{s};
    SocketAddress to = to_socket_address(target, 9);
    if (::connect(s, to.get(), to.length) != 0) {
        return std::nullopt;  // no route for the family
    }
    SocketAddress local;
    local.length = sizeof local.storage;
    if (::getsockname(s, reinterpret_cast<sockaddr*>(&local.storage), &local.length) != 0) {
        return std::nullopt;
    }
    auto address = from_socket_address(local.get());
    if (!address || !routable(*address)) {
        return std::nullopt;
    }
    return address;
}

#if defined(_WIN32)
std::vector<InterfaceAddress> interface_addresses() {
    std::vector<InterfaceAddress> result;
    ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG size = 16 * 1024;
    std::vector<std::byte> buffer;
    ULONG status = ERROR_BUFFER_OVERFLOW;
    for (int attempt = 0; attempt < 3 && status == ERROR_BUFFER_OVERFLOW; ++attempt) {
        buffer.resize(size);
        status = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr,
                                      reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (status != NO_ERROR) {
        return result;
    }
    for (auto* adapter = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()); adapter; adapter = adapter->Next) {
        if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
            continue;
        }
        for (auto* unicast = adapter->FirstUnicastAddress; unicast; unicast = unicast->Next) {
            auto address = from_socket_address(unicast->Address.lpSockaddr);
            if (address && routable(*address)) {
                result.push_back({std::to_string(adapter->IfIndex), *address});
            }
        }
    }
    return result;
}
#else
std::vector<InterfaceAddress> interface_addresses() {
    std::vector<InterfaceAddress> result;
    ifaddrs* list = nullptr;
    if (::getifaddrs(&list) != 0) {
        return result;
    }
    for (ifaddrs* entry = list; entry; entry = entry->ifa_next) {
        if (!entry->ifa_addr || !(entry->ifa_flags & IFF_UP) || (entry->ifa_flags & IFF_LOOPBACK)) {
            continue;
        }
        auto address = from_socket_address(entry->ifa_addr);
        if (address && routable(*address)) {
            result.push_back({entry->ifa_name, *address});
        }
    }
    ::freeifaddrs(list);
    return result;
}
#endif

}  // namespace

NetworkState read_network_state() {
    ensure_sockets();
    NetworkState state;
    state.addresses = interface_addresses();
    std::sort(state.addresses.begin(), state.addresses.end());
    state.addresses.erase(std::unique(state.addresses.begin(), state.addresses.end()), state.addresses.end());
    state.route4 = default_source(Family::ipv4);
    state.route6 = default_source(Family::ipv6);
    return state;
}

std::string describe(const NetworkState& state) {
    std::string out;
    out += "IPv4 default route: " + (state.route4 ? "from " + to_string(*state.route4) : std::string{"none"}) + "\n";
    out += "IPv6 default route: " + (state.route6 ? "from " + to_string(*state.route6) : std::string{"none"}) + "\n";
    for (const InterfaceAddress& entry : state.addresses) {
        out += "  " + entry.interface + "  " + to_string(entry.address) + "\n";
    }
    if (state.addresses.empty()) {
        out += "  no routable address\n";
    }
    return out;
}

}  // namespace pulsa
