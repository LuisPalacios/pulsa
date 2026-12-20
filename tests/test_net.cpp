// The system network over loopback: a probe that answers and one that is refused, a UDP knock that
// arrives with its payload and a TCP knock that arrives as one connection attempt. Nothing leaves the machine.
#include <chrono>
#include <cstring>
#include <optional>

#include "harness.hpp"
#include "pulsa/net.hpp"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
constexpr socket_t kNoSocket = INVALID_SOCKET;
void close_socket(socket_t s) { closesocket(s); }
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
constexpr socket_t kNoSocket = -1;
void close_socket(socket_t s) { ::close(s); }
#endif

using namespace std::chrono_literals;
using pulsa::ProbeOutcome;

namespace {

// A loopback socket on a port the system picks; the test talks to it and closes it at the end.
class Loopback {
public:
    explicit Loopback(int type) {
        s_ = ::socket(AF_INET, type, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        if (s_ == kNoSocket || ::bind(s_, reinterpret_cast<sockaddr*>(&address), sizeof address) != 0) {
            pulsa::test::fail("cannot bind a loopback socket");
            return;
        }
        if (type == SOCK_STREAM && ::listen(s_, 8) != 0) {
            pulsa::test::fail("cannot listen on a loopback socket");
            return;
        }
        socklen_t length = sizeof address;
        ::getsockname(s_, reinterpret_cast<sockaddr*>(&address), &length);
        port_ = ntohs(address.sin_port);
    }
    Loopback(const Loopback&) = delete;
    Loopback& operator=(const Loopback&) = delete;
    ~Loopback() { close(); }

    void close() {
        if (s_ != kNoSocket) {
            close_socket(s_);
            s_ = kNoSocket;
        }
    }
    std::uint16_t port() const { return port_; }
    socket_t get() const { return s_; }

    bool readable(std::chrono::milliseconds timeout) const {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(s_, &set);
        timeval tv{};
        tv.tv_sec = static_cast<decltype(tv.tv_sec)>(timeout.count() / 1000);
        tv.tv_usec = static_cast<decltype(tv.tv_usec)>((timeout.count() % 1000) * 1000);
        return ::select(static_cast<int>(s_) + 1, &set, nullptr, nullptr, &tv) > 0;
    }

private:
    socket_t s_ = kNoSocket;
    std::uint16_t port_ = 0;
};

const pulsa::Address kLoopback = *pulsa::parse_address("127.0.0.1");

}  // namespace

PULSA_TEST(addresses_parse_and_print) {
    auto v4 = pulsa::parse_address("192.0.2.10");
    PULSA_CHECK(v4 && v4->family == pulsa::Family::ipv4 && pulsa::to_string(*v4) == "192.0.2.10");
    auto v6 = pulsa::parse_address("2001:db8::10");
    PULSA_CHECK(v6 && v6->family == pulsa::Family::ipv6 && pulsa::to_string(*v6) == "2001:db8::10");
    PULSA_CHECK(!pulsa::parse_address("example.org").has_value());
    PULSA_CHECK(!pulsa::parse_address("").has_value());
    PULSA_CHECK(!pulsa::parse_address("192.0.2.256").has_value());
}

PULSA_TEST(literals_resolve_to_themselves) {
    auto net = pulsa::system_network();
    auto addresses = net->resolve("127.0.0.1");
    PULSA_CHECK(addresses && addresses->size() == 1 && (*addresses)[0] == kLoopback);
    auto v6 = net->resolve("2001:db8::10");
    PULSA_CHECK(v6 && v6->size() == 1 && (*v6)[0].family == pulsa::Family::ipv6);
    PULSA_CHECK(!net->resolve("name-that-does-not-exist.invalid").has_value());
}

PULSA_TEST(a_probe_answers_on_a_listening_port) {
    Loopback listener{SOCK_STREAM};
    auto net = pulsa::system_network();
    auto result = net->probe(kLoopback, listener.port(), std::nullopt, 3s);
    PULSA_CHECK(result.outcome == ProbeOutcome::answered);
    auto bound = net->probe(kLoopback, listener.port(), kLoopback, 3s);
    PULSA_CHECK(bound.outcome == ProbeOutcome::answered);
}

PULSA_TEST(a_probe_is_refused_on_a_closed_port) {
    std::uint16_t port = 0;
    {
        Loopback taken{SOCK_STREAM};
        port = taken.port();
    }
    // Windows retries a refused connection for about a second before it reports it.
    auto result = pulsa::system_network()->probe(kLoopback, port, std::nullopt, 5s);
    PULSA_CHECK(result.outcome == ProbeOutcome::refused);
}

PULSA_TEST(a_source_of_another_family_is_an_error) {
    auto result = pulsa::system_network()->probe(kLoopback, 9, pulsa::parse_address("::1"), 1s);
    PULSA_CHECK(result.outcome == ProbeOutcome::error);
}

PULSA_TEST(a_udp_knock_arrives_with_its_payload) {
    Loopback receiver{SOCK_DGRAM};
    auto net = pulsa::system_network();
    const std::byte payload[] = {std::byte{0xab}, std::byte{0x00}, std::byte{0x01}};
    auto sent = net->knock(kLoopback, {receiver.port(), pulsa::Protocol::udp}, kLoopback, payload);
    PULSA_CHECK(sent.has_value());
    PULSA_CHECK(receiver.readable(2s));
    char buffer[16] = {};
    auto received = ::recv(receiver.get(), buffer, sizeof buffer, 0);
    PULSA_CHECK(received == 3);
    PULSA_CHECK(std::memcmp(buffer, payload, 3) == 0);

    auto empty = net->knock(kLoopback, {receiver.port(), pulsa::Protocol::udp}, std::nullopt, {});
    PULSA_CHECK(empty.has_value());
    PULSA_CHECK(receiver.readable(2s));
    PULSA_CHECK(::recv(receiver.get(), buffer, sizeof buffer, 0) == 0);
}

PULSA_TEST(a_tcp_knock_reaches_the_port) {
    Loopback listener{SOCK_STREAM};
    auto net = pulsa::system_network();
    auto start = std::chrono::steady_clock::now();
    auto sent = net->knock(kLoopback, {listener.port(), pulsa::Protocol::tcp}, std::nullopt, {});
    PULSA_CHECK(sent.has_value());
    // The knock never waits for an answer: the socket closes well before a retransmission (section 3.2).
    PULSA_CHECK(std::chrono::steady_clock::now() - start < 200ms);
#if !defined(__APPLE__)
    // On loopback the SYN meets a listener, so the attempt shows up as a pending connection. macOS completes
    // the handshake inside connect() and drops the connection from the queue when the socket closes, so
    // there the one-SYN proof comes from the capture of design section 3.2 instead.
    PULSA_CHECK(listener.readable(2s));
#endif

    std::uint16_t closed_port = 0;
    {
        Loopback taken{SOCK_STREAM};
        closed_port = taken.port();
    }
    // A knock on a closed port is still a knock that went out.
    PULSA_CHECK(net->knock(kLoopback, {closed_port, pulsa::Protocol::tcp}, std::nullopt, {}).has_value());
}
