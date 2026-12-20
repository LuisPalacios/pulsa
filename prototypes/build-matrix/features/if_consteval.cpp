// if consteval.
constexpr int where() {
    if consteval {
        return 1;
    } else {
        return 2;
    }
}

int main() {
    constexpr int at_compile_time = where();
    int at_run_time = where();
    return (at_compile_time == 1 && at_run_time == 2) ? 0 : 1;
}
