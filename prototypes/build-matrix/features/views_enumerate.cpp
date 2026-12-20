// std::views::enumerate.
#include <ranges>
#include <vector>

int main() {
    std::vector<int> a{1, 2, 3};
    int sum = 0;
    for (auto [idx, val] : std::views::enumerate(a)) {
        sum += static_cast<int>(idx) * val;
    }
    return sum == 8 ? 0 : 1;
}
