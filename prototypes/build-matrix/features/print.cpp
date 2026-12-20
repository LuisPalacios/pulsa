// std::print and std::println, to standard output and to a FILE.
#include <cstdio>
#include <print>

int main() {
    std::println("print {} {}", 1, "ok");
    std::print(stderr, "{}\n", 2);
    return 0;
}
