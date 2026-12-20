// std::ranges::starts_with.
#include <algorithm>
#include <vector>

int main() {
    std::vector<int> v{1, 2, 3, 4};
    return std::ranges::starts_with(v, std::vector<int>{1, 2}) ? 0 : 1;
}
