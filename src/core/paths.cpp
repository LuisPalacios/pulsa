#include "pulsa/paths.hpp"

#include <cstdlib>
#include <optional>
#include <string_view>

namespace pulsa {
namespace {

std::optional<std::filesystem::path> environment(const char* name) {
#if defined(_WIN32)
    // _wdupenv_s keeps the non-ASCII characters of a Windows profile path.
    std::wstring wide_name(name, name + std::string_view{name}.size());
    wchar_t* value = nullptr;
    std::size_t length = 0;
    if (_wdupenv_s(&value, &length, wide_name.c_str()) != 0 || value == nullptr) {
        return std::nullopt;
    }
    std::filesystem::path path{value};
    std::free(value);
    if (path.empty()) {
        return std::nullopt;
    }
    return path;
#else
    const char* value = std::getenv(name);
    if (value == nullptr || *value == '\0') {
        return std::nullopt;
    }
    return std::filesystem::path{value};
#endif
}

}  // namespace

std::expected<std::filesystem::path, std::string> config_folder() {
#if defined(_WIN32)
    if (auto appdata = environment("APPDATA")) {
        return *appdata / "pulsa";
    }
    return std::unexpected(std::string{"APPDATA is not set"});
#elif defined(__APPLE__)
    if (auto home = environment("HOME")) {
        return *home / "Library" / "Application Support" / "pulsa";
    }
    return std::unexpected(std::string{"HOME is not set"});
#else
    if (auto xdg = environment("XDG_CONFIG_HOME"); xdg && xdg->is_absolute()) {
        return *xdg / "pulsa";
    }
    if (auto home = environment("HOME")) {
        return *home / ".config" / "pulsa";
    }
    return std::unexpected(std::string{"neither XDG_CONFIG_HOME nor HOME is set"});
#endif
}

}  // namespace pulsa
