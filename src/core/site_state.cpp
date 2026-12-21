// One-way indicators in local shared memory. The tray owns the mapping. Settings opens it
// read-only just long enough to sample the rows. A missing publisher leaves every row neutral.
#include "pulsa/site_state.hpp"

#include <algorithm>
#include <atomic>
#include <format>
#include <string>

#include "pulsa/store.hpp"

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <fcntl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace pulsa {
namespace {

// Two local files, each with its own sites and up to kMaxSources imported files.
constexpr std::size_t kSlots = 2 * (1 + kMaxSources) * kMaxSites;
constexpr std::uint64_t kStateBits = 3;
using Word = std::atomic<std::uint64_t>;
static_assert(Word::is_always_lock_free);

struct Table {
    Word owner;
    Word rows[kSlots];
};

// Stable across processes. This is a cache key, never an authorization check.
template<class Char>
std::uint64_t fingerprint(const std::basic_string<Char>& text) {
    std::uint64_t key = 14695981039346656037ULL;
    for (unsigned char c : text) {
        key = (key ^ c) * 1099511628211ULL;
    }
    return key;
}

struct Mapping {
    Table* table = nullptr;
    bool publisher;
#if defined(_WIN32)
    HANDLE handle = nullptr;
#else
    std::string name;
#endif

    Mapping(const std::filesystem::path& folder, bool publish) : publisher(publish) {
        std::error_code ec;
        const auto path = std::filesystem::absolute(folder, ec).lexically_normal();
        if (ec) return;
        const auto key = fingerprint(path.generic_u8string());
#if defined(_WIN32)
        const auto name = std::format(L"Local\\PulsaSites1-{:016x}", key);
        const DWORD access = publish ? FILE_MAP_WRITE : FILE_MAP_READ;
        handle = publish ? CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0,
                                             static_cast<DWORD>(sizeof(Table)), name.c_str())
                         : OpenFileMappingW(access, FALSE, name.c_str());
        if (!handle) return;
        if (!publish || GetLastError() != ERROR_ALREADY_EXISTS) {
            table = static_cast<Table*>(MapViewOfFile(handle, access, 0, 0, sizeof(Table)));
        }
        if (table && publish) std::construct_at(table)->owner.store(GetCurrentProcessId());
#else
        // A killed process may leave a name behind. A new tray starts with a new object.
        name = std::format("/ps1-{:016x}", key ^ static_cast<std::uint64_t>(geteuid()));
        if (publish) shm_unlink(name.c_str());
        int fd = shm_open(name.c_str(), publish ? O_RDWR | O_CREAT | O_EXCL : O_RDONLY, 0600);
        if (fd < 0) return;
        struct stat info{};
        if ((!publish || ftruncate(fd, sizeof(Table)) == 0) && fstat(fd, &info) == 0 &&
            info.st_uid == geteuid() && info.st_size >= static_cast<off_t>(sizeof(Table))) {
            void* p = mmap(nullptr, sizeof(Table), publish ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
            if (p != MAP_FAILED) table = static_cast<Table*>(p);
        }
        close(fd);
        if (publish) {
            if (table) std::construct_at(table)->owner.store(getpid());
            else shm_unlink(name.c_str());
        }
#endif
    }

    Mapping(const Mapping&) = delete;
    Mapping& operator=(const Mapping&) = delete;

    ~Mapping() {
        if (table && publisher) table->owner.store(0);
#if defined(_WIN32)
        if (table) UnmapViewOfFile(table);
        if (handle) CloseHandle(handle);
#else
        if (!table) return;
        if (publisher) shm_unlink(name.c_str());
        munmap(table, sizeof(Table));
#endif
    }

    bool live() const {
        if (!table) return false;
#if defined(_WIN32)
        return table->owner.load() != 0;
#else
        const auto pid = static_cast<pid_t>(table->owner.load());
        return pid > 0 && kill(pid, 0) == 0;
#endif
    }
};

}  // namespace

std::vector<std::uint64_t> site_state_keys(std::span<const Site> sites) {
    std::vector<std::uint64_t> keys;
    keys.reserve(sites.size());
    for (const Site& site : sites) {
        keys.push_back(fingerprint(emit_sites_file({site})) & ~kStateBits);
    }
    return keys;
}

struct SiteStatePublisher::Impl {
    Mapping mapping;
    std::size_t count = 0;
};

SiteStatePublisher::SiteStatePublisher(const std::filesystem::path& folder)
    : impl_(new Impl{Mapping{folder, true}}) {}

SiteStatePublisher::~SiteStatePublisher() = default;

void SiteStatePublisher::publish(std::span<const std::uint64_t> keys, std::span<const SiteState> states) {
    auto* table = impl_->mapping.table;
    if (!table) return;
    const auto count = std::min({keys.size(), states.size(), kSlots});
    for (std::size_t i = 0; i < count; ++i) {
        // One atomic store pairs the state with its definition, even during a reload.
        table->rows[i].store(keys[i] | static_cast<std::uint64_t>(states[i]), std::memory_order_relaxed);
    }
    for (auto i = count; i < impl_->count; ++i) table->rows[i].store(0);
    impl_->count = count;
}

std::vector<SiteState> read_site_states(const std::filesystem::path& folder, std::span<const std::uint64_t> keys) {
    std::vector<SiteState> states(keys.size(), SiteState::unknown);
    if (keys.empty()) return states;
    const Mapping mapping(folder, false);
    if (!mapping.live()) return states;
    for (std::size_t i = 0; i < std::min(keys.size(), kSlots); ++i) {
        const auto value = mapping.table->rows[i].load(std::memory_order_relaxed);
        if ((value & ~kStateBits) == keys[i]) states[i] = static_cast<SiteState>(value & kStateBits);
    }
    return states;
}

}  // namespace pulsa
