#include "pulsa/process.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <system_error>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <memory>
#include <thread>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace pulsa {
namespace {

std::string error_text(int error) { return std::system_category().message(error); }

}  // namespace

#if defined(_WIN32)

namespace {

std::wstring widen(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string narrow(std::wstring_view text) {
    if (text.empty()) {
        return {};
    }
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr, nullptr);
    return out;
}

// One argument as CommandLineToArgvW and the C runtime read it back.
void append_quoted(std::wstring& line, std::wstring_view argument) {
    if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring_view::npos) {
        line += argument;
        return;
    }
    line += L'"';
    std::size_t backslashes = 0;
    for (wchar_t c : argument) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"') {
            line.append(backslashes * 2 + 1, L'\\');
        } else {
            line.append(backslashes, L'\\');
        }
        backslashes = 0;
        line += c;
    }
    line.append(backslashes * 2, L'\\');
    line += L'"';
}

struct Handle {
    HANDLE value = nullptr;
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { reset(); }
    void reset(HANDLE h = nullptr) {
        if (value != nullptr && value != INVALID_HANDLE_VALUE) {
            CloseHandle(value);
        }
        value = h;
    }
};

// Reads a pipe to its end, keeping at most limit bytes; past it, the rest is drained and dropped.
void drain(HANDLE pipe, std::string& into, std::size_t limit, bool& overflow) {
    char buffer[4096];
    DWORD got = 0;
    while (ReadFile(pipe, buffer, sizeof(buffer), &got, nullptr) && got > 0) {
        if (into.size() + got > limit) {
            overflow = true;
            continue;
        }
        into.append(buffer, got);
    }
}

}  // namespace

std::expected<ProcessResult, std::string> run_process(const ProcessRequest& request) {
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle out_read, out_write, err_read, err_write, null_in;
    {
        HANDLE r = nullptr, w = nullptr;
        if (!CreatePipe(&r, &w, &inherit, 0)) {
            return std::unexpected("cannot create a pipe: " + error_text(static_cast<int>(GetLastError())));
        }
        out_read.reset(r);
        out_write.reset(w);
        if (!CreatePipe(&r, &w, &inherit, 0)) {
            return std::unexpected("cannot create a pipe: " + error_text(static_cast<int>(GetLastError())));
        }
        err_read.reset(r);
        err_write.reset(w);
    }
    SetHandleInformation(out_read.value, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(err_read.value, HANDLE_FLAG_INHERIT, 0);
    null_in.reset(CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0,
                              nullptr));
    if (null_in.value == INVALID_HANDLE_VALUE) {
        return std::unexpected("cannot open NUL: " + error_text(static_cast<int>(GetLastError())));
    }

    // Only these three handles reach the child.
    std::array<HANDLE, 3> inherited{null_in.value, out_write.value, err_write.value};
    SIZE_T attribute_size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &attribute_size);
    std::vector<std::byte> attribute_buffer(attribute_size);
    auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attribute_buffer.data());
    if (!InitializeProcThreadAttributeList(attributes, 1, 0, &attribute_size)) {
        return std::unexpected("cannot prepare the child: " + error_text(static_cast<int>(GetLastError())));
    }
    struct AttributeList {
        LPPROC_THREAD_ATTRIBUTE_LIST list;
        ~AttributeList() { DeleteProcThreadAttributeList(list); }
    } attribute_guard{attributes};
    if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited.data(),
                                   sizeof(HANDLE) * inherited.size(), nullptr, nullptr)) {
        return std::unexpected("cannot prepare the child: " + error_text(static_cast<int>(GetLastError())));
    }

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = null_in.value;
    startup.StartupInfo.hStdOutput = out_write.value;
    startup.StartupInfo.hStdError = err_write.value;
    startup.lpAttributeList = attributes;

    std::wstring program = request.program.wstring();
    std::wstring line;
    append_quoted(line, program);
    for (const std::string& argument : request.arguments) {
        line += L' ';
        append_quoted(line, widen(argument));
    }

    // The block is sorted without regard to case, as Windows expects, and ends with two zeros.
    std::vector<std::wstring> variables;
    for (const auto& [key, value] : request.environment) {
        variables.push_back(widen(key) + L"=" + widen(value));
    }
    std::ranges::sort(variables, [](const std::wstring& a, const std::wstring& b) {
        return CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE) ==
               CSTR_LESS_THAN;
    });
    std::wstring block;
    for (const std::wstring& variable : variables) {
        block += variable;
        block += L'\0';
    }
    block += L'\0';
    if (variables.empty()) {
        block += L'\0';
    }

    // A job that kills the child and everything it starts when the handle closes.
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    if (job.value == nullptr) {
        return std::unexpected("cannot create a job: " + error_text(static_cast<int>(GetLastError())));
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits));

    PROCESS_INFORMATION info{};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
                        CREATE_UNICODE_ENVIRONMENT | CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED,
                        block.data(), nullptr, &startup.StartupInfo, &info)) {
        return std::unexpected("cannot start " + request.program.generic_string() + ": " +
                               error_text(static_cast<int>(GetLastError())));
    }
    Handle process{info.hProcess};
    Handle thread{info.hThread};
    AssignProcessToJobObject(job.value, process.value);
    ResumeThread(thread.value);
    out_write.reset();
    err_write.reset();
    null_in.reset();

    ProcessResult result;
    bool out_overflow = false;
    bool err_overflow = false;
    std::thread out_reader([&] { drain(out_read.value, result.out, request.max_output, out_overflow); });
    std::thread err_reader([&] { drain(err_read.value, result.err, request.max_output, err_overflow); });

    const DWORD wait = WaitForSingleObject(process.value, static_cast<DWORD>(request.timeout.count()));
    if (wait != WAIT_OBJECT_0) {
        result.timed_out = true;
    }
    // Closing the job ends the child's tree, so every write end of the pipes closes and the readers end.
    job.reset();
    WaitForSingleObject(process.value, INFINITE);
    out_reader.join();
    err_reader.join();
    DWORD code = 0;
    GetExitCodeProcess(process.value, &code);
    result.exit_code = static_cast<int>(code);
    if (out_overflow || err_overflow) {
        return std::unexpected(request.program.filename().generic_string() + " wrote more than " +
                               std::to_string(request.max_output) + " bytes");
    }
    return result;
}

std::optional<std::string> environment_value(std::string_view name) {
    const std::wstring wide = widen(name);
    const DWORD size = GetEnvironmentVariableW(wide.c_str(), nullptr, 0);
    if (size <= 1) {
        return std::nullopt;
    }
    std::wstring value(size, L'\0');
    const DWORD got = GetEnvironmentVariableW(wide.c_str(), value.data(), size);
    value.resize(got);
    if (value.empty()) {
        return std::nullopt;
    }
    return narrow(value);
}

std::optional<std::filesystem::path> find_in_path(std::string_view name) {
    const std::optional<std::string> path = environment_value("PATH");
    if (!path) {
        return std::nullopt;
    }
    std::vector<std::wstring> extensions{L""};
    const std::string pathext = environment_value("PATHEXT").value_or(".COM;.EXE;.BAT;.CMD");
    for (std::size_t start = 0; start <= pathext.size();) {
        const std::size_t end = std::min(pathext.find(';', start), pathext.size());
        if (end > start) {
            extensions.push_back(widen(std::string_view{pathext}.substr(start, end - start)));
        }
        start = end + 1;
    }
    const std::wstring wide_path = widen(*path);
    for (std::size_t start = 0; start <= wide_path.size();) {
        const std::size_t end = std::min(wide_path.find(L';', start), wide_path.size());
        if (end > start) {
            const std::filesystem::path folder{wide_path.substr(start, end - start)};
            for (const std::wstring& extension : extensions) {
                std::filesystem::path candidate = folder / (widen(name) + extension);
                std::error_code error;
                if (std::filesystem::is_regular_file(candidate, error)) {
                    return candidate;
                }
            }
        }
        start = end + 1;
    }
    return std::nullopt;
}

#else

extern "C" char** environ;

namespace {

struct Fd {
    int value = -1;
    Fd() = default;
    explicit Fd(int fd) : value(fd) {}
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { reset(); }
    void reset(int fd = -1) {
        if (value >= 0) {
            ::close(value);
        }
        value = fd;
    }
};

bool make_pipe(Fd& read_end, Fd& write_end) {
    int fds[2];
    if (::pipe(fds) != 0) {
        return false;
    }
    ::fcntl(fds[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(fds[1], F_SETFD, FD_CLOEXEC);
    read_end.reset(fds[0]);
    write_end.reset(fds[1]);
    return true;
}

}  // namespace

std::expected<ProcessResult, std::string> run_process(const ProcessRequest& request) {
    Fd out_read, out_write, err_read, err_write;
    if (!make_pipe(out_read, out_write) || !make_pipe(err_read, err_write)) {
        return std::unexpected("cannot create a pipe: " + error_text(errno));
    }

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&actions, out_write.value, 1);
    posix_spawn_file_actions_adddup2(&actions, err_write.value, 2);
#if defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
    posix_spawn_file_actions_addclosefrom_np(&actions, 3);
#endif
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    short flags = POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
#if defined(__APPLE__)
    flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#endif
    posix_spawnattr_setflags(&attributes, flags);
    posix_spawnattr_setpgroup(&attributes, 0);
    sigset_t defaults;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    posix_spawnattr_setsigdefault(&attributes, &defaults);
    sigset_t none;
    sigemptyset(&none);
    posix_spawnattr_setsigmask(&attributes, &none);

    const std::string program = request.program.string();
    std::vector<std::string> argument_text{program};
    argument_text.insert(argument_text.end(), request.arguments.begin(), request.arguments.end());
    std::vector<char*> argv;
    for (std::string& text : argument_text) {
        argv.push_back(text.data());
    }
    argv.push_back(nullptr);
    std::vector<std::string> environment_text;
    for (const auto& [key, value] : request.environment) {
        environment_text.push_back(key + "=" + value);
    }
    std::vector<char*> envp;
    for (std::string& text : environment_text) {
        envp.push_back(text.data());
    }
    envp.push_back(nullptr);

    pid_t pid = 0;
    const int spawned = posix_spawn(&pid, program.c_str(), &actions, &attributes, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (spawned != 0) {
        return std::unexpected("cannot start " + request.program.generic_string() + ": " + error_text(spawned));
    }
    out_write.reset();
    err_write.reset();

    ProcessResult result;
    bool overflow = false;
    const auto deadline = std::chrono::steady_clock::now() + request.timeout;
    std::array<pollfd, 2> polls{pollfd{out_read.value, POLLIN, 0}, pollfd{err_read.value, POLLIN, 0}};
    std::array<std::string*, 2> into{&result.out, &result.err};
    int open_streams = 2;
    while (open_streams > 0) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) {
            result.timed_out = true;
            break;
        }
        const int ready = ::poll(polls.data(), polls.size(), static_cast<int>(std::min<long long>(left.count(), 1000)));
        if (ready < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        for (std::size_t i = 0; i < polls.size(); ++i) {
            if (polls[i].fd < 0 || (polls[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0) {
                continue;
            }
            char buffer[4096];
            const ssize_t got = ::read(polls[i].fd, buffer, sizeof(buffer));
            if (got > 0) {
                if (into[i]->size() + static_cast<std::size_t>(got) > request.max_output) {
                    overflow = true;
                } else {
                    into[i]->append(buffer, static_cast<std::size_t>(got));
                }
            } else if (got == 0 || errno != EINTR) {
                polls[i].fd = -1;
                --open_streams;
            }
        }
    }
    if (result.timed_out) {
        ::kill(-pid, SIGKILL);
    }
    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) {
        result.exit_code = WEXITSTATUS(status);
    } else {
        result.exit_code = -1;
    }
    if (overflow) {
        return std::unexpected(request.program.filename().generic_string() + " wrote more than " +
                               std::to_string(request.max_output) + " bytes");
    }
    return result;
}

std::optional<std::string> environment_value(std::string_view name) {
    const std::string key{name};
    const char* value = std::getenv(key.c_str());
    if (value == nullptr || *value == '\0') {
        return std::nullopt;
    }
    return std::string{value};
}

std::optional<std::filesystem::path> find_in_path(std::string_view name) {
    const std::optional<std::string> path = environment_value("PATH");
    if (!path) {
        return std::nullopt;
    }
    for (std::size_t start = 0; start <= path->size();) {
        const std::size_t end = std::min(path->find(':', start), path->size());
        if (end > start) {
            std::filesystem::path candidate = std::filesystem::path{path->substr(start, end - start)} / std::string{name};
            if (::access(candidate.c_str(), X_OK) == 0) {
                struct stat info{};
                if (::stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode)) {
                    return candidate;
                }
            }
        }
        start = end + 1;
    }
    return std::nullopt;
}

#endif

}  // namespace pulsa
