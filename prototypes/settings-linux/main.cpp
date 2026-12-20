// Pulsa settings prototype for Linux, on GTK 4.
//
// This is a prototype, not product code. It answers one question of the design
// document (section 3.8): can the window that manages sites be a program of its
// own, started from the tray item, with a native form and without privileges?
//
// It sends no packet. Its sites are invented. Its file is a throwaway format, one
// site per line with tabs between the fields; it is not the YAML of section 4.3.

#include <gtk/gtk.h>

#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <ctime>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr const char* kApplicationId = "io.github.luispalacios.PulsaSettingsPrototype";

struct Site {
    std::string name;
    std::string host;
    std::string sequence;
    std::string probe;
};

struct App {
    GtkApplication* application = nullptr;
    GtkWidget* window = nullptr;
    GtkWidget* list = nullptr;
    GtkWidget* name = nullptr;
    GtkWidget* host = nullptr;
    GtkWidget* sequence = nullptr;
    GtkWidget* show = nullptr;
    GtkWidget* probe = nullptr;
    GtkWidget* status = nullptr;
    GtkWidget* add = nullptr;
    GtkWidget* remove = nullptr;
    GtkWidget* save = nullptr;
    GtkWidget* close = nullptr;
    GtkWidget* question = nullptr;  // the window that asks before a site is removed
    GtkWidget* question_keep = nullptr;
    GtkWidget* question_remove = nullptr;
    std::string question_text;
    std::string question_site;
    std::vector<Site> sites;
    std::string sites_file;
    std::ofstream log;
    bool activate = true;
    bool filling_list = false;
};

App g;

// The log names sites and counts steps. It never holds a host, a port or a sequence.
void log_line(std::string_view text) {
    if (!g.log.is_open()) return;
    timeval now{};
    gettimeofday(&now, nullptr);
    tm local{};
    localtime_r(&now.tv_sec, &local);
    g.log << std::format("{:02}:{:02}:{:02}.{:03} {}\n", local.tm_hour, local.tm_min, local.tm_sec, static_cast<int>(now.tv_usec / 1000), text)
          << std::flush;
}

std::vector<std::string> split(std::string_view text, std::string_view separators, bool keep_empty) {
    std::vector<std::string> parts;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t end = std::min(text.find_first_of(separators, start), text.size());
        if (keep_empty || end > start) parts.emplace_back(text.substr(start, end - start));
        start = end + 1;
    }
    return parts;
}

// --- the rules a loader would apply ----------------------------------------------

bool valid_name(std::string_view name) {
    return !name.empty() && name.size() <= 32 &&
           std::ranges::all_of(name, [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

bool valid_host(std::string_view host) { return !host.empty() && host.size() <= 253 && host.find_first_of(" \t") == std::string_view::npos; }

// Reads "port/protocol". Returns what is wrong with it, or nullptr and the step in one form.
const char* read_step(std::string_view step, std::string& normal, bool& tcp) {
    const size_t slash = step.find('/');
    if (slash == std::string_view::npos) return "write the protocol, as in 7000/udp.";
    const std::string_view digits = step.substr(0, slash);
    int port = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), port);
    if (digits.empty() || error != std::errc{} || end != digits.data() + digits.size() || port < 1 || port > 65535) {
        return "the port is a number from 1 to 65535.";
    }
    const std::string_view protocol = step.substr(slash + 1);
    if (protocol != "udp" && protocol != "tcp") return "the protocol is udp or tcp.";
    tcp = protocol == "tcp";
    normal = std::format("{}/{}", port, protocol);
    return nullptr;
}

struct Fault {
    const char* field = nullptr;  // nullptr when the site is good
    std::string message;
};

// Checks a site and leaves its fields in one form. `self` is its place in the list, or the size of the list for a new one.
Fault check_site(Site& site, const std::vector<Site>& sites, size_t self, int& steps) {
    if (!valid_name(site.name)) return {"name", "Name: 1 to 32 lower-case letters, digits or hyphens."};
    for (size_t i = 0; i < sites.size(); ++i) {
        if (i != self && sites[i].name == site.name) return {"name", std::format("Name: a site called {} already exists.", site.name)};
    }
    if (!valid_host(site.host)) return {"host", "Host: a name or an address, without spaces."};

    const std::vector<std::string> written = split(site.sequence, " \t", false);
    if (written.empty() || written.size() > 32) return {"sequence", "Sequence: 1 to 32 steps, as in 7000/udp 8000/tcp."};
    std::string sequence;
    for (size_t i = 0; i < written.size(); ++i) {
        std::string normal;
        bool tcp = false;
        if (const char* wrong = read_step(written[i], normal, tcp)) return {"sequence", std::format("Sequence, step {}: {}", i + 1, wrong)};
        sequence += (i == 0 ? "" : " ") + normal;
    }
    site.sequence = sequence;
    steps = static_cast<int>(written.size());

    const std::vector<std::string> probe = split(site.probe, " \t", false);
    std::string normal;
    bool tcp = false;
    if (probe.size() > 1 || (probe.size() == 1 && (read_step(probe[0], normal, tcp) != nullptr || !tcp))) {
        return {"probe", "Probe: one TCP port, as in 22/tcp, or empty."};
    }
    site.probe = normal;
    return {};
}

// --- the file ----------------------------------------------------------------------

std::vector<Site> load_sites(const std::string& file, int& ignored) {
    std::vector<Site> sites;
    ignored = 0;
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line.front() == '#') continue;
        std::vector<std::string> fields = split(line, "\t", true);
        if (fields.size() < 3 || fields.size() > 4 || !valid_name(fields[0])) {
            ++ignored;
            continue;
        }
        fields.resize(4);
        sites.push_back(Site{fields[0], fields[1], fields[2], fields[3]});
    }
    return sites;
}

// GLib writes the whole file beside the old one and then puts it in its place, so a reader never finds half a file.
bool save_sites(const std::string& file, const std::vector<Site>& sites) {
    std::string text = "# Sites of the Pulsa settings prototype: name, host, sequence and probe, with tabs between them.\n"
                       "# A throwaway format with invented sites. It is not the configuration of the product.\n";
    for (const Site& site : sites) text += std::format("{}\t{}\t{}\t{}\n", site.name, site.host, site.sequence, site.probe);
    return g_file_set_contents_full(file.c_str(), text.data(), static_cast<gssize>(text.size()), G_FILE_SET_CONTENTS_CONSISTENT, 0600,
                                    nullptr) != FALSE;
}

// --- the form ------------------------------------------------------------------------

std::string text_of(GtkWidget* field) { return gtk_editable_get_text(GTK_EDITABLE(field)); }
void set_text(GtkWidget* field, std::string_view text) { gtk_editable_set_text(GTK_EDITABLE(field), std::string(text).c_str()); }
void show_status(std::string_view text) { gtk_label_set_text(GTK_LABEL(g.status), std::string(text).c_str()); }

int selected_index() {
    GtkListBoxRow* row = gtk_list_box_get_selected_row(GTK_LIST_BOX(g.list));
    return row == nullptr ? -1 : gtk_list_box_row_get_index(row);
}

void fill_form(const Site& site) {
    set_text(g.name, site.name);
    set_text(g.host, site.host);
    set_text(g.sequence, site.sequence);
    set_text(g.probe, site.probe);
}

void fill_list() {
    g.filling_list = true;
    while (GtkWidget* row = gtk_widget_get_first_child(g.list)) gtk_list_box_remove(GTK_LIST_BOX(g.list), row);
    for (const Site& site : g.sites) {
        GtkWidget* label = gtk_label_new(site.name.c_str());
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_widget_set_margin_start(label, 6);
        gtk_widget_set_margin_end(label, 6);
        gtk_list_box_append(GTK_LIST_BOX(g.list), label);
    }
    g.filling_list = false;
}

void on_row_selected(GtkListBox*, GtkListBoxRow* row, gpointer) {
    if (g.filling_list || row == nullptr) return;
    fill_form(g.sites[static_cast<size_t>(gtk_list_box_row_get_index(row))]);
    show_status("");
}

void on_add(GtkButton*, gpointer) {
    gtk_list_box_unselect_all(GTK_LIST_BOX(g.list));
    fill_form(Site{});
    show_status("New site: fill it in and save.");
    gtk_widget_grab_focus(g.name);
}

void on_save(GtkButton*, gpointer) {
    const int row = selected_index();
    const size_t place = row < 0 ? g.sites.size() : static_cast<size_t>(row);
    Site site{text_of(g.name), text_of(g.host), text_of(g.sequence), text_of(g.probe)};
    int steps = 0;
    const Fault fault = check_site(site, g.sites, place, steps);
    if (fault.field != nullptr) {
        log_line(std::format("form: rejected field={}", fault.field));
        show_status(fault.message);
        return;
    }
    const bool fresh = place == g.sites.size();
    std::vector<Site> next = g.sites;
    if (fresh) {
        next.push_back(site);
    } else {
        next[place] = site;
    }
    if (!save_sites(g.sites_file, next)) {
        log_line("file: save failed");
        show_status("The file could not be written. Nothing changed.");
        return;
    }
    g.sites = std::move(next);
    log_line(std::format("site: saved name={} steps={} probe={} new={}", site.name, steps, !site.probe.empty(), fresh));
    log_line(std::format("file: saved sites={} replaced=1", g.sites.size()));
    fill_list();
    gtk_list_box_select_row(GTK_LIST_BOX(g.list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(g.list), static_cast<int>(place)));
    show_status("Saved.");
}

void remove_answered(bool yes) {
    const std::string name = g.question_site;
    gtk_window_destroy(GTK_WINDOW(g.question));
    g.question = nullptr;
    g.question_text.clear();
    log_line(std::format("site: remove asked name={} answer={}", name, yes ? "yes" : "no"));
    if (!yes) return;
    std::vector<Site> next = g.sites;
    std::erase_if(next, [&name](const Site& site) { return site.name == name; });
    if (!save_sites(g.sites_file, next)) {
        log_line("file: save failed");
        show_status("The file could not be written. Nothing changed.");
        return;
    }
    g.sites = std::move(next);
    log_line(std::format("file: saved sites={} replaced=1", g.sites.size()));
    fill_list();
    fill_form(Site{});
    show_status("Removed.");
}

void on_question_button(GtkButton* button, gpointer) { remove_answered(GTK_WIDGET(button) == g.question_remove); }

gboolean on_question_closed(GtkWindow*, gpointer) {
    remove_answered(false);
    return TRUE;
}

void close_on_escape(GtkWidget* window) {
    GtkEventController* keys = gtk_shortcut_controller_new();
    gtk_shortcut_controller_add_shortcut(
        GTK_SHORTCUT_CONTROLLER(keys),
        gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, static_cast<GdkModifierType>(0)), gtk_named_action_new("window.close")));
    gtk_widget_add_controller(window, keys);
}

void show_window(GtkWidget* window) {
    if (g.activate) {
        gtk_window_present(GTK_WINDOW(window));
    } else {
        gtk_widget_set_visible(window, TRUE);
    }
}

// A small window of its own asks, so the prototype needs no dialog that only newer GTK releases have.
void on_remove(GtkButton*, gpointer) {
    const int row = selected_index();
    if (row < 0) {
        show_status("Choose a site first.");
        return;
    }
    g.question_site = g.sites[static_cast<size_t>(row)].name;
    g.question_text = std::format("Remove {}?", g.question_site);

    g.question = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(g.question), "Pulsa settings prototype");
    gtk_window_set_transient_for(GTK_WINDOW(g.question), GTK_WINDOW(g.window));
    gtk_window_set_modal(GTK_WINDOW(g.question), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(g.question), FALSE);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_margin_top(box, 16);
    gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_box_append(GTK_BOX(box), gtk_label_new(g.question_text.c_str()));
    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    g.question_keep = gtk_button_new_with_mnemonic("_Cancel");
    g.question_remove = gtk_button_new_with_mnemonic("_Remove");
    gtk_widget_add_css_class(g.question_remove, "destructive-action");
    gtk_box_append(GTK_BOX(buttons), g.question_keep);
    gtk_box_append(GTK_BOX(buttons), g.question_remove);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(g.question), box);
    // Enter keeps the site: the default button is the one that changes nothing.
    gtk_window_set_default_widget(GTK_WINDOW(g.question), g.question_keep);
    g_signal_connect(g.question_keep, "clicked", G_CALLBACK(on_question_button), nullptr);
    g_signal_connect(g.question_remove, "clicked", G_CALLBACK(on_question_button), nullptr);
    g_signal_connect(g.question, "close-request", G_CALLBACK(on_question_closed), nullptr);
    close_on_escape(g.question);
    show_window(g.question);
}

void on_close(GtkButton*, gpointer) { gtk_window_close(GTK_WINDOW(g.window)); }

GtkWidget* field(GtkGrid* grid, int row, const char* label_text, const char* name, GtkWidget* widget) {
    GtkWidget* label = gtk_label_new_with_mnemonic(label_text);
    gtk_widget_set_halign(label, GTK_ALIGN_END);
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), widget);
    gtk_widget_set_name(widget, name);
    gtk_widget_set_hexpand(widget, TRUE);
    g_object_set(widget, "activates-default", TRUE, nullptr);  // Enter in a field is the default button
    gtk_grid_attach(grid, label, 0, row, 1, 1);
    gtk_grid_attach(grid, widget, 1, row, 1, 1);
    return widget;
}

GtkWidget* button(const char* label, const char* name, GCallback clicked) {
    GtkWidget* widget = gtk_button_new_with_mnemonic(label);
    gtk_widget_set_name(widget, name);
    g_signal_connect(widget, "clicked", clicked, nullptr);
    return widget;
}

void build_window() {
    g.window = gtk_application_window_new(g.application);
    gtk_window_set_title(GTK_WINDOW(g.window), "Pulsa settings prototype");
    gtk_window_set_resizable(GTK_WINDOW(g.window), FALSE);

    g.list = gtk_list_box_new();
    gtk_widget_set_name(g.list, "list");
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g.list), GTK_SELECTION_SINGLE);
    g_signal_connect(g.list, "row-selected", G_CALLBACK(on_row_selected), nullptr);
#if GTK_CHECK_VERSION(4, 18, 0)
    // One stop for the Tab key, with the arrows moving inside. Before this release Tab stops at every row.
    gtk_list_box_set_tab_behavior(GTK_LIST_BOX(g.list), GTK_LIST_TAB_ITEM);
#endif
    GtkWidget* scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), g.list);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_widget_set_size_request(scroll, 170, 200);
    gtk_widget_set_vexpand(scroll, TRUE);

    g.add = button("_Add", "add", G_CALLBACK(on_add));
    g.remove = button("_Remove", "remove", G_CALLBACK(on_remove));
    GtkWidget* list_buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(list_buttons), g.add);
    gtk_box_append(GTK_BOX(list_buttons), g.remove);
    GtkWidget* left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_append(GTK_BOX(left), scroll);
    gtk_box_append(GTK_BOX(left), list_buttons);

    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    g.name = field(GTK_GRID(grid), 0, "_Name", "name", gtk_entry_new());
    g.host = field(GTK_GRID(grid), 1, "_Host", "host", gtk_entry_new());
    // The toolkit's own field for a secret: it shows dots and keeps its text out of the clipboard.
    g.sequence = field(GTK_GRID(grid), 2, "S_equence", "sequence", gtk_password_entry_new());
    g.show = gtk_check_button_new_with_mnemonic("Sho_w the sequence");
    gtk_widget_set_name(g.show, "show");
    gtk_grid_attach(GTK_GRID(grid), g.show, 1, 3, 1, 1);
    g_object_bind_property(g.show, "active", gtk_editable_get_delegate(GTK_EDITABLE(g.sequence)), "visibility", G_BINDING_DEFAULT);
    g.probe = field(GTK_GRID(grid), 4, "_Probe", "probe", gtk_entry_new());
    gtk_widget_set_size_request(g.name, 280, -1);

    g.status = gtk_label_new("");
    gtk_widget_set_name(g.status, "status");
    gtk_label_set_wrap(GTK_LABEL(g.status), TRUE);
    gtk_label_set_xalign(GTK_LABEL(g.status), 0);
    gtk_label_set_max_width_chars(GTK_LABEL(g.status), 40);
    gtk_widget_set_size_request(g.status, -1, 40);
    gtk_widget_set_valign(g.status, GTK_ALIGN_START);
    gtk_widget_set_vexpand(g.status, TRUE);

    g.close = button("_Close", "close", G_CALLBACK(on_close));
    g.save = button("_Save", "save", G_CALLBACK(on_save));
    // The button that confirms goes last on this desktop.
    GtkWidget* form_buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(form_buttons, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(form_buttons), g.close);
    gtk_box_append(GTK_BOX(form_buttons), g.save);

    GtkWidget* right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_append(GTK_BOX(right), grid);
    gtk_box_append(GTK_BOX(right), g.status);
    gtk_box_append(GTK_BOX(right), form_buttons);

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_widget_set_margin_top(root, 16);
    gtk_widget_set_margin_bottom(root, 16);
    gtk_widget_set_margin_start(root, 16);
    gtk_widget_set_margin_end(root, 16);
    gtk_box_append(GTK_BOX(root), left);
    gtk_box_append(GTK_BOX(root), right);
    gtk_window_set_child(GTK_WINDOW(g.window), root);
    gtk_window_set_default_widget(GTK_WINDOW(g.window), g.save);
    close_on_escape(g.window);
}

// --- commands from a second copy, for scripted checks -----------------------------------
//
// GApplication runs one copy: a second one hands its command line to the first and waits for
// the answer. The commands below do, from inside, what a click or a key would cause.

GtkWidget* widget_called(std::string_view name) {
    for (GtkWidget* widget : {g.list, g.add, g.remove, g.name, g.host, g.sequence, g.show, g.probe, g.save, g.close}) {
        if (name == gtk_widget_get_name(widget)) return widget;
    }
    return nullptr;
}

// The name of the control that holds the focus: the focus itself sits in a part of it.
std::string focus_name() {
    for (GtkWidget* widget = gtk_window_get_focus(GTK_WINDOW(g.window)); widget != nullptr; widget = gtk_widget_get_parent(widget)) {
        if (widget_called(gtk_widget_get_name(widget)) == widget) return gtk_widget_get_name(widget);
    }
    return "?";
}

// The state of the form, for a script to read. It goes to a file of its own, never to the log.
void dump_to(const std::string& path) {
    std::string names;
    for (const Site& site : g.sites) names += (names.empty() ? "" : ",") + site.name;

    const int row = selected_index();
    GtkWidget* fallback = gtk_window_get_default_widget(GTK_WINDOW(g.window));
    std::string text;
    text += std::format("list={}\n", names);
    text += std::format("selected={}\n", row < 0 ? std::string{} : g.sites[static_cast<size_t>(row)].name);
    text += std::format("name={}\n", text_of(g.name));
    text += std::format("host={}\n", text_of(g.host));
    text += std::format("sequence_field={}\n", gtk_check_button_get_active(GTK_CHECK_BUTTON(g.show)) ? "shown" : "hidden");
    text += std::format("sequence={}\n", text_of(g.sequence));
    text += std::format("probe={}\n", text_of(g.probe));
    text += std::format("status={}\n", gtk_label_get_text(GTK_LABEL(g.status)));
    text += std::format("focus={}\n", focus_name());
    text += std::format("default_button={}\n", fallback != nullptr ? gtk_widget_get_name(fallback) : "");
    text += std::format("visible={}\n", gtk_widget_get_visible(g.window) ? 1 : 0);
    text += std::format("active={}\n", gtk_window_is_active(GTK_WINDOW(g.window)) ? 1 : 0);
    text += std::format("question={}\n", g.question_text);
    g_file_set_contents(path.c_str(), text.data(), static_cast<gssize>(text.size()), nullptr);
}

// Where the Tab key goes, once around the form, and how many times it stops in the list.
// On this toolkit the focus selects the row it lands on, so the walk changes the selection.
void walk_to(const std::string& path) {
    std::string order;
    std::string last;
    int list_stops = 0;
    gtk_widget_grab_focus(g.save);  // the last control: the next Tab wraps around to the first
    for (int i = 0; i < 32 && last != "save"; ++i) {
        gtk_widget_child_focus(g.window, GTK_DIR_TAB_FORWARD);
        const std::string name = focus_name();
        if (name == "list") ++list_stops;
        if (name != last) order += (order.empty() ? "" : ",") + name;
        last = name;
    }
    const std::string text = std::format("tab_order={}\nlist_stops={}\n", order, list_stops);
    g_file_set_contents(path.c_str(), text.data(), static_cast<gssize>(text.size()), nullptr);
}

// Asks the window to draw itself into a picture. Nothing is copied from the screen.
void picture_to(const std::string& path) {
    GdkPaintable* paintable = gtk_widget_paintable_new(g.window);
    const int width = gtk_widget_get_width(g.window);
    const int height = gtk_widget_get_height(g.window);
    GtkSnapshot* snapshot = gtk_snapshot_new();
    gdk_paintable_snapshot(paintable, snapshot, width, height);
    GskRenderNode* node = gtk_snapshot_free_to_node(snapshot);
    GskRenderer* renderer = gtk_native_get_renderer(GTK_NATIVE(g.window));
    bool written = false;
    if (node != nullptr && renderer != nullptr) {
        GdkTexture* texture = gsk_renderer_render_texture(renderer, node, nullptr);
        written = gdk_texture_save_to_png(texture, path.c_str()) != FALSE;
        g_object_unref(texture);
    }
    if (node != nullptr) gsk_render_node_unref(node);
    g_object_unref(paintable);
    log_line(std::format("picture: written={} size={}x{}", written, width, height));
}

void run_command(const std::string& text) {
    const size_t space = text.find(' ');
    const std::string verb = text.substr(0, space);
    const std::string argument = space == std::string::npos ? std::string{} : text.substr(space + 1);
    // A "set" carries what a person would type, so the log keeps its field and drops the rest.
    log_line(std::format("command: {}", verb == "set" ? "set " + argument.substr(0, argument.find(' ')) : text.substr(0, text.find('/'))));
    if (verb == "select") {
        const auto found = std::ranges::find_if(g.sites, [&argument](const Site& site) { return site.name == argument; });
        if (found == g.sites.end()) return;
        gtk_list_box_select_row(GTK_LIST_BOX(g.list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(g.list), static_cast<int>(found - g.sites.begin())));
    } else if (verb == "set") {
        const size_t split_at = argument.find(' ');
        GtkWidget* widget = widget_called(argument.substr(0, split_at));
        if (widget != nullptr) set_text(widget, split_at == std::string::npos ? std::string{} : argument.substr(split_at + 1));
    } else if (verb == "click") {
        // The signal a click ends in. The toolkit's own "activate" would add its quarter of a second of animation.
        GtkWidget* widget = widget_called(argument);
        if (widget == g.show) {
            gtk_check_button_set_active(GTK_CHECK_BUTTON(g.show), !gtk_check_button_get_active(GTK_CHECK_BUTTON(g.show)));
        } else if (widget != nullptr) {
            g_signal_emit_by_name(widget, "clicked");
        }
    } else if (verb == "answer") {
        if (g.question != nullptr) g_signal_emit_by_name(argument == "yes" ? g.question_remove : g.question_keep, "clicked");
    } else if (verb == "key") {
        // What the key is bound to: the default button for Enter, the window's close action for Escape.
        if (argument == "return") {
            gtk_widget_activate_default(g.name);
        } else {
            gtk_widget_activate_action(g.window, "window.close", nullptr);
        }
    } else if (verb == "dump") {
        dump_to(argument);
    } else if (verb == "walk") {
        walk_to(argument);
    } else if (verb == "picture") {
        picture_to(argument);
    } else if (verb == "appearance") {
        g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", argument == "dark" ? TRUE : FALSE, nullptr);
    } else if (verb == "quit") {
        g_application_quit(G_APPLICATION(g.application));
    }
}

// --- the application --------------------------------------------------------------------

void start(const std::string& sites_file, const std::string& log_path, bool activate) {
    g.sites_file = sites_file;
    g.activate = activate;
    if (!log_path.empty()) g.log.open(log_path, std::ios::app);
    log_line(std::format("start: uid={} euid={} gtk={}.{}.{}", getuid(), geteuid(), gtk_get_major_version(), gtk_get_minor_version(),
                         gtk_get_micro_version()));
    int ignored = 0;
    g.sites = load_sites(g.sites_file, ignored);
    log_line(std::format("file: loaded sites={} ignored_lines={}", g.sites.size(), ignored));
    build_window();
    fill_list();
    show_window(g.window);
    GdkDisplay* display = gtk_widget_get_display(g.window);
    log_line(std::format("window: shown activate={} display={}", activate ? 1 : 0, G_OBJECT_TYPE_NAME(display)));
}

int on_command_line(GApplication*, GApplicationCommandLine* line, gpointer) {
    int argc = 0;
    gchar** argv = g_application_command_line_get_arguments(line, &argc);
    std::string send;
    std::string log_path;
    std::string sites_file;
    bool activate = true;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option = argv[i];
        if (option == "--no-activate") {
            activate = false;
        } else if (i + 1 < argc) {
            const char* value = argv[++i];
            if (option == "--send") send = value;
            if (option == "--log") log_path = value;
            if (option == "--sites-file") sites_file = value;
        }
    }
    g_strfreev(argv);

    if (g.window == nullptr) {
        if (!send.empty()) return 2;  // a command with no copy running to take it
        if (sites_file.empty()) {
            // Without a file named, the sites live beside the program.
            g_autofree gchar* self = g_file_read_link("/proc/self/exe", nullptr);
            g_autofree gchar* folder = g_path_get_dirname(self != nullptr ? self : ".");
            sites_file = std::string(folder) + "/sites.txt";
        }
        start(sites_file, log_path, activate);
        return 0;
    }
    if (!send.empty()) {
        run_command(send);
        return 0;
    }
    log_line("instance: a second copy asked for the window");
    if (activate) gtk_window_present(GTK_WINDOW(g.window));
    return 3;
}

void on_shutdown(GApplication*, gpointer) { log_line("stop: closed"); }

}  // namespace

int main(int argc, char** argv) {
    g.application = gtk_application_new(kApplicationId, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(g.application, "command-line", G_CALLBACK(on_command_line), nullptr);
    g_signal_connect(g.application, "shutdown", G_CALLBACK(on_shutdown), nullptr);
    const int status = g_application_run(G_APPLICATION(g.application), argc, argv);
    g_object_unref(g.application);
    return status;
}
