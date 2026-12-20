#include "harness.hpp"

#include <cstdio>
#include <print>
#include <span>
#include <string>
#include <vector>

namespace pulsa::test {
namespace {

struct Case {
    std::string name;
    Function function;
};

std::vector<Case>& registry() {
    static std::vector<Case> cases;
    return cases;
}

int failures = 0;

}  // namespace

Register::Register(std::string_view name, Function function) { registry().push_back({std::string{name}, function}); }

void fail(std::string_view expression, std::source_location where) {
    ++failures;
    std::println(stderr, "    FAIL {}:{}: {}", where.file_name(), where.line(), expression);
}

}  // namespace pulsa::test

int main(int argc, char** argv) {
    using namespace pulsa::test;
    std::span<char* const> args{argv, static_cast<std::size_t>(argc)};
    std::string_view only = args.size() > 1 ? std::string_view{args[1]} : std::string_view{};
    int ran = 0;
    int failed_cases = 0;
    for (const Case& test : registry()) {
        if (!only.empty() && test.name != only) {
            continue;
        }
        int before = failures;
        test.function();
        ++ran;
        bool ok = failures == before;
        failed_cases += ok ? 0 : 1;
        std::println("{} {}", ok ? "PASS" : "FAIL", test.name);
    }
    std::println("");
    std::println("{} case(s), {} failed", ran, failed_cases);
    if (ran == 0) {
        std::println(stderr, "no test case ran");
        return 1;
    }
    return failed_cases == 0 ? 0 : 1;
}
