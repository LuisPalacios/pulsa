// A libFuzzer target for the configuration: the text a remote source serves, or a hand-written file.
//
// Two properties, on any input:
// - load_config never crashes, hangs or reads out of bounds, whatever the origin;
// - a local file that loads, written back as sites.yaml, loads again to the same sites.
//
// Built only with -DPULSA_BUILD_FUZZERS=ON and Clang; tests/fuzz/fuzz.sh runs it in a container.

#include <pulsa/config.hpp>
#include <pulsa/store.hpp>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {

[[noreturn]] void violated(const char* what) {
    std::fputs(what, stderr);
    std::fputc('\n', stderr);
    std::abort();
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view text{reinterpret_cast<const char*>(data), size};

    (void)pulsa::load_config(text, "remote.yaml", pulsa::Origin::remote);

    const auto local = pulsa::load_config(text, "pulsa.yaml", pulsa::Origin::local);
    if (!local) {
        // An error names a place and a key, and it is never empty.
        if (local.error().message.empty()) {
            violated("an error without a message");
        }
        return 0;
    }

    const std::string written = pulsa::emit_sites_file(local->sites);
    const auto again = pulsa::load_config(written, "sites.yaml", pulsa::Origin::local);
    if (!again) {
        std::fputs(written.c_str(), stderr);
        std::fputs(pulsa::to_string(again.error()).c_str(), stderr);
        violated("\nsites.yaml written from a valid file does not load");
    }
    if (again->sites != local->sites) {
        std::fputs(written.c_str(), stderr);
        violated("sites.yaml does not load back to the same sites");
    }
    return 0;
}
