// The C++23 views zip and join_with, and split over a string.
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

int main() {
    std::vector<int> a{1, 2, 3};
    std::vector<char> b{'x', 'y', 'z'};
    int sum = 0;
    for (auto [i, c] : std::views::zip(a, b)) {
        sum += i + (c == 'y' ? 1 : 0);
    }
    std::vector<std::string> steps{"7101/udp", "7202/tcp"};
    auto joined = steps | std::views::join_with(' ') | std::ranges::to<std::string>();
    int parts = 0;
    for (auto part : std::string_view{"a b c"} | std::views::split(' ')) {
        parts += part.empty() ? 0 : 1;
    }
    return (sum == 7 && joined == "7101/udp 7202/tcp" && parts == 3) ? 0 : 1;
}
