// The network as the knock engine sees it: resolve, knock and probe (design, sections 3.2 and 3.4).
// The engine talks to this interface, so its tests can use a fake network; system_network() is the real one.
#pragma once

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "pulsa/config.hpp"

namespace pulsa {

// An IP address without a port. For IPv4 only the first four bytes are used.
struct Address {
    Family family = Family::ipv4;  // ipv4 or ipv6, never automatic
    std::array<std::uint8_t, 16> bytes{};
    std::uint32_t scope = 0;  // the IPv6 scope (zone) of a link-local address

    friend bool operator==(const Address&, const Address&) = default;
    friend auto operator<=>(const Address&, const Address&) = default;
};

// Text such as "192.0.2.10" or "2001:db8::10". Never a name: it does not resolve.
std::optional<Address> parse_address(std::string_view text);
std::string to_string(const Address& address);

enum class ProbeOutcome : std::uint8_t {
    answered,   // the handshake completed
    refused,    // the host answered that nothing listens
    timed_out,  // nothing answered in time
    error,      // the probe could not run: no route, a bad source address, ...
};

std::string_view to_string(ProbeOutcome outcome);

struct ProbeResult {
    ProbeOutcome outcome = ProbeOutcome::error;
    std::string detail;  // the system's message for an error
};

class Network {
public:
    virtual ~Network() = default;

    // The addresses of a host, in the resolver's order, without duplicates.
    virtual std::expected<std::vector<Address>, std::string> resolve(std::string_view host) = 0;

    // One knock: a TCP SYN from a socket closed at once, or one UDP datagram from a fresh socket.
    // Success means only that the system accepted the packet, never that anything opened.
    virtual std::expected<void, std::string> knock(const Address& target, Step step, const std::optional<Address>& source,
                                                   std::span<const std::byte> payload) = 0;

    // A TCP connection to the port, closed as soon as it completes.
    virtual ProbeResult probe(const Address& target, std::uint16_t port, const std::optional<Address>& source,
                              std::chrono::milliseconds timeout) = 0;

    // Waits for the duration, or less when stop is requested; returns false when it was.
    virtual bool sleep(std::chrono::milliseconds duration, std::stop_token stop) = 0;
};

// The system's sockets. It needs no privilege: no raw socket, no port below 1024 on the client side.
std::unique_ptr<Network> system_network();

// One routable address of an interface that is up.
struct InterfaceAddress {
    std::string interface;
    Address address;

    friend bool operator==(const InterfaceAddress&, const InterfaceAddress&) = default;
    friend auto operator<=>(const InterfaceAddress&, const InterfaceAddress&) = default;
};

// What a network change is made of (design, section 3.5): the routable addresses, and per family the
// source address the default route would use, which is absent when the family has no default route.
// Loopback, link-local and unspecified addresses are left out; flags and MTU are not part of it.
struct NetworkState {
    std::vector<InterfaceAddress> addresses;  // sorted
    std::optional<Address> route4;
    std::optional<Address> route6;

    friend bool operator==(const NetworkState&, const NetworkState&) = default;
};

// The state now, read from the system without privilege. The default route is found by connecting a
// UDP socket to a documentation address, which sends nothing, and reading the source it was given.
NetworkState read_network_state();

// Several lines for a person: the default source of each family, then the addresses.
std::string describe(const NetworkState& state);

}  // namespace pulsa
