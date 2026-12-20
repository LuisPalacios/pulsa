// An explicit object parameter ("deducing this").
#include <utility>

struct Site {
    int steps = 3;
    template <class Self>
    auto&& count(this Self&& self) {
        return std::forward<Self>(self).steps;
    }
};

int main() {
    Site site;
    const Site& view = site;
    return (site.count() == 3 && view.count() == 3) ? 0 : 1;
}
