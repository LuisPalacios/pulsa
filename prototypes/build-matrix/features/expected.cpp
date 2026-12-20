// std::expected and its monadic operations: how the core reports an error without exceptions.
#include <expected>
#include <string>

static std::expected<int, std::string> parse(int x) {
    if (x < 0) {
        return std::unexpected(std::string{"negative"});
    }
    return x * 2;
}

int main() {
    auto a = parse(2)
                 .and_then([](int v) -> std::expected<int, std::string> { return v + 1; })
                 .transform([](int v) { return v * 10; });
    auto b = parse(-1).or_else(
        [](const std::string& e) -> std::expected<int, std::string> { return static_cast<int>(e.size()); });
    return (a && *a == 50 && b && *b == 8) ? 0 : 1;
}
