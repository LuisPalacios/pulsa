// to_chars and from_chars for a floating-point number.
#include <charconv>
#include <string_view>
#include <system_error>

int main() {
    char buffer[32];
    auto written = std::to_chars(buffer, buffer + sizeof buffer, 1.5);
    std::string_view text{buffer, written.ptr};
    double value = 0;
    auto read = std::from_chars(text.data(), text.data() + text.size(), value);
    return (text == "1.5" && value == 1.5 && read.ec == std::errc{}) ? 0 : 1;
}
