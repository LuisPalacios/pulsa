// A stand-in for gh in the tests of the remote sources: it answers `--version`, `auth token` and
// `api` the way gh does, from a script the test writes, and logs what it was given. It never touches
// the network.
//
// It finds its script through GH_CONFIG_DIR, one of the variables Pulsa passes to gh, in the file
// fake-gh.conf, as "key=value" lines:
//   version=2.63.0             what --version says; absent: it prints nothing and fails
//   token.<account>=<token>    the accounts that are logged in
//   api.token=<token>          the token the API wants; another one gets HTTP 401
//   api.status=404             answer with this HTTP error instead
//   api.file=<path>            the file served; api.sha, api.type, api.size, api.encoding change the answer
//   sleep.<version|token|api>=<ms>
// Each call appends to fake-gh.log a line with its arguments and the variables that matter.
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

std::string variable(const char* name) {
#if defined(_WIN32)
    char* value = nullptr;
    std::size_t length = 0;
    if (_dupenv_s(&value, &length, name) != 0 || value == nullptr) {
        return "-";
    }
    std::string out{value};
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value == nullptr ? std::string{"-"} : std::string{value};
#endif
}

std::string encode(std::string_view data) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t i = 0;
    for (; i + 2 < data.size(); i += 3) {
        const unsigned v = (static_cast<unsigned char>(data[i]) << 16) | (static_cast<unsigned char>(data[i + 1]) << 8) |
                           static_cast<unsigned char>(data[i + 2]);
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += kAlphabet[v & 63];
    }
    if (i + 1 == data.size()) {
        const unsigned v = static_cast<unsigned char>(data[i]) << 16;
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += "==";
    } else if (i + 2 == data.size()) {
        const unsigned v = (static_cast<unsigned char>(data[i]) << 16) | (static_cast<unsigned char>(data[i + 1]) << 8);
        out += kAlphabet[(v >> 18) & 63];
        out += kAlphabet[(v >> 12) & 63];
        out += kAlphabet[(v >> 6) & 63];
        out += '=';
    }
    // gh gives the content as GitHub does, in lines of 60 characters.
    std::string wrapped;
    for (std::size_t at = 0; at < out.size(); at += 60) {
        wrapped += out.substr(at, 60);
        wrapped += '\n';
    }
    return wrapped;
}

void pause(const std::map<std::string, std::string>& conf, const std::string& step) {
    if (auto found = conf.find("sleep." + step); found != conf.end()) {
        std::this_thread::sleep_for(std::chrono::milliseconds{std::stoi(found->second)});
    }
}

std::string value(const std::map<std::string, std::string>& conf, const std::string& key, std::string fallback = {}) {
    auto found = conf.find(key);
    return found == conf.end() ? fallback : found->second;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string dir = variable("GH_CONFIG_DIR");
    if (dir == "-") {
        std::cerr << "fake gh: GH_CONFIG_DIR is not set\n";
        return 2;
    }
    const std::filesystem::path folder{dir};
    std::map<std::string, std::string> conf;
    {
        std::ifstream in(folder / "fake-gh.conf");
        std::string line;
        while (std::getline(in, line)) {
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            if (const auto equals = line.find('='); equals != std::string::npos) {
                conf[line.substr(0, equals)] = line.substr(equals + 1);
            }
        }
    }
    std::vector<std::string> args(argv + 1, argv + argc);
    {
        std::ofstream log(folder / "fake-gh.log", std::ios::app);
        log << "args:";
        for (const std::string& arg : args) {
            log << " [" << arg << "]";
        }
        log << " GH_TOKEN=" << variable("GH_TOKEN") << " GH_ENTERPRISE_TOKEN=" << variable("GH_ENTERPRISE_TOKEN")
            << " GH_HOST=" << variable("GH_HOST") << " GITHUB_TOKEN=" << variable("GITHUB_TOKEN")
            << " PULSA_STRAY=" << variable("PULSA_STRAY") << " GH_PROMPT_DISABLED=" << variable("GH_PROMPT_DISABLED")
            << "\n";
    }

    if (args.size() == 1 && args[0] == "--version") {
        pause(conf, "version");
        if (!conf.contains("version")) {
            return 1;
        }
        std::cout << "gh version " << conf["version"] << " (2026-01-01)\nhttps://github.com/cli/cli/releases/tag/v"
                  << conf["version"] << "\n";
        return 0;
    }
    if (args.size() == 6 && args[0] == "auth" && args[1] == "token" && args[2] == "--hostname" && args[4] == "--user") {
        pause(conf, "token");
        if (auto token = conf.find("token." + args[5]); token != conf.end()) {
            std::cout << token->second << "\n";
            return 0;
        }
        std::cerr << "no oauth token found for " << args[3] << " account " << args[5] << "\n";
        return 1;
    }
    if (!args.empty() && args[0] == "api") {
        pause(conf, "api");
        if (auto status = conf.find("api.status"); status != conf.end()) {
            std::cerr << "gh: Not Found (HTTP " << status->second << ")\n";
            return 1;
        }
        const std::string token = variable("GH_TOKEN") != "-" ? variable("GH_TOKEN") : variable("GH_ENTERPRISE_TOKEN");
        if (token != value(conf, "api.token")) {
            std::cerr << "gh: Bad credentials (HTTP 401)\n";
            return 1;
        }
        std::ifstream in(value(conf, "api.file"), std::ios::binary);
        const std::string body{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        std::cout << value(conf, "api.type", "file") << "\n"
                  << value(conf, "api.sha", "0123456789abcdef0123456789abcdef01234567") << "\n"
                  << value(conf, "api.size", std::to_string(body.size())) << "\n"
                  << value(conf, "api.encoding", "base64") << "\n"
                  << encode(body);
        return 0;
    }
    std::cerr << "fake gh: unknown command\n";
    return 1;
}
