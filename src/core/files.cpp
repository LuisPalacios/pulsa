#include "pulsa/files.hpp"

#include <fstream>
#include <random>
#include <system_error>
#include <vector>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
// windows.h first.
#include <sddl.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace pulsa {
namespace {

std::string error_text(int error) { return std::system_category().message(error); }

// A name beside the file that no other writer picks: the file's name, a dot and random digits.
std::filesystem::path temporary_beside(const std::filesystem::path& file) {
    std::random_device device;
    std::uniform_int_distribution<unsigned long long> digits;
    auto name = file.filename();
    name += ".tmp-" + std::to_string(digits(device));
    return file.parent_path() / name;
}

#if defined(_WIN32)

// A security descriptor whose DACL grants full control to the current user alone and inherits nothing.
class PrivateDescriptor {
public:
    PrivateDescriptor() {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            error_ = GetLastError();
            return;
        }
        DWORD size = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &size);
        // Heap memory, so aligned for TOKEN_USER.
        std::vector<std::byte> buffer(size);
        auto* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
        if (!GetTokenInformation(token, TokenUser, user, size, &size)) {
            error_ = GetLastError();
            CloseHandle(token);
            return;
        }
        CloseHandle(token);
        LPWSTR sid = nullptr;
        if (!ConvertSidToStringSidW(user->User.Sid, &sid)) {
            error_ = GetLastError();
            return;
        }
        // D:P is a protected DACL; OICI makes a folder pass the entry on to what it holds.
        std::wstring sddl = std::wstring{L"D:P(A;OICI;FA;;;"} + sid + L")";
        LocalFree(sid);
        if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor_,
                                                                  nullptr)) {
            error_ = GetLastError();
        }
    }
    PrivateDescriptor(const PrivateDescriptor&) = delete;
    PrivateDescriptor& operator=(const PrivateDescriptor&) = delete;
    ~PrivateDescriptor() {
        if (descriptor_ != nullptr) {
            LocalFree(descriptor_);
        }
    }

    SECURITY_ATTRIBUTES* attributes() {
        attributes_ = SECURITY_ATTRIBUTES{sizeof(SECURITY_ATTRIBUTES), descriptor_, FALSE};
        return &attributes_;
    }
    bool ok() const { return descriptor_ != nullptr; }
    DWORD error() const { return error_; }

private:
    PSECURITY_DESCRIPTOR descriptor_ = nullptr;
    SECURITY_ATTRIBUTES attributes_{};
    DWORD error_ = 0;
};

#endif

}  // namespace

std::expected<void, std::string> ensure_private_folder(const std::filesystem::path& folder) {
    std::error_code error;
    if (std::filesystem::is_directory(folder, error)) {
        return {};
    }
    if (folder.has_parent_path() && folder.parent_path() != folder) {
        std::filesystem::create_directories(folder.parent_path(), error);
        if (error) {
            return std::unexpected("cannot create " + folder.parent_path().generic_string() + ": " + error.message());
        }
    }
#if defined(_WIN32)
    PrivateDescriptor descriptor;
    if (!descriptor.ok()) {
        return std::unexpected("cannot build a private ACL: " + error_text(static_cast<int>(descriptor.error())));
    }
    if (!CreateDirectoryW(folder.c_str(), descriptor.attributes()) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return std::unexpected("cannot create " + folder.generic_string() + ": " +
                               error_text(static_cast<int>(GetLastError())));
    }
#else
    if (::mkdir(folder.c_str(), 0700) != 0 && errno != EEXIST) {
        return std::unexpected("cannot create " + folder.generic_string() + ": " + error_text(errno));
    }
#endif
    return {};
}

std::expected<void, std::string> write_private_file(const std::filesystem::path& file, std::string_view text) {
    std::filesystem::path temporary = temporary_beside(file);
    std::string name = file.generic_string();
#if defined(_WIN32)
    PrivateDescriptor descriptor;
    if (!descriptor.ok()) {
        return std::unexpected("cannot build a private ACL: " + error_text(static_cast<int>(descriptor.error())));
    }
    HANDLE handle = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, descriptor.attributes(), CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected("cannot create a file beside " + name + ": " +
                               error_text(static_cast<int>(GetLastError())));
    }
    DWORD written = 0;
    bool ok = WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) &&
              written == text.size() && FlushFileBuffers(handle);
    DWORD error = GetLastError();
    CloseHandle(handle);
    if (!ok) {
        DeleteFileW(temporary.c_str());
        return std::unexpected("cannot write beside " + name + ": " + error_text(static_cast<int>(error)));
    }
    // A move within the folder keeps the new file's own ACL.
    if (!MoveFileExW(temporary.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = GetLastError();
        DeleteFileW(temporary.c_str());
        return std::unexpected("cannot replace " + name + ": " + error_text(static_cast<int>(error)));
    }
#else
    int fd = ::open(temporary.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
        return std::unexpected("cannot create a file beside " + name + ": " + error_text(errno));
    }
    // The mode is set again because the umask may have taken bits away, never added them.
    bool ok = ::fchmod(fd, 0600) == 0;
    std::size_t done = 0;
    while (ok && done < text.size()) {
        auto n = ::write(fd, text.data() + done, text.size() - done);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        ok = n > 0;
        done += ok ? static_cast<std::size_t>(n) : 0;
    }
    ok = ok && ::fsync(fd) == 0;
    int error = errno;
    ::close(fd);
    if (!ok) {
        ::unlink(temporary.c_str());
        return std::unexpected("cannot write beside " + name + ": " + error_text(error));
    }
    if (::rename(temporary.c_str(), file.c_str()) != 0) {
        error = errno;
        ::unlink(temporary.c_str());
        return std::unexpected("cannot replace " + name + ": " + error_text(error));
    }
#endif
    return {};
}

std::expected<std::optional<std::string>, std::string> read_optional_file(const std::filesystem::path& file,
                                                                           std::size_t max_bytes) {
    std::error_code error;
    if (!std::filesystem::exists(file, error)) {
        if (error) {
            return std::unexpected("cannot read " + file.generic_string() + ": " + error.message());
        }
        return std::optional<std::string>{};
    }
    auto size = std::filesystem::file_size(file, error);
    if (error) {
        return std::unexpected("cannot read " + file.generic_string() + ": " + error.message());
    }
    if (size > max_bytes) {
        return std::unexpected(file.generic_string() + ": the file is larger than " + std::to_string(max_bytes / 1024) +
                               " KiB");
    }
    std::ifstream input(file, std::ios::binary);
    if (!input) {
        return std::unexpected("cannot open " + file.generic_string());
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    input.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(input.gcount()));
    return std::optional<std::string>{std::move(text)};
}

}  // namespace pulsa
