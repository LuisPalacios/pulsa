// std::flat_map.
#include <flat_map>
#include <string>

int main() {
    std::flat_map<std::string, int> m;
    m["b"] = 2;
    m["a"] = 1;
    return (m.begin()->first == "a" && m.size() == 2) ? 0 : 1;
}
