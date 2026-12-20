// Pulsa tray prototype for Linux.
//
// This is a prototype, not product code. It answers one question of the design
// document (section 4.2): can Pulsa speak StatusNotifierItem and dbusmenu directly
// over D-Bus, with sd-bus alone, without a tray library and without privileges?
//
// It sends no packet. The sites are invented and their states are simulated.

#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>

#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr char kWatcherName[] = "org.kde.StatusNotifierWatcher";
constexpr char kWatcherPath[] = "/StatusNotifierWatcher";
constexpr char kItemPath[] = "/StatusNotifierItem";
constexpr char kItemInterface[] = "org.kde.StatusNotifierItem";
constexpr char kMenuPath[] = "/MenuBar";
constexpr char kMenuInterface[] = "com.canonical.dbusmenu";

constexpr std::uint64_t kStateTickUsec = 250'000;
constexpr std::uint64_t kNetworkQuietUsec = 1'500'000;
constexpr std::uint64_t kTimerAccuracyUsec = 10'000;  // the default of sd-event is a quarter of a second

// Menu identifiers. A site owns ten of them, from kIdSiteBase + uid * 10.
constexpr int kIdSummary = 1;
constexpr int kIdSeparatorTop = 2;
constexpr int kIdSeparatorBottom = 3;
constexpr int kIdPrototype = 4;
constexpr int kIdAddSite = 5;
constexpr int kIdRemoveSite = 6;
constexpr int kIdSimulateNetwork = 7;
constexpr int kIdQuit = 8;
constexpr int kIdSettings = 9;
constexpr int kIdSiteBase = 1000;

enum class Action { Open = 1, Close = 2, KnockAgain = 3, Check = 4 };
enum class SiteState { Unknown, Closed, Knocking, Verifying, Open };
enum class IconState { Unknown, Closed, Busy, Open };

struct Site {
    int uid = 0;
    std::string name;
    SiteState state = SiteState::Unknown;
    SiteState target = SiteState::Unknown;
    int ticks_left = 0;
};

struct MenuNode {
    int id = 0;
    std::string label;
    bool enabled = true;
    bool separator = false;
    std::vector<MenuNode> children;
};

struct App {
    sd_event* event = nullptr;
    sd_bus* bus = nullptr;
    sd_bus* system_bus = nullptr;
    sd_event_source* state_timer = nullptr;
    sd_event_source* quiet_timer = nullptr;
    std::string bus_name;
    std::vector<Site> sites;
    int next_uid = 1;
    int next_demo_site = 1;
    std::ofstream log;
    bool icons_by_name = false;
    IconState shown_icon = IconState::Unknown;
    std::string shown_tip;
    std::uint32_t revision = 1;
    int network_raw_events = 0;
    int control_fd = -1;
    std::string control_path;
    std::set<std::string> properties_read;
    std::map<int, std::pair<std::string, bool>> shown_entries; // label and enabled, as last announced
    std::string sites_file;
    std::string settings_exe;
    std::vector<std::string> settings_args;
    pid_t settings_pid = 0;
};

App g;

// --- text and log ------------------------------------------------------------

void log_line(std::string_view text) {
    if (!g.log.is_open()) return;
    const auto now = std::chrono::system_clock::now();
    const auto seconds = std::chrono::floor<std::chrono::seconds>(now);
    const auto millis = std::chrono::duration_cast<std::chrono::milliseconds>(now - seconds).count();
    const std::time_t stamp = std::chrono::system_clock::to_time_t(seconds);
    std::tm local{};
    localtime_r(&stamp, &local);
    g.log << std::format("{:02}:{:02}:{:02}.{:03} {}\n", local.tm_hour, local.tm_min, local.tm_sec, millis, text);
    g.log.flush();
}

const char* state_name(SiteState state) {
    switch (state) {
        case SiteState::Unknown: return "unknown";
        case SiteState::Closed: return "closed";
        case SiteState::Knocking: return "knocking";
        case SiteState::Verifying: return "verifying";
        case SiteState::Open: return "open";
    }
    return "?";
}

const char* icon_name(IconState state) {
    switch (state) {
        case IconState::Unknown: return "unknown";
        case IconState::Closed: return "closed";
        case IconState::Busy: return "busy";
        case IconState::Open: return "open";
    }
    return "?";
}

// Names from the freedesktop icon naming specification, for the "name" icon route.
const char* icon_theme_name(IconState state) {
    switch (state) {
        case IconState::Unknown: return "dialog-question";
        case IconState::Closed: return "network-offline";
        case IconState::Busy: return "network-transmit-receive";
        case IconState::Open: return "network-idle";
    }
    return "";
}

bool is_busy(SiteState state) { return state == SiteState::Knocking || state == SiteState::Verifying; }

std::string status_field(std::string_view key) {
    std::ifstream status("/proc/self/status");
    std::string line;
    while (std::getline(status, line)) {
        if (line.starts_with(key) && line.size() > key.size() && line[key.size()] == ':') {
            const size_t start = line.find_first_not_of(" \t", key.size() + 1);
            return start == std::string::npos ? std::string{} : line.substr(start);
        }
    }
    return "?";
}

// --- icons, drawn at run time for the "pixmap" icon route ------------------------

struct Rgb {
    std::uint8_t r, g, b;
};

Rgb icon_colour(IconState state) {
    switch (state) {
        case IconState::Unknown: return {0x8C, 0x8C, 0x8C};
        case IconState::Closed: return {0xD9, 0x4F, 0x45};
        case IconState::Busy: return {0xE8, 0xA3, 0x17};
        case IconState::Open: return {0x2E, 0xB6, 0x5C};
    }
    return {0, 0, 0};
}

// Each state has its own shape, so colour is never the only signal.
bool inside_shape(IconState state, double x, double y) {
    const double dx = x - 0.5;
    const double dy = y - 0.5;
    const double r2 = dx * dx + dy * dy;
    const auto within = [r2](double radius) { return r2 <= radius * radius; };
    switch (state) {
        case IconState::Open: return within(0.44);
        case IconState::Closed: return within(0.44) && !within(0.27);
        case IconState::Busy: return within(0.44) && !(dx > 0 && dy < 0);
        case IconState::Unknown: return (within(0.44) && !within(0.32)) || within(0.13);
    }
    return false;
}

// ARGB32 in network byte order, as the specification asks: A, R, G, B for each pixel.
std::vector<std::uint8_t> render_argb(IconState state, int size) {
    constexpr int samples = 4;
    const Rgb colour = icon_colour(state);
    std::vector<std::uint8_t> bytes(static_cast<size_t>(size) * static_cast<size_t>(size) * 4);
    for (int py = 0; py < size; ++py) {
        for (int px = 0; px < size; ++px) {
            int hits = 0;
            for (int sy = 0; sy < samples; ++sy) {
                for (int sx = 0; sx < samples; ++sx) {
                    const double x = (px + (sx + 0.5) / samples) / size;
                    const double y = (py + (sy + 0.5) / samples) / size;
                    if (inside_shape(state, x, y)) ++hits;
                }
            }
            const size_t at = (static_cast<size_t>(py) * static_cast<size_t>(size) + static_cast<size_t>(px)) * 4;
            bytes[at + 0] = static_cast<std::uint8_t>(hits * 255 / (samples * samples));
            bytes[at + 1] = colour.r;
            bytes[at + 2] = colour.g;
            bytes[at + 3] = colour.b;
        }
    }
    return bytes;
}

int append_pixmaps(sd_bus_message* reply, bool filled) {
    constexpr std::array<int, 5> sizes{16, 22, 24, 32, 48};
    int r = sd_bus_message_open_container(reply, 'a', "(iiay)");
    if (r < 0) return r;
    if (filled) {
        for (const int size : sizes) {
            const std::vector<std::uint8_t> bytes = render_argb(g.shown_icon, size);
            r = sd_bus_message_open_container(reply, 'r', "iiay");
            if (r < 0) return r;
            r = sd_bus_message_append(reply, "ii", size, size);
            if (r < 0) return r;
            r = sd_bus_message_append_array(reply, 'y', bytes.data(), bytes.size());
            if (r < 0) return r;
            r = sd_bus_message_close_container(reply);
            if (r < 0) return r;
        }
    }
    return sd_bus_message_close_container(reply);
}

// --- sites, with simulated states ----------------------------------------------

IconState aggregate_icon() {
    bool any_open = false;
    bool any_unknown = false;
    for (const Site& site : g.sites) {
        if (is_busy(site.state)) return IconState::Busy;
        any_open = any_open || site.state == SiteState::Open;
        any_unknown = any_unknown || site.state == SiteState::Unknown;
    }
    if (any_open) return IconState::Open;
    if (any_unknown || g.sites.empty()) return IconState::Unknown;
    return IconState::Closed;
}

std::string summary() {
    int open = 0;
    int closed = 0;
    int unknown = 0;
    int busy = 0;
    for (const Site& site : g.sites) {
        switch (site.state) {
            case SiteState::Open: ++open; break;
            case SiteState::Closed: ++closed; break;
            case SiteState::Unknown: ++unknown; break;
            default: ++busy; break;
        }
    }
    std::string text = std::format("Pulsa prototype: {} open, {} closed, {} unknown", open, closed, unknown);
    if (busy > 0) text += std::format(", {} working", busy);
    return text;
}

void arm(sd_event_source* timer, std::uint64_t usec) {
    sd_event_source_set_time_relative(timer, usec);
    sd_event_source_set_enabled(timer, SD_EVENT_ONESHOT);
}

void arm_state_timer() {
    const bool busy = std::ranges::any_of(g.sites, [](const Site& site) { return is_busy(site.state); });
    if (busy) {
        arm(g.state_timer, kStateTickUsec);
    } else {
        sd_event_source_set_enabled(g.state_timer, SD_EVENT_OFF);
    }
}

void announce_changed_entries();

// The model changed: tell the host that the menu and, if they differ, the icon and the tooltip are new.
void model_changed(bool force_icon = false) {
    ++g.revision;
    sd_bus_emit_signal(g.bus, kMenuPath, kMenuInterface, "LayoutUpdated", "ui", g.revision, 0);
    announce_changed_entries();
    const IconState icon = aggregate_icon();
    const std::string tip = summary();
    if (force_icon || icon != g.shown_icon) {
        g.shown_icon = icon;
        sd_bus_emit_signal(g.bus, kItemPath, kItemInterface, "NewIcon", "");
        log_line(std::format("icon: state={} route={}", icon_name(icon), g.icons_by_name ? "name" : "pixmap"));
    }
    if (tip != g.shown_tip) {
        g.shown_tip = tip;
        sd_bus_emit_signal(g.bus, kItemPath, kItemInterface, "NewToolTip", "");
    }
    log_line(std::format("menu: revision={} tip=\"{}\"", g.revision, tip));
}

Site* site_by_uid(int uid) {
    const auto found = std::ranges::find_if(g.sites, [uid](const Site& site) { return site.uid == uid; });
    return found == g.sites.end() ? nullptr : &*found;
}

Site* site_by_name(std::string_view name) {
    const auto found = std::ranges::find_if(g.sites, [name](const Site& site) { return site.name == name; });
    return found == g.sites.end() ? nullptr : &*found;
}

void start_action(Site* site, Action action) {
    if (site == nullptr || is_busy(site->state)) return;
    switch (action) {
        case Action::Open:
        case Action::KnockAgain:
            site->target = SiteState::Open;
            site->state = SiteState::Knocking;
            break;
        case Action::Close:
            site->target = SiteState::Closed;
            site->state = SiteState::Knocking;
            break;
        case Action::Check:
            site->target = site->state == SiteState::Open ? SiteState::Open : SiteState::Closed;
            site->state = SiteState::Verifying;
            break;
    }
    site->ticks_left = 3;
    log_line(std::format("site: {} -> {}", site->name, state_name(site->state)));
    arm_state_timer();
    model_changed();
}

int on_state_tick(sd_event_source*, std::uint64_t, void*) {
    bool changed = false;
    for (Site& site : g.sites) {
        if (!is_busy(site.state) || --site.ticks_left > 0) continue;
        if (site.state == SiteState::Knocking) {
            site.state = SiteState::Verifying;
            site.ticks_left = 3;
        } else {
            site.state = site.target;  // the simulated probe answered
        }
        changed = true;
        log_line(std::format("site: {} -> {}", site.name, state_name(site.state)));
    }
    arm_state_timer();
    if (changed) model_changed();
    return 0;
}

void add_site(std::string name) {
    if (name.empty()) name = std::format("demo-{}", g.next_demo_site++);
    log_line(std::format("sites: added {} (now {})", name, g.sites.size() + 1));
    Site site;
    site.uid = g.next_uid++;
    site.name = std::move(name);
    g.sites.push_back(std::move(site));
    model_changed();
}

void remove_site(std::string_view name) {
    if (g.sites.empty()) return;
    auto found = g.sites.end() - 1;
    if (!name.empty()) {
        found = std::ranges::find_if(g.sites, [name](const Site& site) { return site.name == name; });
        if (found == g.sites.end()) return;
    }
    log_line(std::format("sites: removed {} (now {})", found->name, g.sites.size() - 1));
    g.sites.erase(found);
    arm_state_timer();
    model_changed();
}

void forget_states(std::string_view reason) {
    for (Site& site : g.sites) {
        site.state = SiteState::Unknown;
        site.ticks_left = 0;
    }
    log_line(std::format("sites: all unknown, reason={}", reason));
    arm_state_timer();
    model_changed();
}

// --- the menu, rebuilt from the sites each time a host asks ------------------------

MenuNode entry_node(int id, std::string label, bool enabled = true) {
    MenuNode node;
    node.id = id;
    node.label = std::move(label);
    node.enabled = enabled;
    return node;
}

MenuNode separator_node(int id) {
    MenuNode node;
    node.id = id;
    node.separator = true;
    return node;
}

MenuNode build_menu() {
    MenuNode root;
    root.children.push_back(entry_node(kIdSummary, summary(), false));
    root.children.push_back(separator_node(kIdSeparatorTop));
    for (const Site& site : g.sites) {
        const int base = kIdSiteBase + site.uid * 10;
        MenuNode entry = entry_node(base, std::format("{}: {}", site.name, state_name(site.state)));
        const auto action = [base](Action a, const char* label) { return entry_node(base + static_cast<int>(a), label); };
        if (is_busy(site.state)) {
            entry.children.push_back(entry_node(base + 5, "Working\u2026", false));
        } else if (site.state == SiteState::Open) {
            entry.children.push_back(action(Action::Close, "Close"));
            entry.children.push_back(action(Action::KnockAgain, "Knock again"));
            entry.children.push_back(action(Action::Check, "Check now"));
        } else {
            entry.children.push_back(action(Action::Open, "Open"));
            entry.children.push_back(action(Action::Check, "Check now"));
        }
        root.children.push_back(std::move(entry));
    }
    if (!g.sites.empty()) root.children.push_back(separator_node(kIdSeparatorBottom));
    MenuNode prototype = entry_node(kIdPrototype, "Prototype");
    prototype.children.push_back(entry_node(kIdAddSite, "Add a site"));
    prototype.children.push_back(entry_node(kIdRemoveSite, "Remove the last site", !g.sites.empty()));
    prototype.children.push_back(entry_node(kIdSimulateNetwork, "Simulate a network change"));
    root.children.push_back(std::move(prototype));
    root.children.push_back(entry_node(kIdSettings, "Settings\u2026"));
    root.children.push_back(entry_node(kIdQuit, "Quit"));
    return root;
}

const MenuNode* find_node(const MenuNode& node, int id) {
    if (node.id == id) return &node;
    for (const MenuNode& child : node.children) {
        if (const MenuNode* found = find_node(child, id)) return found;
    }
    return nullptr;
}

void collect(const MenuNode& node, std::vector<const MenuNode*>& out) {
    out.push_back(&node);
    for (const MenuNode& child : node.children) collect(child, out);
}

// LayoutUpdated says that the structure changed. A host may keep the label of an entry it already
// knows, as GNOME's does, so an entry whose label or enabled flag changed is announced by itself.
void announce_changed_entries() {
    const MenuNode root = build_menu();
    std::vector<const MenuNode*> nodes;
    collect(root, nodes);
    std::map<int, std::pair<std::string, bool>> now;
    std::vector<const MenuNode*> changed;
    for (const MenuNode* node : nodes) {
        if (node->id == 0 || node->separator) continue;
        now[node->id] = {node->label, node->enabled};
        const auto before = g.shown_entries.find(node->id);
        if (before != g.shown_entries.end() && before->second != now[node->id]) changed.push_back(node);
    }
    g.shown_entries = std::move(now);
    if (changed.empty()) return;

    sd_bus_message* signal = nullptr;
    int r = sd_bus_message_new_signal(g.bus, &signal, kMenuPath, kMenuInterface, "ItemsPropertiesUpdated");
    if (r >= 0) r = sd_bus_message_open_container(signal, 'a', "(ia{sv})");
    for (const MenuNode* node : changed) {
        if (r >= 0) r = sd_bus_message_open_container(signal, 'r', "ia{sv}");
        if (r >= 0) r = sd_bus_message_append(signal, "i", node->id);
        if (r >= 0) r = sd_bus_message_open_container(signal, 'a', "{sv}");
        if (r >= 0) r = sd_bus_message_append(signal, "{sv}", "label", "s", node->label.c_str());
        if (r >= 0) r = sd_bus_message_append(signal, "{sv}", "enabled", "b", node->enabled ? 1 : 0);
        if (r >= 0) r = sd_bus_message_close_container(signal);
        if (r >= 0) r = sd_bus_message_close_container(signal);
    }
    if (r >= 0) r = sd_bus_message_close_container(signal);
    if (r >= 0) r = sd_bus_message_open_container(signal, 'a', "(ias)"); // properties removed: none
    if (r >= 0) r = sd_bus_message_close_container(signal);
    if (r >= 0) r = sd_bus_send(g.bus, signal, nullptr);
    sd_bus_message_unref(signal);
    log_line(std::format("menu: announced {} changed entries result={}", changed.size(), r >= 0 ? "ok" : "failed"));
}

// --- the settings program: a program of its own, started and waited for --------------------

// The names in the sites file that the settings prototype writes: the first field of each line.
std::vector<std::string> read_site_names(const std::string& file) {
    std::vector<std::string> names;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        if (line.empty() || line.front() == '#') continue;
        const std::string name = line.substr(0, line.find('\t'));
        if (!name.empty()) names.push_back(name);
    }
    return names;
}

void reload_sites(std::string_view reason) {
    std::vector<Site> next;
    size_t added = 0;
    for (const std::string& name : read_site_names(g.sites_file)) {
        if (const Site* old = site_by_name(name)) {
            next.push_back(*old); // a site that stays keeps its state
        } else {
            Site site;
            site.uid = g.next_uid++;
            site.name = name;
            next.push_back(std::move(site));
            ++added;
        }
    }
    const size_t removed = g.sites.size() - (next.size() - added);
    g.sites = std::move(next);
    log_line(std::format("sites: reloaded count={} added={} removed={} reason={}", g.sites.size(), added, removed, reason));
    arm_state_timer();
    model_changed();
}

int on_settings_exit(sd_event_source*, const siginfo_t* info, void*) {
    if (info->si_pid != g.settings_pid) return 0; // a second copy, which handed over to the first and left
    g.settings_pid = 0;
    log_line(std::format("settings: ended exit={}", info->si_code == CLD_EXITED ? info->si_status : -1));
    reload_sites("settings closed");
    return 0;
}

void start_settings() {
    if (access(g.settings_exe.c_str(), X_OK) != 0) {
        log_line("settings: program not found");
        return;
    }
    std::vector<std::string> words = {g.settings_exe, "--sites-file", g.sites_file};
    words.insert(words.end(), g.settings_args.begin(), g.settings_args.end());
    std::vector<char*> arguments;
    for (std::string& word : words) arguments.push_back(word.data());
    arguments.push_back(nullptr);

    // This program keeps its exit signals blocked for the event loop. The child starts with none blocked.
    posix_spawnattr_t attributes;
    sigset_t none;
    sigemptyset(&none);
    posix_spawnattr_init(&attributes);
    posix_spawnattr_setsigmask(&attributes, &none);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK);
    pid_t child = 0;
    const int error = posix_spawn(&child, g.settings_exe.c_str(), nullptr, &attributes, arguments.data(), environ);
    posix_spawnattr_destroy(&attributes);
    if (error != 0) {
        log_line(std::format("settings: start failed error={}", error));
        return;
    }
    sd_event_add_child(g.event, nullptr, child, WEXITED, on_settings_exit, nullptr);
    if (g.settings_pid != 0) {
        // The settings program runs one copy: the new one hands the request to it and leaves.
        log_line("settings: already running, asked for its window");
        return;
    }
    g.settings_pid = child;
    log_line("settings: started waiting=1");
}

void run_menu_id(int id) {
    switch (id) {
        case kIdSettings: start_settings(); return;
        case kIdQuit: sd_event_exit(g.event, 0); return;
        case kIdAddSite: add_site({}); return;
        case kIdRemoveSite: remove_site({}); return;
        case kIdSimulateNetwork: forget_states("simulated network change"); return;
        default: break;
    }
    if (id >= kIdSiteBase) {
        const int offset = id - kIdSiteBase;
        const int action = offset % 10;
        if (action >= 1 && action <= 4) start_action(site_by_uid(offset / 10), static_cast<Action>(action));
    }
}

std::vector<std::string> read_names(sd_bus_message* message) {
    std::vector<std::string> names;
    char** list = nullptr;
    if (sd_bus_message_read_strv(message, &list) >= 0 && list != nullptr) {
        for (char** item = list; *item != nullptr; ++item) {
            names.emplace_back(*item);
            std::free(*item);
        }
        std::free(list);
    }
    return names;
}

int append_properties(sd_bus_message* reply, const MenuNode& node, const std::vector<std::string>& names) {
    const auto wanted = [&names](std::string_view name) { return names.empty() || std::ranges::find(names, name) != names.end(); };
    int r = sd_bus_message_open_container(reply, 'a', "{sv}");
    if (r < 0) return r;
    if (node.separator) {
        if (wanted("type")) r = sd_bus_message_append(reply, "{sv}", "type", "s", "separator");
    } else {
        if (node.id != 0 && wanted("label")) r = sd_bus_message_append(reply, "{sv}", "label", "s", node.label.c_str());
        if (r >= 0 && !node.enabled && wanted("enabled")) r = sd_bus_message_append(reply, "{sv}", "enabled", "b", 0);
        if (r >= 0 && !node.children.empty() && wanted("children-display")) {
            r = sd_bus_message_append(reply, "{sv}", "children-display", "s", "submenu");
        }
    }
    if (r < 0) return r;
    return sd_bus_message_close_container(reply);
}

// One node of the layout: (ia{sv}av), where each child is a variant that holds the same structure.
int append_node(sd_bus_message* reply, const MenuNode& node, int depth, const std::vector<std::string>& names) {
    int r = sd_bus_message_open_container(reply, 'r', "ia{sv}av");
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "i", node.id);
    if (r < 0) return r;
    r = append_properties(reply, node, names);
    if (r < 0) return r;
    r = sd_bus_message_open_container(reply, 'a', "v");
    if (r < 0) return r;
    if (depth != 0) {
        for (const MenuNode& child : node.children) {
            r = sd_bus_message_open_container(reply, 'v', "(ia{sv}av)");
            if (r < 0) return r;
            r = append_node(reply, child, depth < 0 ? depth : depth - 1, names);
            if (r < 0) return r;
            r = sd_bus_message_close_container(reply);
            if (r < 0) return r;
        }
    }
    r = sd_bus_message_close_container(reply);
    if (r < 0) return r;
    return sd_bus_message_close_container(reply);
}

const char* sender_of(sd_bus_message* message) {
    const char* sender = sd_bus_message_get_sender(message);
    return sender != nullptr ? sender : "?";
}

int send_reply(sd_bus_message* call, sd_bus_message* reply) {
    const int r = sd_bus_send(sd_bus_message_get_bus(call), reply, nullptr);
    sd_bus_message_unref(reply);
    return r < 0 ? r : 1;
}

// --- com.canonical.dbusmenu -------------------------------------------------------

int menu_get_layout(sd_bus_message* message, void*, sd_bus_error* error) {
    int parent = 0;
    int depth = 0;
    int r = sd_bus_message_read(message, "ii", &parent, &depth);
    if (r < 0) return r;
    const std::vector<std::string> names = read_names(message);
    const MenuNode root = build_menu();
    const MenuNode* node = find_node(root, parent);
    std::string asked;
    for (const std::string& name : names) asked += (asked.empty() ? "" : ",") + name;
    log_line(std::format("host: GetLayout parent={} depth={} names=[{}] from {}", parent, depth, asked, sender_of(message)));
    if (node == nullptr) return sd_bus_error_setf(error, SD_BUS_ERROR_INVALID_ARGS, "no menu item %d", parent);
    sd_bus_message* reply = nullptr;
    r = sd_bus_message_new_method_return(message, &reply);
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "u", g.revision);
    if (r >= 0) r = append_node(reply, *node, depth, names);
    if (r < 0) {
        sd_bus_message_unref(reply);
        return r;
    }
    return send_reply(message, reply);
}

int menu_get_group_properties(sd_bus_message* message, void*, sd_bus_error*) {
    const int* ids = nullptr;
    size_t size = 0;
    int r = sd_bus_message_read_array(message, 'i', reinterpret_cast<const void**>(&ids), &size);
    if (r < 0) return r;
    const std::vector<int> wanted_ids(ids, ids + size / sizeof(int));
    const std::vector<std::string> names = read_names(message);
    log_line(std::format("host: GetGroupProperties ids={} names={} from {}", wanted_ids.size(), names.size(), sender_of(message)));
    const MenuNode root = build_menu();
    std::vector<const MenuNode*> nodes;
    collect(root, nodes);
    sd_bus_message* reply = nullptr;
    r = sd_bus_message_new_method_return(message, &reply);
    if (r < 0) return r;
    r = sd_bus_message_open_container(reply, 'a', "(ia{sv})");
    for (const MenuNode* node : nodes) {
        if (r < 0) break;
        if (!wanted_ids.empty() && std::ranges::find(wanted_ids, node->id) == wanted_ids.end()) continue;
        r = sd_bus_message_open_container(reply, 'r', "ia{sv}");
        if (r >= 0) r = sd_bus_message_append(reply, "i", node->id);
        if (r >= 0) r = append_properties(reply, *node, names);
        if (r >= 0) r = sd_bus_message_close_container(reply);
    }
    if (r >= 0) r = sd_bus_message_close_container(reply);
    if (r < 0) {
        sd_bus_message_unref(reply);
        return r;
    }
    return send_reply(message, reply);
}

int menu_get_property(sd_bus_message* message, void*, sd_bus_error* error) {
    int id = 0;
    const char* name = nullptr;
    const int r = sd_bus_message_read(message, "is", &id, &name);
    if (r < 0) return r;
    log_line(std::format("host: GetProperty id={} name={} from {}", id, name, sender_of(message)));
    const MenuNode root = build_menu();
    const MenuNode* node = find_node(root, id);
    if (node == nullptr) return sd_bus_error_setf(error, SD_BUS_ERROR_INVALID_ARGS, "no menu item %d", id);
    const std::string_view wanted = name;
    if (wanted == "label") return sd_bus_reply_method_return(message, "v", "s", node->label.c_str());
    if (wanted == "enabled") return sd_bus_reply_method_return(message, "v", "b", node->enabled ? 1 : 0);
    if (wanted == "visible") return sd_bus_reply_method_return(message, "v", "b", 1);
    if (wanted == "type") return sd_bus_reply_method_return(message, "v", "s", node->separator ? "separator" : "standard");
    if (wanted == "children-display") return sd_bus_reply_method_return(message, "v", "s", node->children.empty() ? "" : "submenu");
    return sd_bus_error_setf(error, SD_BUS_ERROR_INVALID_ARGS, "no property %s", name);
}

// A host sends "clicked" when the user chooses an entry. That is the only event that acts.
void menu_event(int id, std::string_view event, const char* sender) {
    log_line(std::format("host: Event id={} event={} from {}", id, event, sender));
    if (event == "clicked") run_menu_id(id);
}

int menu_on_event(sd_bus_message* message, void*, sd_bus_error*) {
    int id = 0;
    const char* event = nullptr;
    int r = sd_bus_message_read(message, "is", &id, &event);
    if (r < 0) return r;
    r = sd_bus_message_skip(message, "vu");
    if (r < 0) return r;
    r = sd_bus_reply_method_return(message, "");
    menu_event(id, event, sender_of(message));
    return r;
}

int menu_on_event_group(sd_bus_message* message, void*, sd_bus_error*) {
    std::vector<std::pair<int, std::string>> events;
    int r = sd_bus_message_enter_container(message, 'a', "(isvu)");
    if (r < 0) return r;
    while ((r = sd_bus_message_enter_container(message, 'r', "isvu")) > 0) {
        int id = 0;
        const char* event = nullptr;
        r = sd_bus_message_read(message, "is", &id, &event);
        if (r < 0) return r;
        r = sd_bus_message_skip(message, "vu");
        if (r < 0) return r;
        events.emplace_back(id, event);
        r = sd_bus_message_exit_container(message);
        if (r < 0) return r;
    }
    if (r < 0) return r;
    sd_bus_message* reply = nullptr;
    r = sd_bus_message_new_method_return(message, &reply);
    if (r < 0) return r;
    r = sd_bus_message_append_array(reply, 'i', nullptr, 0);
    if (r < 0) {
        sd_bus_message_unref(reply);
        return r;
    }
    r = send_reply(message, reply);
    for (const auto& [id, event] : events) menu_event(id, event, sender_of(message));
    return r;
}

int menu_about_to_show(sd_bus_message* message, void*, sd_bus_error*) {
    int id = 0;
    const int r = sd_bus_message_read(message, "i", &id);
    if (r < 0) return r;
    log_line(std::format("host: AboutToShow id={} from {}", id, sender_of(message)));
    return sd_bus_reply_method_return(message, "b", 0);
}

int menu_about_to_show_group(sd_bus_message* message, void*, sd_bus_error*) {
    log_line(std::format("host: AboutToShowGroup from {}", sender_of(message)));
    sd_bus_message* reply = nullptr;
    int r = sd_bus_message_new_method_return(message, &reply);
    if (r < 0) return r;
    r = sd_bus_message_append_array(reply, 'i', nullptr, 0);
    if (r >= 0) r = sd_bus_message_append_array(reply, 'i', nullptr, 0);
    if (r < 0) {
        sd_bus_message_unref(reply);
        return r;
    }
    return send_reply(message, reply);
}

void note_read(const char* interface, const char* property) {
    const std::string key = std::format("{}.{}", interface, property);
    if (g.properties_read.insert(key).second) log_line(std::format("host: first read of {}", key));
}

int menu_get(sd_bus*, const char*, const char* interface, const char* property, sd_bus_message* reply, void*, sd_bus_error*) {
    note_read(interface, property);
    const std::string_view name = property;
    if (name == "Version") return sd_bus_message_append(reply, "u", 3U);
    if (name == "TextDirection") return sd_bus_message_append(reply, "s", "ltr");
    if (name == "Status") return sd_bus_message_append(reply, "s", "normal");
    if (name == "IconThemePath") return sd_bus_message_append(reply, "as", 0);
    return -EINVAL;
}

// --- org.kde.StatusNotifierItem ------------------------------------------------------

int item_get(sd_bus*, const char*, const char* interface, const char* property, sd_bus_message* reply, void*, sd_bus_error*) {
    note_read(interface, property);
    const std::string_view name = property;
    if (name == "Category") return sd_bus_message_append(reply, "s", "ApplicationStatus");
    if (name == "Id") return sd_bus_message_append(reply, "s", "pulsa-tray-prototype");
    if (name == "Title") return sd_bus_message_append(reply, "s", "Pulsa prototype");
    if (name == "Status") return sd_bus_message_append(reply, "s", "Active");
    if (name == "WindowId") return sd_bus_message_append(reply, "i", 0);
    if (name == "IconThemePath") return sd_bus_message_append(reply, "s", "");
    if (name == "Menu") return sd_bus_message_append(reply, "o", kMenuPath);
    if (name == "ItemIsMenu") return sd_bus_message_append(reply, "b", 1);
    if (name == "IconName") return sd_bus_message_append(reply, "s", g.icons_by_name ? icon_theme_name(g.shown_icon) : "");
    if (name == "IconPixmap") return append_pixmaps(reply, !g.icons_by_name);
    if (name == "OverlayIconName" || name == "AttentionIconName" || name == "AttentionMovieName") {
        return sd_bus_message_append(reply, "s", "");
    }
    if (name == "OverlayIconPixmap" || name == "AttentionIconPixmap") return append_pixmaps(reply, false);
    if (name == "ToolTip") {
        int r = sd_bus_message_open_container(reply, 'r', "sa(iiay)ss");
        if (r >= 0) r = sd_bus_message_append(reply, "s", "");
        if (r >= 0) r = append_pixmaps(reply, false);
        if (r >= 0) r = sd_bus_message_append(reply, "ss", "Pulsa prototype", g.shown_tip.c_str());
        if (r >= 0) r = sd_bus_message_close_container(reply);
        return r;
    }
    return -EINVAL;
}

// The host draws the menu; these calls only say what the user did to the icon.
int item_on_pointer(sd_bus_message* message, void*, sd_bus_error*) {
    int x = 0;
    int y = 0;
    const int r = sd_bus_message_read(message, "ii", &x, &y);
    if (r < 0) return r;
    log_line(std::format("host: {} at={},{} from {}", sd_bus_message_get_member(message), x, y, sender_of(message)));
    return sd_bus_reply_method_return(message, "");
}

int item_on_scroll(sd_bus_message* message, void*, sd_bus_error*) {
    int delta = 0;
    const char* orientation = nullptr;
    const int r = sd_bus_message_read(message, "is", &delta, &orientation);
    if (r < 0) return r;
    log_line(std::format("host: Scroll delta={} orientation={} from {}", delta, orientation, sender_of(message)));
    return sd_bus_reply_method_return(message, "");
}

// The sd-bus vtable macros are written for C and trip two pedantic C++ warnings.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

const sd_bus_vtable kItemVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Category", "s", item_get, 0, 0),
    SD_BUS_PROPERTY("Id", "s", item_get, 0, 0),
    SD_BUS_PROPERTY("Title", "s", item_get, 0, 0),
    SD_BUS_PROPERTY("Status", "s", item_get, 0, 0),
    SD_BUS_PROPERTY("WindowId", "i", item_get, 0, 0),
    SD_BUS_PROPERTY("IconThemePath", "s", item_get, 0, 0),
    SD_BUS_PROPERTY("Menu", "o", item_get, 0, 0),
    SD_BUS_PROPERTY("ItemIsMenu", "b", item_get, 0, 0),
    SD_BUS_PROPERTY("IconName", "s", item_get, 0, 0),
    SD_BUS_PROPERTY("IconPixmap", "a(iiay)", item_get, 0, 0),
    SD_BUS_PROPERTY("OverlayIconName", "s", item_get, 0, 0),
    SD_BUS_PROPERTY("OverlayIconPixmap", "a(iiay)", item_get, 0, 0),
    SD_BUS_PROPERTY("AttentionIconName", "s", item_get, 0, 0),
    SD_BUS_PROPERTY("AttentionIconPixmap", "a(iiay)", item_get, 0, 0),
    SD_BUS_PROPERTY("AttentionMovieName", "s", item_get, 0, 0),
    SD_BUS_PROPERTY("ToolTip", "(sa(iiay)ss)", item_get, 0, 0),
    SD_BUS_METHOD("ContextMenu", "ii", "", item_on_pointer, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Activate", "ii", "", item_on_pointer, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SecondaryActivate", "ii", "", item_on_pointer, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Scroll", "is", "", item_on_scroll, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NewTitle", "", 0),
    SD_BUS_SIGNAL("NewIcon", "", 0),
    SD_BUS_SIGNAL("NewAttentionIcon", "", 0),
    SD_BUS_SIGNAL("NewOverlayIcon", "", 0),
    SD_BUS_SIGNAL("NewMenu", "", 0),
    SD_BUS_SIGNAL("NewToolTip", "", 0),
    SD_BUS_SIGNAL("NewStatus", "s", 0),
    SD_BUS_VTABLE_END,
};

const sd_bus_vtable kMenuVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_PROPERTY("Version", "u", menu_get, 0, 0),
    SD_BUS_PROPERTY("TextDirection", "s", menu_get, 0, 0),
    SD_BUS_PROPERTY("Status", "s", menu_get, 0, 0),
    SD_BUS_PROPERTY("IconThemePath", "as", menu_get, 0, 0),
    SD_BUS_METHOD("GetLayout", "iias", "u(ia{sv}av)", menu_get_layout, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetGroupProperties", "aias", "a(ia{sv})", menu_get_group_properties, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetProperty", "is", "v", menu_get_property, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Event", "isvu", "", menu_on_event, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("EventGroup", "a(isvu)", "ai", menu_on_event_group, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AboutToShow", "i", "b", menu_about_to_show, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AboutToShowGroup", "ai", "aiai", menu_about_to_show_group, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("ItemsPropertiesUpdated", "a(ia{sv})a(ias)", 0),
    SD_BUS_SIGNAL("LayoutUpdated", "ui", 0),
    SD_BUS_SIGNAL("ItemActivationRequested", "iu", 0),
    SD_BUS_VTABLE_END,
};

#pragma GCC diagnostic pop

// --- the watcher: register, and register again when it comes back ----------------------

int on_registered(sd_bus_message* reply, void*, sd_bus_error*) {
    if (sd_bus_message_is_method_error(reply, nullptr)) {
        const sd_bus_error* error = sd_bus_message_get_error(reply);
        // The tray is optional on Linux: without a watcher the prototype says so and stays up.
        log_line(std::format("watcher: registration failed ({}): no tray on this session, still running", error != nullptr ? error->name : "?"));
        return 0;
    }
    int host = 0;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    const int r = sd_bus_get_property_trivial(g.bus, kWatcherName, kWatcherPath, kWatcherName, "IsStatusNotifierHostRegistered", &error, 'b', &host);
    sd_bus_error_free(&error);
    log_line(std::format("watcher: registered as {} host_registered={}", g.bus_name, r < 0 ? "unknown" : (host != 0 ? "true" : "false")));
    return 0;
}

void register_item(std::string_view reason) {
    log_line(std::format("watcher: registering, reason={}", reason));
    const int r = sd_bus_call_method_async(g.bus, nullptr, kWatcherName, kWatcherPath, kWatcherName, "RegisterStatusNotifierItem", on_registered,
                                           nullptr, "s", g.bus_name.c_str());
    if (r < 0) log_line(std::format("watcher: could not send the registration: {}", std::strerror(-r)));
}

int on_watcher_owner(sd_bus_message* message, void*, sd_bus_error*) {
    const char* name = nullptr;
    const char* old_owner = nullptr;
    const char* new_owner = nullptr;
    if (sd_bus_message_read(message, "sss", &name, &old_owner, &new_owner) < 0) return 0;
    if (new_owner != nullptr && new_owner[0] != '\0') {
        register_item("the watcher has a new owner");
    } else {
        log_line("watcher: gone, the icon is not shown until one returns");
    }
    return 0;
}

// --- network and power -------------------------------------------------------------------

const char* route_message_name(unsigned type) {
    switch (type) {
        case RTM_NEWLINK: return "new-link";
        case RTM_DELLINK: return "del-link";
        case RTM_NEWADDR: return "new-address";
        case RTM_DELADDR: return "del-address";
        case RTM_NEWROUTE: return "new-route";
        case RTM_DELROUTE: return "del-route";
        default: return "other";
    }
}

int on_netlink(sd_event_source*, int fd, std::uint32_t, void*) {
    alignas(nlmsghdr) std::array<char, 16384> buffer;
    for (;;) {
        const ssize_t received = recv(fd, buffer.data(), buffer.size(), 0);
        if (received < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            if (errno == ENOBUFS) {
                // The kernel dropped messages: nothing can be inferred, a new snapshot is due.
                ++g.network_raw_events;
                log_line("monitor: overflow, a new snapshot is due");
                continue;
            }
            log_line(std::format("monitor: receive failed: {}", std::strerror(errno)));
            break;
        }
        if (received == 0) break;
        int left = static_cast<int>(received);
        for (auto* header = reinterpret_cast<nlmsghdr*>(buffer.data()); NLMSG_OK(header, left); header = NLMSG_NEXT(header, left)) {
            ++g.network_raw_events;
            log_line(std::format("monitor: raw event {}", route_message_name(header->nlmsg_type)));
        }
    }
    if (g.network_raw_events > 0) arm(g.quiet_timer, kNetworkQuietUsec);  // restarts the quiet period
    return 0;
}

int on_network_quiet(sd_event_source*, std::uint64_t, void*) {
    log_line(std::format("monitor: network changed, {} raw events coalesced into one", g.network_raw_events));
    g.network_raw_events = 0;
    forget_states("network change");
    return 0;
}

void start_network_monitor() {
    const int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_ROUTE);
    sockaddr_nl address{};
    address.nl_family = AF_NETLINK;
    address.nl_groups = RTMGRP_LINK | RTMGRP_IPV4_IFADDR | RTMGRP_IPV6_IFADDR | RTMGRP_IPV4_ROUTE | RTMGRP_IPV6_ROUTE;
    const bool bound = fd >= 0 && bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
    const bool watched = bound && sd_event_add_io(g.event, nullptr, fd, EPOLLIN, on_netlink, nullptr) >= 0;
    log_line(std::format("monitor: netlink socket={} groups_bound={} watched={}", fd >= 0, bound, watched));
}

int on_prepare_for_sleep(sd_bus_message* message, void*, sd_bus_error*) {
    int going_down = 0;
    if (sd_bus_message_read(message, "b", &going_down) < 0) return 0;
    if (going_down != 0) {
        log_line("power: suspend");
    } else {
        log_line("power: resume");
        forget_states("resume");
    }
    return 0;
}

void start_power_monitor() {
    int r = sd_bus_open_system(&g.system_bus);
    if (r >= 0) r = sd_bus_attach_event(g.system_bus, g.event, SD_EVENT_PRIORITY_NORMAL);
    if (r >= 0) {
        r = sd_bus_match_signal(g.system_bus, nullptr, "org.freedesktop.login1", "/org/freedesktop/login1", "org.freedesktop.login1.Manager",
                                "PrepareForSleep", on_prepare_for_sleep, nullptr);
    }
    log_line(std::format("power: system bus and PrepareForSleep match={}", r >= 0 ? "ok" : std::strerror(-r)));
}

// --- commands from a second instance, for scripted checks ------------------------------------

void run_text_command(std::string_view text) {
    const size_t space = text.find(' ');
    const std::string_view verb = text.substr(0, space);
    const std::string argument = space == std::string_view::npos ? std::string{} : std::string(text.substr(space + 1));
    log_line(std::format("command: {}", text));
    if (verb == "add") {
        add_site(argument);
    } else if (verb == "remove") {
        remove_site(argument);
    } else if (verb == "open") {
        start_action(site_by_name(argument), Action::Open);
    } else if (verb == "close") {
        start_action(site_by_name(argument), Action::Close);
    } else if (verb == "check") {
        start_action(site_by_name(argument), Action::Check);
    } else if (verb == "network") {
        forget_states("simulated network change");
    } else if (verb == "icons") {
        g.icons_by_name = argument == "name";
        model_changed(true);
    } else if (verb == "settings") {
        start_settings();
    } else if (verb == "quit") {
        sd_event_exit(g.event, 0);
    }
}

int on_control(sd_event_source*, int fd, std::uint32_t, void*) {
    std::array<char, 256> buffer;
    const ssize_t received = recv(fd, buffer.data(), buffer.size(), 0);
    if (received > 0) run_text_command(std::string_view(buffer.data(), static_cast<size_t>(received)));
    return 0;
}

bool control_address(const std::string& path, sockaddr_un& address) {
    address = {};
    address.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof(address.sun_path)) return false;
    std::memcpy(address.sun_path, path.data(), path.size());
    return true;
}

void start_control(const std::string& path) {
    sockaddr_un address{};
    if (!control_address(path, address)) return;
    unlink(path.c_str());
    g.control_fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    const bool bound = g.control_fd >= 0 && bind(g.control_fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) == 0;
    if (bound) {
        g.control_path = path;
        sd_event_add_io(g.event, nullptr, g.control_fd, EPOLLIN, on_control, nullptr);
    }
    log_line(std::format("control: socket bound={}", bound));
}

int send_command(const std::string& path, std::string_view text) {
    sockaddr_un address{};
    if (!control_address(path, address)) return 2;
    const int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return 2;
    const ssize_t sent = sendto(fd, text.data(), text.size(), 0, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    close(fd);
    return sent == static_cast<ssize_t>(text.size()) ? 0 : 1;
}

// --- a stand-in watcher, for checks on a private bus that has none ------------------------------
//
// It is not a tray host and draws nothing. It only lets a script see the prototype register,
// and register again after the watcher went away and came back.

std::vector<std::string> g_stand_in_items;

int stand_in_register_item(sd_bus_message* message, void*, sd_bus_error*) {
    const char* service = nullptr;
    const int r = sd_bus_message_read(message, "s", &service);
    if (r < 0) return r;
    const std::string item = service[0] == '/' ? std::format("{}{}", sender_of(message), service) : std::format("{}{}", service, kItemPath);
    g_stand_in_items.push_back(item);
    sd_bus_emit_signal(sd_bus_message_get_bus(message), kWatcherPath, kWatcherName, "StatusNotifierItemRegistered", "s", item.c_str());
    return sd_bus_reply_method_return(message, "");
}

int stand_in_register_host(sd_bus_message* message, void*, sd_bus_error*) { return sd_bus_reply_method_return(message, ""); }

int stand_in_get(sd_bus*, const char*, const char*, const char* property, sd_bus_message* reply, void*, sd_bus_error*) {
    const std::string_view name = property;
    if (name == "IsStatusNotifierHostRegistered") return sd_bus_message_append(reply, "b", 0);
    if (name == "ProtocolVersion") return sd_bus_message_append(reply, "i", 0);
    if (name == "RegisteredStatusNotifierItems") {
        int r = sd_bus_message_open_container(reply, 'a', "s");
        for (const std::string& item : g_stand_in_items) {
            if (r >= 0) r = sd_bus_message_append(reply, "s", item.c_str());
        }
        if (r >= 0) r = sd_bus_message_close_container(reply);
        return r;
    }
    return -EINVAL;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"

const sd_bus_vtable kStandInVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("RegisterStatusNotifierItem", "s", "", stand_in_register_item, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RegisterStatusNotifierHost", "s", "", stand_in_register_host, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("RegisteredStatusNotifierItems", "as", stand_in_get, 0, 0),
    SD_BUS_PROPERTY("IsStatusNotifierHostRegistered", "b", stand_in_get, 0, 0),
    SD_BUS_PROPERTY("ProtocolVersion", "i", stand_in_get, 0, 0),
    SD_BUS_SIGNAL("StatusNotifierItemRegistered", "s", 0),
    SD_BUS_SIGNAL("StatusNotifierItemUnregistered", "s", 0),
    SD_BUS_SIGNAL("StatusNotifierHostRegistered", "", 0),
    SD_BUS_VTABLE_END,
};

#pragma GCC diagnostic pop

void block_exit_signals(sd_event* event) {
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    sigaddset(&signals, SIGCHLD); // the event loop waits for the settings program through it
    sigprocmask(SIG_BLOCK, &signals, nullptr);
    sd_event_add_signal(event, nullptr, SIGINT, nullptr, nullptr);
    sd_event_add_signal(event, nullptr, SIGTERM, nullptr, nullptr);
}

int run_stand_in_watcher() {
    sd_event* event = nullptr;
    sd_bus* bus = nullptr;
    if (sd_event_default(&event) < 0 || sd_bus_open_user(&bus) < 0) return 4;
    sd_bus_attach_event(bus, event, SD_EVENT_PRIORITY_NORMAL);
    block_exit_signals(event);
    if (sd_bus_add_object_vtable(bus, nullptr, kWatcherPath, kWatcherName, kStandInVtable, nullptr) < 0) return 4;
    if (sd_bus_request_name(bus, kWatcherName, 0) < 0) return 5;
    sd_event_loop(event);
    sd_bus_flush_close_unref(bus);
    sd_event_unref(event);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::string log_path;
    std::string control_path;
    std::string send_text;
    std::string sites = "home-ssh,lab-vpn,office";
    std::string settings_args;
    bool stand_in_watcher = false;
    bool send = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option = argv[i];
        if (option == "--stand-in-watcher") {
            stand_in_watcher = true;
        } else if (i + 1 < argc) {
            const char* value = argv[++i];
            if (option == "--log") log_path = value;
            if (option == "--control") control_path = value;
            if (option == "--sites") sites = value;
            if (option == "--sites-file") g.sites_file = value;
            if (option == "--settings") g.settings_exe = value;
            if (option == "--settings-args") settings_args = value;
            if (option == "--send") {
                send = true;
                send_text = value;
            }
        }
    }
    if (send) return send_command(control_path, send_text);
    if (stand_in_watcher) return run_stand_in_watcher();

    if (!log_path.empty()) g.log.open(log_path, std::ios::app);
    log_line(std::format("start: uid={} euid={} cap_eff={} cap_prm={}", getuid(), geteuid(), status_field("CapEff"), status_field("CapPrm")));

    // Without a path, the settings prototype is the program built beside this one, and the sites file lives there.
    const std::string beside = std::filesystem::read_symlink("/proc/self/exe").parent_path().string() + "/../../settings-linux/build/";
    if (g.settings_exe.empty()) g.settings_exe = beside + "pulsa-settings-prototype";
    for (size_t at = 0; at <= settings_args.size();) {
        const size_t space = std::min(settings_args.find(' ', at), settings_args.size());
        if (space > at) g.settings_args.push_back(settings_args.substr(at, space - at));
        at = space + 1;
    }
    if (!g.sites_file.empty()) {
        // With a sites file, the sites are the ones the settings prototype keeps in it.
        sites.clear();
        for (const std::string& name : read_site_names(g.sites_file)) sites += name + ",";
        log_line(std::format("sites: loaded count={} from the file", std::ranges::count(sites, ',')));
    } else {
        g.sites_file = beside + "sites.txt";
    }

    size_t start = 0;
    while (start <= sites.size()) {
        const size_t comma = std::min(sites.find(',', start), sites.size());
        if (comma > start) {
            Site site;
            site.uid = g.next_uid++;
            site.name = sites.substr(start, comma - start);
            g.sites.push_back(std::move(site));
        }
        start = comma + 1;
    }
    g.shown_icon = aggregate_icon();
    g.shown_tip = summary();
    announce_changed_entries(); // nothing to announce yet: it records the menu a host will first read

    if (sd_event_default(&g.event) < 0) return 4;
    block_exit_signals(g.event);
    sd_event_add_time_relative(g.event, &g.state_timer, CLOCK_MONOTONIC, kStateTickUsec, kTimerAccuracyUsec, on_state_tick, nullptr);
    sd_event_add_time_relative(g.event, &g.quiet_timer, CLOCK_MONOTONIC, kNetworkQuietUsec, kTimerAccuracyUsec, on_network_quiet, nullptr);
    sd_event_source_set_enabled(g.state_timer, SD_EVENT_OFF);
    sd_event_source_set_enabled(g.quiet_timer, SD_EVENT_OFF);

    int r = sd_bus_open_user(&g.bus);
    if (r < 0) {
        log_line(std::format("bus: no session bus: {}", std::strerror(-r)));
        return 5;
    }
    sd_bus_attach_event(g.bus, g.event, SD_EVENT_PRIORITY_NORMAL);
    r = sd_bus_add_object_vtable(g.bus, nullptr, kItemPath, kItemInterface, kItemVtable, nullptr);
    if (r >= 0) r = sd_bus_add_object_vtable(g.bus, nullptr, kMenuPath, kMenuInterface, kMenuVtable, nullptr);
    if (r < 0) {
        log_line(std::format("bus: could not export the objects: {}", std::strerror(-r)));
        return 5;
    }
    g.bus_name = std::format("org.kde.StatusNotifierItem-{}-1", getpid());
    r = sd_bus_request_name(g.bus, g.bus_name.c_str(), 0);
    const char* unique = nullptr;
    sd_bus_get_unique_name(g.bus, &unique);
    log_line(std::format("bus: name={} acquired={} unique={}", g.bus_name, r >= 0, unique != nullptr ? unique : "?"));

    sd_bus_add_match(g.bus, nullptr,
                     "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',"
                     "arg0='org.kde.StatusNotifierWatcher'",
                     on_watcher_owner, nullptr);
    register_item("start");
    start_network_monitor();
    start_power_monitor();
    start_control(control_path);

    sd_event_loop(g.event);

    sd_bus_release_name(g.bus, g.bus_name.c_str());
    log_line("stop: name released");
    if (!g.control_path.empty()) unlink(g.control_path.c_str());
    if (g.system_bus != nullptr) sd_bus_flush_close_unref(g.system_bus);
    sd_bus_flush_close_unref(g.bus);
    sd_event_unref(g.event);
    return 0;
}
