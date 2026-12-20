// Formatting a range and a map with std::format.
#include <format>
#include <map>
#include <string>
#include <vector>

int main() {
    std::vector<int> v{1, 2};
    std::map<std::string, int> m{{"a", 1}};
    return (std::format("{}", v) == "[1, 2]" && std::format("{}", m) == R"({"a": 1})") ? 0 : 1;
}
