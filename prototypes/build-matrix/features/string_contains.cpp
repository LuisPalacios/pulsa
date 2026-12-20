// string::contains and string_view::contains.
#include <string>
#include <string_view>

int main() {
    std::string s{"7101/udp"};
    std::string_view sv{s};
    return (s.contains("/udp") && sv.contains('/') && !sv.contains("tcp")) ? 0 : 1;
}
