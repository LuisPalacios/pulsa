// std::byteswap for network order, std::to_underlying and std::unreachable.
#include <bit>
#include <cstdint>
#include <utility>

enum class Protocol : std::uint8_t { udp = 1, tcp = 2 };

int main(int argc, char**) {
    std::uint16_t port = 0x1234;
    auto swapped = std::byteswap(port);
    auto value = std::to_underlying(Protocol::tcp);
    if (argc > 100) {
        std::unreachable();
    }
    return (swapped == 0x3412 && value == 2) ? 0 : 1;
}
