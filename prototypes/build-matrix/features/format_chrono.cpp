// Formatting a duration and a time point with std::format.
#include <chrono>
#include <format>

using namespace std::chrono_literals;

int main() {
    auto d = std::format("{}", 300ms);
    auto t = std::format("{:%H:%M:%S}", std::chrono::sys_seconds{std::chrono::seconds{3661}});
    return (d == "300ms" && t == "01:01:01") ? 0 : 1;
}
