// std::generator, a coroutine that yields values.
#include <generator>

static std::generator<int> steps(int n) {
    for (int i = 0; i < n; ++i) {
        co_yield i;
    }
}

int main() {
    int sum = 0;
    for (int v : steps(4)) {
        sum += v;
    }
    return sum == 6 ? 0 : 1;
}
