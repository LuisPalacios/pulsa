// I use the same per-user shortcut as the Windows installer.
#include "pulsa/startup.hpp"
#include "pulsa/paths.hpp"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>

namespace pulsa::settings {
namespace {

struct Apartment {
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ~Apartment() {
        if (SUCCEEDED(result)) {
            CoUninitialize();
        }
    }
};

bool same_path(const std::filesystem::path& left, const std::filesystem::path& right) {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

}  // namespace

std::expected<bool, std::string> startup(const std::filesystem::path& folder, std::optional<bool> enable) {
    const auto standard = pulsa::config_folder();
    if (!standard || !standard->is_absolute() || !same_path(folder.lexically_normal(), standard->lexically_normal())) {
        return std::unexpected("Use the default configuration folder to change startup.");
    }
    const auto shortcut = standard->parent_path() / L"Microsoft\\Windows\\Start Menu\\Programs\\Startup\\Pulsa.lnk";
    wchar_t program[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, program, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return std::unexpected("Cannot locate the Pulsa installation.");
    }
    const auto tray = std::filesystem::path{program}.parent_path() / L"pulsa-tray.exe";
    const DWORD attributes = GetFileAttributesW(shortcut.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            return std::unexpected("Cannot read the Startup folder.");
        }
        if (!enable.value_or(false)) {
            return false;
        }
    } else if (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) {
        return std::unexpected("Another item named Pulsa.lnk is in the Startup folder.");
    }

    Apartment com;
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    if (FAILED(com.result) || FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file))) {
        return std::unexpected("Cannot access Windows shortcuts.");
    }
    if (attributes != INVALID_FILE_ATTRIBUTES) {
        // A shortcut to another installation or one with arguments belongs to the user.
        wchar_t target[MAX_PATH]{};
        wchar_t arguments[MAX_PATH]{};
        if (FAILED(file->Load(shortcut.c_str(), STGM_READ)) ||
            link->GetPath(target, MAX_PATH, nullptr, 0) != S_OK || !same_path(target, tray) ||
            FAILED(link->GetArguments(arguments, MAX_PATH)) || *arguments != L'\0') {
            return std::unexpected("Another shortcut named Pulsa.lnk is in the Startup folder.");
        }
        if (enable.value_or(true)) {
            return true;
        }
        if (!DeleteFileW(shortcut.c_str())) {
            return std::unexpected("Cannot remove the Pulsa startup shortcut.");
        }
        return false;
    }

    std::error_code error;
    if (tray.native().size() >= MAX_PATH || !std::filesystem::is_regular_file(tray, error) ||
        FAILED(link->SetPath(tray.c_str())) || FAILED(link->SetWorkingDirectory(tray.parent_path().c_str()))) {
        return std::unexpected("Cannot find pulsa-tray.exe beside Settings.");
    }
    // I publish a complete shortcut without replacing a file that appeared after the check.
    const auto directory = shortcut.parent_path();
    std::filesystem::create_directories(directory, error);
    wchar_t temporary[MAX_PATH]{};
    if (error || GetTempFileNameW(directory.c_str(), L"pls", 0, temporary) == 0) {
        return std::unexpected("Cannot write to the Startup folder.");
    }
    if (FAILED(file->Save(temporary, FALSE)) || !MoveFileW(temporary, shortcut.c_str())) {
        DeleteFileW(temporary);
        return std::unexpected("Cannot save the Pulsa startup shortcut.");
    }
    return true;
}

}  // namespace pulsa::settings
