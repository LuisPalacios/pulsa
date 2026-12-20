// std::source_location, for log lines.
#include <source_location>
#include <string_view>

int main() {
    auto here = std::source_location::current();
    return (here.line() > 0 && !std::string_view{here.file_name()}.empty()) ? 0 : 1;
}
