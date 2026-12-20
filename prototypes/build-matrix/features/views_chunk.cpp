// std::views::chunk.
#include <ranges>
#include <vector>

int main() {
    std::vector<int> a{1, 2, 3};
    int chunks = 0;
    for (auto chunk : std::views::chunk(a, 2)) {
        chunks += chunk.empty() ? 0 : 1;
    }
    return chunks == 2 ? 0 : 1;
}
