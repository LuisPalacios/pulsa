// std::jthread with a stop token, and a wait that the stop request ends.
#include <condition_variable>
#include <mutex>
#include <stop_token>
#include <thread>

int main() {
    std::mutex m;
    std::condition_variable_any cv;
    bool stopped = false;
    {
        std::jthread worker([&](std::stop_token token) {
            std::unique_lock lock(m);
            cv.wait(lock, token, [] { return false; });
            stopped = token.stop_requested();
        });
    }
    return stopped ? 0 : 1;
}
