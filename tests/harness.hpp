// A small test harness of Pulsa's own: test cases register themselves, checks count failures,
// and the program exits with 1 when any check failed. Run one case with: pulsa-tests <name>.
#pragma once

#include <source_location>
#include <string_view>

namespace pulsa::test {

using Function = void (*)();

struct Register {
    Register(std::string_view name, Function function);
};

void fail(std::string_view expression, std::source_location where = std::source_location::current());

}  // namespace pulsa::test

#define PULSA_TEST(name)                                                       \
    static void name();                                                        \
    static const ::pulsa::test::Register pulsa_register_##name{#name, &name}; \
    static void name()

#define PULSA_CHECK(expression)                    \
    do {                                           \
        if (!(expression)) {                       \
            ::pulsa::test::fail(#expression);      \
        }                                          \
    } while (false)
