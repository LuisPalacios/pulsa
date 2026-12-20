// to_chars for a floating-point number, alone.
#include <charconv>
#include <string_view>

int main() {
    char buffer[32];
    auto written = std::to_chars(buffer, buffer + sizeof buffer, 1.5);
    return std::string_view{buffer, written.ptr} == "1.5" ? 0 : 1;
}
