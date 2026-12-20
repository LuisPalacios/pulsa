// std::move_only_function holding a lambda that owns a unique_ptr.
#include <functional>
#include <memory>

int main() {
    auto owned = std::make_unique<int>(7);
    std::move_only_function<int()> f = [p = std::move(owned)] { return *p; };
    return f() == 7 ? 0 : 1;
}
