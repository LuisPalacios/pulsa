// pulsa-tray on Linux: StatusNotifierItem and dbusmenu spoken directly over the session bus with
// sd-bus, a thin layer over the tray controller (design, section 4.2).
//
// - The item registers with org.kde.StatusNotifierWatcher, and again whenever the watcher gets a new
//   owner. With no watcher it says so and keeps running: the tray is optional on Linux.
// - ItemIsMenu: a host opens the menu on any click, draws it, and sends "clicked" for the entry chosen.
// - The menu is current whenever a host asks for the layout. A change raises the revision and emits
//   LayoutUpdated, and an entry whose label or enabled flag changed is also announced with
//   ItemsPropertiesUpdated, because a host may keep the labels it already has.
// - The icon is a pixmap in five sizes, one shape per state.
// - The controller calls the presenter on the core's thread: the view waits under a lock and an
//   eventfd wakes the event loop, which applies it.
// - SIGHUP reloads the configuration; SIGINT and SIGTERM quit; SIGUSR1 opens the settings window.
// - "Settings" starts pulsa-settings from the tray's own folder, on the same configuration folder, and
//   reads the configuration again when that process ends.
#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>

#include <signal.h>
#include <spawn.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "pulsa/paths.hpp"
#include "pulsa/tray.hpp"

namespace {

using pulsa::tray::IconState;

constexpr char kWatcherName[] = "org.kde.StatusNotifierWatcher";
constexpr char kWatcherPath[] = "/StatusNotifierWatcher";
constexpr char kItemPath[] = "/StatusNotifierItem";
constexpr char kItemInterface[] = "org.kde.StatusNotifierItem";
constexpr char kMenuPath[] = "/MenuBar";
constexpr char kMenuInterface[] = "com.canonical.dbusmenu";

// One dbusmenu entry. Its id stays the same for as long as its place in the menu means the same thing.
struct Node {
    int id = 0;
    std::string action;  // the controller's identifier; empty when choosing it does nothing
    std::string label;
    bool enabled = true;
    bool separator = false;
    std::vector<Node> children;
};

struct App {
    sd_event* event = nullptr;
    sd_bus* bus = nullptr;
    std::string bus_name;
    int wake_fd = -1;

    std::mutex pending_mutex;
    std::optional<pulsa::tray::View> pending;  // written on the core's thread

    std::optional<pulsa::tray::View> shown;
    Node root;
    std::uint32_t revision = 1;
    std::map<std::string, int> ids;  // a key that says what an entry is, and its dbusmenu id
    int next_id = 1;
    std::map<int, std::pair<std::string, bool>> announced;  // label and enabled, as a host last learned them

    std::filesystem::path folder;
    std::unique_ptr<pulsa::Network> network;
    std::unique_ptr<pulsa::tray::TrayController> controller;
};

App g;

void note(std::string_view text) { std::fprintf(stderr, "pulsa-tray: %.*s\n", static_cast<int>(text.size()), text.data()); }

// --- the icon, drawn at run time --------------------------------------------------------

struct Rgb {
    std::uint8_t r, g, b;
};

Rgb icon_colour(IconState state) {
    switch (state) {
        case IconState::unknown:
            return {0x8C, 0x8C, 0x8C};
        case IconState::closed:
            return {0xD9, 0x4F, 0x45};
        case IconState::busy:
            return {0xE8, 0xA3, 0x17};
        case IconState::open:
            return {0x2E, 0xB6, 0x5C};
    }
    return {0, 0, 0};
}

// Each state has its own shape, so colour is never the only signal.
bool inside_shape(IconState state, double x, double y) {
    double dx = x - 0.5;
    double dy = y - 0.5;
    double r2 = dx * dx + dy * dy;
    auto within = [r2](double radius) { return r2 <= radius * radius; };
    switch (state) {
        case IconState::open:
            return within(0.44);
        case IconState::closed:
            return within(0.44) && !within(0.27);
        case IconState::busy:
            return within(0.44) && !(dx > 0 && dy < 0);
        case IconState::unknown:
            return (within(0.44) && !within(0.32)) || within(0.13);
    }
    return false;
}

// ARGB32 in network byte order, as the specification asks: A, R, G, B for each pixel.
std::vector<std::uint8_t> render_argb(IconState state, int size) {
    constexpr int samples = 4;
    Rgb colour = icon_colour(state);
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4);
    for (int py = 0; py < size; ++py) {
        for (int px = 0; px < size; ++px) {
            int hits = 0;
            for (int sy = 0; sy < samples; ++sy) {
                for (int sx = 0; sx < samples; ++sx) {
                    double x = (px + (sx + 0.5) / samples) / size;
                    double y = (py + (sy + 0.5) / samples) / size;
                    hits += inside_shape(state, x, y) ? 1 : 0;
                }
            }
            std::size_t at = (static_cast<std::size_t>(py) * static_cast<std::size_t>(size) + static_cast<std::size_t>(px)) * 4;
            bytes[at + 0] = static_cast<std::uint8_t>(hits * 255 / (samples * samples));
            bytes[at + 1] = colour.r;
            bytes[at + 2] = colour.g;
            bytes[at + 3] = colour.b;
        }
    }
    return bytes;
}

IconState shown_icon() { return g.shown ? g.shown->icon : IconState::unknown; }

int append_pixmaps(sd_bus_message* reply, bool filled) {
    constexpr std::array<int, 5> sizes{16, 22, 24, 32, 48};
    int r = sd_bus_message_open_container(reply, 'a', "(iiay)");
    for (int size : filled ? std::span<const int>{sizes} : std::span<const int>{}) {
        std::vector<std::uint8_t> bytes = render_argb(shown_icon(), size);
        if (r >= 0) r = sd_bus_message_open_container(reply, 'r', "iiay");
        if (r >= 0) r = sd_bus_message_append(reply, "ii", size, size);
        if (r >= 0) r = sd_bus_message_append_array(reply, 'y', bytes.data(), bytes.size());
        if (r >= 0) r = sd_bus_message_close_container(reply);
    }
    if (r < 0) {
        return r;
    }
    return sd_bus_message_close_container(reply);
}

// --- the menu ------------------------------------------------------------------------------

// dbusmenu reads "_" as the mark of a mnemonic; "__" is a plain underscore.
std::string menu_text(std::string_view text) {
    std::string out;
    for (char c : text) {
        out += c;
        if (c == '_') {
            out += '_';
        }
    }
    return out;
}

int id_for(const std::string& key) {
    auto [found, added] = g.ids.try_emplace(key, g.next_id);
    if (added) {
        ++g.next_id;
    }
    return found->second;
}

// The key of an entry is its parent's key and what it is there: its action, the site it opens, or
// the rank of a separator or a line of text. So "the site lab" keeps its id while its label changes.
Node convert(const std::vector<pulsa::tray::MenuItem>& items, const std::string& parent) {
    Node node;
    int separators = 0;
    int texts = 0;
    for (const auto& item : items) {
        Node child;
        std::string key;
        if (item.separator) {
            key = parent + "/sep" + std::to_string(separators++);
            child.separator = true;
        } else if (!item.id.empty()) {
            key = parent + "/" + item.id;
        } else if (!item.children.empty()) {
            key = parent + "/sub:" + item.label;
        } else {
            key = parent + "/text" + std::to_string(texts++);
        }
        child.id = id_for(key);
        child.action = item.id;
        child.label = menu_text(item.detail.empty() ? item.label : item.label + ": " + item.detail);
        child.enabled = item.enabled;
        child.children = convert(item.children, key).children;
        node.children.push_back(std::move(child));
    }
    return node;
}

const Node* find_node(const Node& node, int id) {
    if (node.id == id) {
        return &node;
    }
    for (const Node& child : node.children) {
        if (const Node* found = find_node(child, id)) {
            return found;
        }
    }
    return nullptr;
}

void collect(const Node& node, std::vector<const Node*>& out) {
    out.push_back(&node);
    for (const Node& child : node.children) {
        collect(child, out);
    }
}

void announce_changed_entries() {
    std::vector<const Node*> nodes;
    collect(g.root, nodes);
    std::map<int, std::pair<std::string, bool>> now;
    std::vector<const Node*> changed;
    for (const Node* node : nodes) {
        if (node->id == 0 || node->separator) {
            continue;
        }
        now[node->id] = {node->label, node->enabled};
        auto before = g.announced.find(node->id);
        if (before != g.announced.end() && before->second != now[node->id]) {
            changed.push_back(node);
        }
    }
    g.announced = std::move(now);
    if (changed.empty() || g.bus == nullptr) {
        return;
    }
    sd_bus_message* signal = nullptr;
    int r = sd_bus_message_new_signal(g.bus, &signal, kMenuPath, kMenuInterface, "ItemsPropertiesUpdated");
    if (r >= 0) r = sd_bus_message_open_container(signal, 'a', "(ia{sv})");
    for (const Node* node : changed) {
        if (r >= 0) r = sd_bus_message_open_container(signal, 'r', "ia{sv}");
        if (r >= 0) r = sd_bus_message_append(signal, "i", node->id);
        if (r >= 0) r = sd_bus_message_open_container(signal, 'a', "{sv}");
        if (r >= 0) r = sd_bus_message_append(signal, "{sv}", "label", "s", node->label.c_str());
        if (r >= 0) r = sd_bus_message_append(signal, "{sv}", "enabled", "b", node->enabled ? 1 : 0);
        if (r >= 0) r = sd_bus_message_close_container(signal);
        if (r >= 0) r = sd_bus_message_close_container(signal);
    }
    if (r >= 0) r = sd_bus_message_close_container(signal);
    if (r >= 0) r = sd_bus_message_open_container(signal, 'a', "(ias)");  // properties removed: none
    if (r >= 0) r = sd_bus_message_close_container(signal);
    if (r >= 0) sd_bus_send(g.bus, signal, nullptr);
    sd_bus_message_unref(signal);
}

void apply(const pulsa::tray::View& view) {
    if (g.shown && *g.shown == view) {
        return;
    }
    bool icon_changed = !g.shown || g.shown->icon != view.icon;
    bool tip_changed = !g.shown || g.shown->tooltip != view.tooltip;
    g.shown = view;
    g.root = convert(view.menu, "");
    ++g.revision;
    if (g.bus == nullptr) {
        announce_changed_entries();
        return;
    }
    sd_bus_emit_signal(g.bus, kMenuPath, kMenuInterface, "LayoutUpdated", "ui", g.revision, 0);
    announce_changed_entries();
    if (icon_changed) {
        sd_bus_emit_signal(g.bus, kItemPath, kItemInterface, "NewIcon", "");
    }
    if (tip_changed) {
        sd_bus_emit_signal(g.bus, kItemPath, kItemInterface, "NewToolTip", "");
    }
}

// The view now, so that an estimate of time left is current when a host reads the menu.
void refresh() {
    if (g.controller) {
        apply(g.controller->view());
    }
}

int on_settings_ended(sd_event_source* source, const siginfo_t*, void*) {
    sd_event_source_disable_unref(source);
    note("the settings window closed; reading the configuration again");
    if (g.controller) {
        g.controller->reload();
    }
    return 0;
}

// Starts pulsa-settings beside this program. A second one hands over to a copy that runs and leaves;
// each is waited for, and each end reads the configuration again. With a source, it only asks whether
// to accept that source's change, since the tray itself has no toolkit to ask with.
void start_settings(const std::string& accept = {}) {
    std::error_code error;
    const std::filesystem::path self = std::filesystem::read_symlink("/proc/self/exe", error);
    const std::string program = (self.parent_path() / "pulsa-settings").string();
    const std::string folder = g.folder.string();
    std::vector<char*> arguments{const_cast<char*>(program.c_str()), const_cast<char*>("--config-dir"),
                                 const_cast<char*>(folder.c_str())};
    if (!accept.empty()) {
        arguments.push_back(const_cast<char*>("--accept"));
        arguments.push_back(const_cast<char*>(accept.c_str()));
    }
    arguments.push_back(nullptr);
    // The child starts with no blocked signal: this process blocks the ones its event loop reads.
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    sigset_t none;
    sigemptyset(&none);
    posix_spawnattr_setsigmask(&attributes, &none);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK);
    pid_t pid = 0;
    const int r = posix_spawn(&pid, program.c_str(), nullptr, &attributes, arguments.data(), environ);
    posix_spawnattr_destroy(&attributes);
    if (r != 0) {
        note(std::format("could not start pulsa-settings: {}", std::strerror(r)));
        return;
    }
    if (sd_event_add_child(g.event, nullptr, pid, WEXITED, on_settings_ended, nullptr) < 0) {
        note("could not wait for pulsa-settings");
    }
}

void choose(const std::string& action) {
    if (action == "quit") {
        sd_event_exit(g.event, 0);
        return;
    }
    if (action == "settings") {
        start_settings();
        return;
    }
    if (action.starts_with("accept:")) {
        start_settings(action.substr(7));
        return;
    }
    if (g.controller) {
        g.controller->choose(action);
        refresh();
    }
}

// --- com.canonical.dbusmenu ----------------------------------------------------------------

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

int append_properties(sd_bus_message* reply, const Node& node, const std::vector<std::string>& names) {
    auto wanted = [&names](std::string_view name) { return names.empty() || std::ranges::find(names, name) != names.end(); };
    int r = sd_bus_message_open_container(reply, 'a', "{sv}");
    if (node.separator) {
        if (r >= 0 && wanted("type")) r = sd_bus_message_append(reply, "{sv}", "type", "s", "separator");
    } else {
        if (r >= 0 && node.id != 0 && wanted("label")) r = sd_bus_message_append(reply, "{sv}", "label", "s", node.label.c_str());
        if (r >= 0 && !node.enabled && wanted("enabled")) r = sd_bus_message_append(reply, "{sv}", "enabled", "b", 0);
        if (r >= 0 && !node.children.empty() && wanted("children-display")) {
            r = sd_bus_message_append(reply, "{sv}", "children-display", "s", "submenu");
        }
    }
    if (r < 0) {
        return r;
    }
    return sd_bus_message_close_container(reply);
}

// One node of the layout: (ia{sv}av), where each child is a variant that holds the same structure.
int append_node(sd_bus_message* reply, const Node& node, int depth, const std::vector<std::string>& names) {
    int r = sd_bus_message_open_container(reply, 'r', "ia{sv}av");
    if (r >= 0) r = sd_bus_message_append(reply, "i", node.id);
    if (r >= 0) r = append_properties(reply, node, names);
    if (r >= 0) r = sd_bus_message_open_container(reply, 'a', "v");
    if (depth != 0) {
        for (const Node& child : node.children) {
            if (r >= 0) r = sd_bus_message_open_container(reply, 'v', "(ia{sv}av)");
            if (r >= 0) r = append_node(reply, child, depth < 0 ? depth : depth - 1, names);
            if (r >= 0) r = sd_bus_message_close_container(reply);
        }
    }
    if (r >= 0) r = sd_bus_message_close_container(reply);
    if (r < 0) {
        return r;
    }
    return sd_bus_message_close_container(reply);
}

int send_reply(sd_bus_message* call, sd_bus_message* reply, int r) {
    if (r >= 0) {
        r = sd_bus_send(sd_bus_message_get_bus(call), reply, nullptr);
    }
    sd_bus_message_unref(reply);
    return r < 0 ? r : 1;
}

int menu_get_layout(sd_bus_message* message, void*, sd_bus_error* error) {
    int parent = 0;
    int depth = 0;
    int r = sd_bus_message_read(message, "ii", &parent, &depth);
    if (r < 0) {
        return r;
    }
    std::vector<std::string> names = read_names(message);
    refresh();
    const Node* node = find_node(g.root, parent);
    if (node == nullptr) {
        return sd_bus_error_setf(error, SD_BUS_ERROR_INVALID_ARGS, "no menu item %d", parent);
    }
    sd_bus_message* reply = nullptr;
    r = sd_bus_message_new_method_return(message, &reply);
    if (r < 0) {
        return r;
    }
    r = sd_bus_message_append(reply, "u", g.revision);
    if (r >= 0) r = append_node(reply, *node, depth, names);
    return send_reply(message, reply, r);
}

int menu_get_group_properties(sd_bus_message* message, void*, sd_bus_error*) {
    const int* ids = nullptr;
    std::size_t size = 0;
    int r = sd_bus_message_read_array(message, 'i', reinterpret_cast<const void**>(&ids), &size);
    if (r < 0) {
        return r;
    }
    std::vector<int> wanted_ids(ids, ids + size / sizeof(int));
    std::vector<std::string> names = read_names(message);
    std::vector<const Node*> nodes;
    collect(g.root, nodes);
    sd_bus_message* reply = nullptr;
    r = sd_bus_message_new_method_return(message, &reply);
    if (r < 0) {
        return r;
    }
    r = sd_bus_message_open_container(reply, 'a', "(ia{sv})");
    for (const Node* node : nodes) {
        if (!wanted_ids.empty() && std::ranges::find(wanted_ids, node->id) == wanted_ids.end()) {
            continue;
        }
        if (r >= 0) r = sd_bus_message_open_container(reply, 'r', "ia{sv}");
        if (r >= 0) r = sd_bus_message_append(reply, "i", node->id);
        if (r >= 0) r = append_properties(reply, *node, names);
        if (r >= 0) r = sd_bus_message_close_container(reply);
    }
    if (r >= 0) r = sd_bus_message_close_container(reply);
    return send_reply(message, reply, r);
}

int menu_get_property(sd_bus_message* message, void*, sd_bus_error* error) {
    int id = 0;
    const char* name = nullptr;
    int r = sd_bus_message_read(message, "is", &id, &name);
    if (r < 0) {
        return r;
    }
    const Node* node = find_node(g.root, id);
    if (node == nullptr) {
        return sd_bus_error_setf(error, SD_BUS_ERROR_INVALID_ARGS, "no menu item %d", id);
    }
    std::string_view wanted = name;
    if (wanted == "label") return sd_bus_reply_method_return(message, "v", "s", node->label.c_str());
    if (wanted == "enabled") return sd_bus_reply_method_return(message, "v", "b", node->enabled ? 1 : 0);
    if (wanted == "visible") return sd_bus_reply_method_return(message, "v", "b", 1);
    if (wanted == "type") return sd_bus_reply_method_return(message, "v", "s", node->separator ? "separator" : "standard");
    if (wanted == "children-display") {
        return sd_bus_reply_method_return(message, "v", "s", node->children.empty() ? "" : "submenu");
    }
    return sd_bus_error_setf(error, SD_BUS_ERROR_INVALID_ARGS, "no property %s", name);
}

// "clicked" is the only event that acts: a host sends it when the user chooses an entry.
void menu_event(int id, std::string_view event) {
    const Node* node = find_node(g.root, id);
    if (event == "clicked" && node != nullptr && node->enabled && !node->action.empty()) {
        choose(node->action);
    }
}

int menu_on_event(sd_bus_message* message, void*, sd_bus_error*) {
    int id = 0;
    const char* event = nullptr;
    int r = sd_bus_message_read(message, "is", &id, &event);
    if (r >= 0) r = sd_bus_message_skip(message, "vu");
    if (r < 0) {
        return r;
    }
    std::string what = event;
    r = sd_bus_reply_method_return(message, "");
    menu_event(id, what);
    return r;
}

int menu_on_event_group(sd_bus_message* message, void*, sd_bus_error*) {
    std::vector<std::pair<int, std::string>> events;
    int r = sd_bus_message_enter_container(message, 'a', "(isvu)");
    if (r < 0) {
        return r;
    }
    while ((r = sd_bus_message_enter_container(message, 'r', "isvu")) > 0) {
        int id = 0;
        const char* event = nullptr;
        r = sd_bus_message_read(message, "is", &id, &event);
        if (r >= 0) r = sd_bus_message_skip(message, "vu");
        if (r < 0) {
            return r;
        }
        events.emplace_back(id, event);
        r = sd_bus_message_exit_container(message);
        if (r < 0) {
            return r;
        }
    }
    if (r < 0) {
        return r;
    }
    sd_bus_message* reply = nullptr;
    r = sd_bus_message_new_method_return(message, &reply);
    if (r < 0) {
        return r;
    }
    r = sd_bus_message_append_array(reply, 'i', nullptr, 0);
    r = send_reply(message, reply, r);
    for (const auto& [id, event] : events) {
        menu_event(id, event);
    }
    return r;
}

int menu_about_to_show(sd_bus_message* message, void*, sd_bus_error*) {
    int id = 0;
    int r = sd_bus_message_read(message, "i", &id);
    if (r < 0) {
        return r;
    }
    std::uint32_t before = g.revision;
    refresh();
    return sd_bus_reply_method_return(message, "b", g.revision != before ? 1 : 0);
}

int menu_about_to_show_group(sd_bus_message* message, void*, sd_bus_error*) {
    refresh();
    sd_bus_message* reply = nullptr;
    int r = sd_bus_message_new_method_return(message, &reply);
    if (r < 0) {
        return r;
    }
    r = sd_bus_message_append_array(reply, 'i', nullptr, 0);
    if (r >= 0) r = sd_bus_message_append_array(reply, 'i', nullptr, 0);
    return send_reply(message, reply, r);
}

int menu_get(sd_bus*, const char*, const char*, const char* property, sd_bus_message* reply, void*, sd_bus_error*) {
    std::string_view name = property;
    if (name == "Version") return sd_bus_message_append(reply, "u", 3U);
    if (name == "TextDirection") return sd_bus_message_append(reply, "s", "ltr");
    if (name == "Status") return sd_bus_message_append(reply, "s", "normal");
    if (name == "IconThemePath") return sd_bus_message_append(reply, "as", 0);
    return -EINVAL;
}

// --- org.kde.StatusNotifierItem -------------------------------------------------------------

int item_get(sd_bus*, const char*, const char*, const char* property, sd_bus_message* reply, void*, sd_bus_error*) {
    std::string_view name = property;
    if (name == "Category") return sd_bus_message_append(reply, "s", "ApplicationStatus");
    if (name == "Id") return sd_bus_message_append(reply, "s", "pulsa");
    if (name == "Title") return sd_bus_message_append(reply, "s", "Pulsa");
    if (name == "Status") return sd_bus_message_append(reply, "s", "Active");
    if (name == "WindowId") return sd_bus_message_append(reply, "i", 0);
    if (name == "IconThemePath") return sd_bus_message_append(reply, "s", "");
    if (name == "Menu") return sd_bus_message_append(reply, "o", kMenuPath);
    if (name == "ItemIsMenu") return sd_bus_message_append(reply, "b", 1);
    if (name == "IconName" || name == "OverlayIconName" || name == "AttentionIconName" || name == "AttentionMovieName") {
        return sd_bus_message_append(reply, "s", "");
    }
    if (name == "IconPixmap") return append_pixmaps(reply, true);
    if (name == "OverlayIconPixmap" || name == "AttentionIconPixmap") return append_pixmaps(reply, false);
    if (name == "ToolTip") {
        std::string tip = g.shown ? g.shown->tooltip : std::string{"Pulsa"};
        int r = sd_bus_message_open_container(reply, 'r', "sa(iiay)ss");
        if (r >= 0) r = sd_bus_message_append(reply, "s", "");
        if (r >= 0) r = append_pixmaps(reply, false);
        if (r >= 0) r = sd_bus_message_append(reply, "ss", "Pulsa", tip.c_str());
        if (r >= 0) r = sd_bus_message_close_container(reply);
        return r;
    }
    return -EINVAL;
}

// The host draws the menu: a click on the icon itself asks for nothing.
int item_on_pointer(sd_bus_message* message, void*, sd_bus_error*) {
    int x = 0;
    int y = 0;
    int r = sd_bus_message_read(message, "ii", &x, &y);
    if (r < 0) {
        return r;
    }
    return sd_bus_reply_method_return(message, "");
}

int item_on_scroll(sd_bus_message* message, void*, sd_bus_error*) {
    int delta = 0;
    const char* orientation = nullptr;
    int r = sd_bus_message_read(message, "is", &delta, &orientation);
    if (r < 0) {
        return r;
    }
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

// --- the watcher: register, and register again when it comes back ---------------------------

int on_registered(sd_bus_message* reply, void*, sd_bus_error*) {
    if (sd_bus_message_is_method_error(reply, nullptr)) {
        const sd_bus_error* error = sd_bus_message_get_error(reply);
        // The tray is optional on Linux: without a watcher Pulsa says so and stays up.
        note(std::format("no tray on this session ({}); still running, and the CLI works",
                         error != nullptr && error->name != nullptr ? error->name : "no watcher"));
        return 0;
    }
    note("registered with the tray");
    return 0;
}

void register_item() {
    int r = sd_bus_call_method_async(g.bus, nullptr, kWatcherName, kWatcherPath, kWatcherName,
                                     "RegisterStatusNotifierItem", on_registered, nullptr, "s", g.bus_name.c_str());
    if (r < 0) {
        note(std::format("could not ask the tray to register: {}", std::strerror(-r)));
    }
}

int on_watcher_owner(sd_bus_message* message, void*, sd_bus_error*) {
    const char* name = nullptr;
    const char* old_owner = nullptr;
    const char* new_owner = nullptr;
    if (sd_bus_message_read(message, "sss", &name, &old_owner, &new_owner) >= 0 && new_owner != nullptr &&
        new_owner[0] != '\0') {
        register_item();
    }
    return 0;
}

// --- the event loop ------------------------------------------------------------------------

int on_wake(sd_event_source*, int fd, std::uint32_t, void*) {
    std::uint64_t count = 0;
    while (read(fd, &count, sizeof(count)) > 0) {
    }
    std::optional<pulsa::tray::View> view;
    {
        std::scoped_lock lock{g.pending_mutex};
        view.swap(g.pending);
    }
    if (view) {
        apply(*view);
    }
    return 0;
}

int on_hangup(sd_event_source*, const signalfd_siginfo*, void*) {
    choose("reload");
    return 0;
}

int on_user1(sd_event_source*, const signalfd_siginfo*, void*) {
    choose("settings");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    std::optional<std::filesystem::path> folder;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--config-dir" && i + 1 < argc) {
            folder = std::filesystem::path{argv[++i]};
        } else {
            std::fprintf(stderr, "usage: pulsa-tray [--config-dir FOLDER]\n");
            return 2;
        }
    }
    if (!folder) {
        auto standard = pulsa::config_folder();
        if (!standard) {
            note("no configuration folder: " + standard.error());
            return 1;
        }
        folder = *standard;
    }
    g.folder = *folder;

    if (sd_event_default(&g.event) < 0) {
        return 1;
    }
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    sigaddset(&signals, SIGHUP);
    sigaddset(&signals, SIGUSR1);
    sigaddset(&signals, SIGCHLD);  // sd-event waits for pulsa-settings through it
    // Blocked before the core's thread starts, so only the event loop receives them.
    sigprocmask(SIG_BLOCK, &signals, nullptr);
    sd_event_add_signal(g.event, nullptr, SIGINT, nullptr, nullptr);
    sd_event_add_signal(g.event, nullptr, SIGTERM, nullptr, nullptr);
    sd_event_add_signal(g.event, nullptr, SIGHUP, on_hangup, nullptr);
    sd_event_add_signal(g.event, nullptr, SIGUSR1, on_user1, nullptr);

    g.wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (g.wake_fd < 0 || sd_event_add_io(g.event, nullptr, g.wake_fd, EPOLLIN, on_wake, nullptr) < 0) {
        return 1;
    }

    int r = sd_bus_open_user(&g.bus);
    if (r < 0) {
        note(std::format("no session bus: {}", std::strerror(-r)));
        return 1;
    }
    sd_bus_attach_event(g.bus, g.event, SD_EVENT_PRIORITY_NORMAL);
    r = sd_bus_add_object_vtable(g.bus, nullptr, kItemPath, kItemInterface, kItemVtable, nullptr);
    if (r >= 0) r = sd_bus_add_object_vtable(g.bus, nullptr, kMenuPath, kMenuInterface, kMenuVtable, nullptr);
    if (r < 0) {
        note(std::format("could not export the tray objects: {}", std::strerror(-r)));
        return 1;
    }
    g.bus_name = std::format("org.kde.StatusNotifierItem-{}-1", getpid());
    if (sd_bus_request_name(g.bus, g.bus_name.c_str(), 0) < 0) {
        note("could not own " + g.bus_name);
        return 1;
    }

    g.network = pulsa::system_network();
    int wake = g.wake_fd;
    g.controller = std::make_unique<pulsa::tray::TrayController>(
        *g.network, *folder, [wake](const pulsa::tray::View& view) {
            {
                std::scoped_lock lock{g.pending_mutex};
                g.pending = view;
            }
            std::uint64_t one = 1;
            [[maybe_unused]] auto written = write(wake, &one, sizeof(one));
        });
    refresh();

    // Only the watcher's owner changes: a new owner means a restarted tray, which knows nothing of the item.
    sd_bus_add_match(g.bus, nullptr,
                     "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                     "member='NameOwnerChanged',arg0='org.kde.StatusNotifierWatcher'",
                     on_watcher_owner, nullptr);
    register_item();

    sd_event_loop(g.event);

    // The controller stops the core's thread and the monitor before the network goes.
    g.controller.reset();
    g.network.reset();
    sd_bus_release_name(g.bus, g.bus_name.c_str());
    sd_bus_flush_close_unref(g.bus);
    close(g.wake_fd);
    sd_event_unref(g.event);
    return 0;
}
