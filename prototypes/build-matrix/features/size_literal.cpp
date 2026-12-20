// The uz suffix and auto(x).
#include <cstddef>
#include <vector>

int main() {
    auto n = 3uz;
    std::vector<int> v{1, 2, 3};
    auto copy = auto(v);
    copy.push_back(4);
    return (v.size() == n && copy.size() == 4) ? 0 : 1;
}
