// I use the same per-user login files and the same installation receipt as install.sh.
#include "startup_posix.hpp"

#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>

#include "pulsa/files.hpp"
#include "pulsa/paths.hpp"

#ifdef __APPLE__
#import <Foundation/Foundation.h>
#include <CommonCrypto/CommonDigest.h>
#else
#include <glib.h>
#endif

namespace pulsa::settings {
namespace {
namespace fs = std::filesystem;

#ifdef __APPLE__
std::string digest(std::string_view contents) {
    unsigned char hash[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(contents.data(), static_cast<CC_LONG>(contents.size()), hash);
    std::string hex;
    for (auto byte : hash) {
        hex += "0123456789abcdef"[byte >> 4];
        hex += "0123456789abcdef"[byte & 15];
    }
    return hex;
}

fs::path tray_path() {
    // The released Settings bundle lives under Pulsa.app/Contents/Helpers.
    const fs::path helper{NSBundle.mainBundle.bundlePath.fileSystemRepresentation};
    const auto parent = helper.parent_path();
    if (parent.filename() == "Helpers" && parent.parent_path().filename() == "Contents") {
        return parent.parent_path().parent_path();
    }
    return parent / "pulsa-tray.app";
}

std::string login_file(const fs::path& app) {
    @autoreleasepool {
        NSString* path = [NSString stringWithUTF8String:app.c_str()];
        if (!path) {
            return {};
        }
        NSDictionary* plist = @{@"Label": @"io.github.luispalacios.pulsa",
                                @"ProgramArguments": @[@"/usr/bin/open", path],
                                @"RunAtLoad": @YES};
        NSData* data = [NSPropertyListSerialization dataWithPropertyList:plist format:NSPropertyListXMLFormat_v1_0
                                                                 options:0 error:nil];
        return data ? std::string{static_cast<const char*>(data.bytes), data.length} : std::string{};
    }
}
#else
std::string digest(std::string_view contents) {
    auto* hex = g_compute_checksum_for_data(G_CHECKSUM_SHA256, reinterpret_cast<const guchar*>(contents.data()),
                                           contents.size());
    std::string result{hex};
    g_free(hex);
    return result;
}

fs::path tray_path() {
    std::error_code error;
    auto self = fs::read_symlink("/proc/self/exe", error);
    return error ? fs::path{} : self.parent_path() / "pulsa-tray";
}

std::string login_file(const fs::path& tray) {
    // Desktop entry value escaping applies before Exec argument quoting and field expansion.
    std::string quoted;
    for (char c : tray.native()) {
        switch (c) {
            case '\r':
            case '\n': return {};
            case '\\': quoted += "\\\\\\\\"; break;
            case '"':
            case '$':
            case '`':
                quoted += "\\\\";
                quoted += c;
                break;
            case '%': quoted += "%%"; break;
            default: quoted += c;
        }
    }
    return "[Desktop Entry]\nType=Application\nName=Pulsa\nExec=\"" + quoted + "\"\nIcon=pulsa\n";
}
#endif

std::expected<std::optional<std::string>, std::string> read_file(const fs::path& path) {
    std::error_code error;
    auto status = fs::symlink_status(path, error);
    if (status.type() == fs::file_type::not_found) {
        return std::optional<std::string>{};
    }
    if (!error && fs::is_regular_file(status)) {
        return read_optional_file(path, 64 * 1024);
    }
    return std::unexpected("Cannot use a link or an inaccessible file for startup.");
}

// O_EXCL protects an entry created by somebody else since the last read.
bool create_entry(const fs::path& path, std::string_view data) {
    if (!ensure_private_folder(path.parent_path())) {
        return false;
    }
    int fd = ::open(path.c_str(), O_WRONLY | O_CLOEXEC | O_CREAT | O_EXCL | O_NOFOLLOW, 0600);
    if (fd < 0) {
        return false;
    }
    bool written = ::write(fd, data.data(), data.size()) == static_cast<ssize_t>(data.size());
    if (::close(fd) != 0 || !written) {
        ::unlink(path.c_str());
        return false;
    }
    return true;
}

}  // namespace

std::expected<bool, std::string> startup_in(const fs::path& home, const fs::path& config,
                                            const fs::path& tray, std::optional<bool> enable) {
    if (!home.is_absolute() || !config.is_absolute() || !tray.is_absolute()) {
        return std::unexpected("Cannot locate Pulsa or the login folder.");
    }
#ifdef __APPLE__
    const auto entry = home / "Library/LaunchAgents/io.github.luispalacios.pulsa.plist";
    const auto program = tray / "Contents/MacOS/pulsa-tray";
    const bool installed = tray == home / "Applications/Pulsa.app" || tray == "/Applications/Pulsa.app";
#else
    const auto entry = config.parent_path() / "autostart/pulsa.desktop";
    const auto& program = tray;
    const bool installed = tray == home / ".local/bin/pulsa-tray";
#endif
    const auto receipt = home / ".local/share/pulsa/install.sha256";
    auto current = read_file(entry);
    if (!current) {
        return std::unexpected("Cannot read Pulsa's login entry.");
    }
    const bool active = current->has_value();
    if (!active && !enable.value_or(false)) {
        return false;
    }
    auto contents = login_file(tray);
    if (contents.empty()) {
        return std::unexpected("Cannot use this program path for startup.");
    }

    // Only an installer-managed copy can change the receipt. Keep every other line intact.
    std::optional<std::string> original;
    std::string next;
    if (installed) {
        auto record = read_file(receipt);
        if (!record) {
            return std::unexpected("Cannot read the Pulsa installation receipt.");
        }
        original = std::move(*record);
    }
    bool recorded = false;
    if (original) {
#ifdef __APPLE__
        // A second copy in the other Applications folder does not own this installation.
        if (original->contains("system-app\n") != (tray == "/Applications/Pulsa.app")) {
            return std::unexpected("Another copy of Pulsa manages startup.");
        }
#endif
        std::string_view lines{*original};
        while (!lines.empty()) {
            auto end = lines.find('\n');
            if (end == lines.npos) {
                return std::unexpected("Incomplete Pulsa installation receipt.");
            }
            auto line = lines.substr(0, end);
            if (line.ends_with("  autostart")) {
                if (recorded || (active && line != digest(**current) + "  autostart")) {
                    return std::unexpected("The login entry has been changed outside Pulsa.");
                }
                recorded = true;
            } else {
                next.append(lines.substr(0, end + 1));
            }
            lines.remove_prefix(end + 1);
        }
    }
    // The installer can use a longer desktop entry or a differently formatted property list.
    if (active && **current != contents && !recorded) {
        return std::unexpected("Another login entry already uses Pulsa's name.");
    }
    if (!enable || *enable == active) {
        return active;
    }
    if (*enable) {
        if (::access(program.c_str(), X_OK) != 0) {
            return std::unexpected("Cannot find the Pulsa tray program.");
        }
        if (!create_entry(entry, contents)) {
            return std::unexpected("Cannot create the Pulsa login entry.");
        }
        next += digest(contents) + "  autostart\n";
    } else if (::unlink(entry.c_str()) != 0) {
        return std::unexpected("Cannot remove the Pulsa login entry.");
    }
    if (original && next != *original && !write_private_file(receipt, next)) {
        if (*enable) {
            ::unlink(entry.c_str());
        } else {
            create_entry(entry, **current);
        }
        return std::unexpected("Cannot update the installation receipt. Check the login setting again.");
    }
    return *enable;
}

std::expected<bool, std::string> startup(const fs::path& folder, std::optional<bool> enable) {
    const char* home = std::getenv("HOME");
    auto standard = config_folder();
    if (!home || !standard || folder.lexically_normal() != standard->lexically_normal()) {
        return std::unexpected("Use the default configuration folder to change startup.");
    }
    return startup_in(home, *standard, tray_path(), enable);
}

}  // namespace pulsa::settings
