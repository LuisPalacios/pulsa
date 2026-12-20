// Sends TCP knocks the way the design's engine would: a non-blocking connect(), a wait, then close().
// Usage: knock-client <host> <hold ms> <gap ms> <port> [port...]
// It prints one line per knock. The capture on the server side counts what reached the wire.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
using socket_t = SOCKET;
constexpr socket_t kInvalid = INVALID_SOCKET;
static int last_error() { return WSAGetLastError(); }
static bool in_progress(int e) { return e == WSAEWOULDBLOCK; }
static void close_socket(socket_t s) { closesocket(s); }
static bool set_nonblocking(socket_t s) {
    u_long on = 1;
    return ioctlsocket(s, FIONBIO, &on) == 0;
}
#else
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>
using socket_t = int;
constexpr socket_t kInvalid = -1;
static int last_error() { return errno; }
static bool in_progress(int e) { return e == EINPROGRESS; }
static void close_socket(socket_t s) { close(s); }
static bool set_nonblocking(socket_t s) {
    int flags = fcntl(s, F_GETFL, 0);
    return flags >= 0 && fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
}
#endif

namespace {

double now_ms() {
    using namespace std::chrono;
    static const auto start = steady_clock::now();
    return duration<double, std::milli>(steady_clock::now() - start).count();
}

bool knock(const std::string& host, const std::string& port, int hold_ms) {
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* found = nullptr;
    if (getaddrinfo(host.c_str(), port.c_str(), &hints, &found) != 0 || found == nullptr) {
        std::printf("knock port=%s error=resolve\n", port.c_str());
        return false;
    }
    socket_t s = socket(found->ai_family, found->ai_socktype, found->ai_protocol);
    if (s == kInvalid || !set_nonblocking(s)) {
        std::printf("knock port=%s error=socket\n", port.c_str());
        freeaddrinfo(found);
        return false;
    }
    double sent = now_ms();
    int rc = connect(s, found->ai_addr, static_cast<int>(found->ai_addrlen));
    int err = rc == 0 ? 0 : last_error();
    freeaddrinfo(found);
    std::this_thread::sleep_for(std::chrono::milliseconds(hold_ms));
    close_socket(s);
    std::printf("knock port=%s at_ms=%.0f hold_ms=%d connect=%s\n", port.c_str(), sent, hold_ms,
                rc == 0 ? "done" : (in_progress(err) ? "in-progress" : "error"));
    return rc == 0 || in_progress(err);
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 5) {
        std::fprintf(stderr, "usage: %s <host> <hold ms> <gap ms> <port> [port...]\n", argv[0]);
        return 2;
    }
#if defined(_WIN32)
    WSADATA data;
    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return 1;
    }
#endif
    std::string host = argv[1];
    int hold_ms = std::atoi(argv[2]);
    int gap_ms = std::atoi(argv[3]);
    bool ok = true;
    for (int i = 4; i < argc; ++i) {
        if (i > 4) {
            std::this_thread::sleep_for(std::chrono::milliseconds(gap_ms));
        }
        ok = knock(host, argv[i], hold_ms) && ok;
    }
#if defined(_WIN32)
    WSACleanup();
#endif
    return ok ? 0 : 1;
}
