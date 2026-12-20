// std::stacktrace, for a crash report.
#include <stacktrace>

int main() {
    auto trace = std::stacktrace::current();
    return trace.empty() ? 1 : 0;
}
