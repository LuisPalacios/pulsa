// Prints which standard library and which language level the compiler gives.
#include <cstdio>
#include <version>

int main() {
#if defined(_LIBCPP_VERSION)
    std::printf("library: libc++ %d\n", static_cast<int>(_LIBCPP_VERSION));
#elif defined(__GLIBCXX__)
    std::printf("library: libstdc++ %ld\n", static_cast<long>(__GLIBCXX__));
#elif defined(_MSVC_STL_UPDATE)
    std::printf("library: MSVC STL %ld\n", static_cast<long>(_MSVC_STL_UPDATE));
#endif
    std::printf("__cplusplus: %ld\n", static_cast<long>(__cplusplus));
#if defined(_MSVC_LANG)
    std::printf("_MSVC_LANG: %ld\n", static_cast<long>(_MSVC_LANG));
#endif
    return 0;
}
