// The time zone database: the local time an allowance ends at.
#include <chrono>
#include <format>

int main() {
    const auto* zone = std::chrono::current_zone();
    std::chrono::zoned_time local{zone, std::chrono::system_clock::now()};
    auto text = std::format("{:%H:%M}", local);
    return (zone != nullptr && text.size() == 5) ? 0 : 1;
}
