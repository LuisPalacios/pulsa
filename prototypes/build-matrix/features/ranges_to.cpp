// std::ranges::to, into a vector and into a string.
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

int main() {
    auto v = std::views::iota(0, 3) | std::ranges::to<std::vector>();
    auto s = std::string_view{"abc"} | std::views::reverse | std::ranges::to<std::string>();
    return (v.size() == 3 && v[2] == 2 && s == "cba") ? 0 : 1;
}
