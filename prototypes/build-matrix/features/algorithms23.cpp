// The C++23 algorithms ranges::contains and fold_left.
#include <algorithm>
#include <functional>
#include <vector>

int main() {
    std::vector<int> v{1, 2, 3, 4};
    bool has = std::ranges::contains(v, 3);
    int total = std::ranges::fold_left(v, 0, std::plus<>{});
    return (has && total == 10) ? 0 : 1;
}
