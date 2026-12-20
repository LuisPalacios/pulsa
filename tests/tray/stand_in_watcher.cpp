// A stand-in StatusNotifierWatcher, for the checks of tests/tray/check-linux.sh on a private session
// bus that has no tray. It is not a tray host and draws nothing: it owns the watcher's name, records
// each registration and lists the items it holds, so a script can see pulsa-tray register, and
// register again after the watcher went away and came back. It is test code, never shipped.
#include <systemd/sd-bus.h>
#include <systemd/sd-event.h>

#include <signal.h>

#include <cerrno>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr char kWatcherName[] = "org.kde.StatusNotifierWatcher";
constexpr char kWatcherPath[] = "/StatusNotifierWatcher";

std::vector<std::string> items;

int register_item(sd_bus_message* message, void*, sd_bus_error*) {
    const char* service = nullptr;
    int r = sd_bus_message_read(message, "s", &service);
    if (r < 0) {
        return r;
    }
    const char* sender = sd_bus_message_get_sender(message);
    std::string item = service[0] == '/' ? std::string{sender ? sender : "?"} + service
                                         : std::string{service} + "/StatusNotifierItem";
    items.push_back(item);
    sd_bus_emit_signal(sd_bus_message_get_bus(message), kWatcherPath, kWatcherName, "StatusNotifierItemRegistered", "s",
                       item.c_str());
    return sd_bus_reply_method_return(message, "");
}

int register_host(sd_bus_message* message, void*, sd_bus_error*) { return sd_bus_reply_method_return(message, ""); }

int get(sd_bus*, const char*, const char*, const char* property, sd_bus_message* reply, void*, sd_bus_error*) {
    std::string_view name = property;
    if (name == "IsStatusNotifierHostRegistered") return sd_bus_message_append(reply, "b", 0);
    if (name == "ProtocolVersion") return sd_bus_message_append(reply, "i", 0);
    if (name == "RegisteredStatusNotifierItems") {
        int r = sd_bus_message_open_container(reply, 'a', "s");
        for (const std::string& item : items) {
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

const sd_bus_vtable kVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("RegisterStatusNotifierItem", "s", "", register_item, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RegisterStatusNotifierHost", "s", "", register_host, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("RegisteredStatusNotifierItems", "as", get, 0, 0),
    SD_BUS_PROPERTY("IsStatusNotifierHostRegistered", "b", get, 0, 0),
    SD_BUS_PROPERTY("ProtocolVersion", "i", get, 0, 0),
    SD_BUS_SIGNAL("StatusNotifierItemRegistered", "s", 0),
    SD_BUS_SIGNAL("StatusNotifierItemUnregistered", "s", 0),
    SD_BUS_SIGNAL("StatusNotifierHostRegistered", "", 0),
    SD_BUS_VTABLE_END,
};

#pragma GCC diagnostic pop

}  // namespace

int main() {
    sd_event* event = nullptr;
    sd_bus* bus = nullptr;
    if (sd_event_default(&event) < 0 || sd_bus_open_user(&bus) < 0) {
        return 1;
    }
    sd_bus_attach_event(bus, event, SD_EVENT_PRIORITY_NORMAL);
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGINT);
    sigaddset(&signals, SIGTERM);
    sigprocmask(SIG_BLOCK, &signals, nullptr);
    sd_event_add_signal(event, nullptr, SIGINT, nullptr, nullptr);
    sd_event_add_signal(event, nullptr, SIGTERM, nullptr, nullptr);
    if (sd_bus_add_object_vtable(bus, nullptr, kWatcherPath, kWatcherName, kVtable, nullptr) < 0 ||
        sd_bus_request_name(bus, kWatcherName, 0) < 0) {
        return 1;
    }
    sd_event_loop(event);
    sd_bus_flush_close_unref(bus);
    sd_event_unref(event);
    return 0;
}
