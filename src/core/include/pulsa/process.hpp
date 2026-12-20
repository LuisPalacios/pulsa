// Running a short-lived program, for gh (design, section 3.6).
//
// - The argument vector and the environment are given whole: no shell parses anything, and the child
//   sees only the variables it is handed.
// - Standard output and standard error are captured, standard input is empty, and nothing else of
//   this process is passed on.
// - A child that outlives its timeout is killed with everything it started.
#pragma once

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace pulsa {

struct ProcessRequest {
    std::filesystem::path program;
    std::vector<std::string> arguments;                        // after the program's own name
    std::vector<std::pair<std::string, std::string>> environment;  // the child's whole environment
    std::chrono::milliseconds timeout{30'000};
    std::size_t max_output = 4 * 1024 * 1024;  // per stream; more is an error
};

struct ProcessResult {
    int exit_code = -1;
    std::string out;
    std::string err;
    bool timed_out = false;
};

// Runs the program and waits for it. An error means it could not start, or wrote more than allowed.
std::expected<ProcessResult, std::string> run_process(const ProcessRequest& request);

// A variable of this process's environment, or nothing when it is unset or empty.
std::optional<std::string> environment_value(std::string_view name);

// The first file named so in the folders of PATH: on Windows also with the extensions of PATHEXT.
std::optional<std::filesystem::path> find_in_path(std::string_view name);

}  // namespace pulsa
