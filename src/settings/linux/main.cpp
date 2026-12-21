// pulsa-settings on Linux: a thin GTK 4 form over the settings editor (design, section 3.8).
//
// - The toolkit lays the form out: the source holds no coordinate.
// - The sequences are the toolkit's fields for a secret: dots, and no copy of their text, until
//   "Show the sequences" is ticked.
// - GApplication runs one copy over the session bus: a second one hands its command line to the
//   first, which brings its window forward, and leaves.
// - Alt letters jump to the fields, Enter saves and Escape closes.
// - A source is checked through gh on a thread of its own; the result comes back through g_idle_add.
// - --trace FILE writes the list, the status line and the window's state, for scripted checks. It never
//   holds a value of the form: the list holds names, and a status line names a field and never repeats it.
#include <gtk/gtk.h>

#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#include "pulsa/paths.hpp"
#include "pulsa/settings.hpp"
#include "pulsa/sources.hpp"
#include "pulsa/startup.hpp"

namespace {

using pulsa::settings::Field;
using pulsa::settings::Form;

constexpr const char* kApplicationId = "io.github.luispalacios.PulsaSettings";

struct App {
    GtkApplication* application = nullptr;
    GtkWidget* window = nullptr;
    GtkWidget* list = nullptr;
    GtkWidget* name = nullptr;
    GtkWidget* host = nullptr;
    GtkWidget* open = nullptr;
    GtkWidget* close_sequence = nullptr;
    GtkWidget* show = nullptr;
    GtkWidget* probe = nullptr;
    GtkWidget* status = nullptr;
    GtkWidget* remove = nullptr;
    GtkWidget* save = nullptr;
    GtkWidget* account = nullptr;
    GtkWidget* link = nullptr;
    GtkWidget* sources = nullptr;
    GtkWidget* source_status = nullptr;
    GtkWidget* new_source = nullptr;
    GtkWidget* remove_source = nullptr;
    GtkWidget* save_source = nullptr;
    GtkWidget* question = nullptr;  // the window that asks before a site or a source is removed
    GtkWidget* question_remove = nullptr;
    bool question_for_source = false;
    std::optional<pulsa::settings::Editor> editor;
    std::optional<std::size_t> editing;
    std::optional<std::size_t> source;  // the source in its fields; none for a new one
    bool checking = false;              // a source is being checked through gh
    std::string trace;
    bool filling = false;
};

App g;

void trace(std::string_view line) {
    if (g.trace.empty()) {
        return;
    }
    if (FILE* out = std::fopen(g.trace.c_str(), "a")) {
        std::fprintf(out, "%.*s\n", static_cast<int>(line.size()), line.data());
        std::fclose(out);
    }
}

void trace_list() {
    std::string line = "list:";
    for (const pulsa::settings::Entry& entry : g.editor->entries()) {
        line += (line.size() == 5 ? " " : ", ") + pulsa::settings::entry_label(entry);
    }
    trace(line);
}

std::string text_of(GtkWidget* widget) { return gtk_editable_get_text(GTK_EDITABLE(widget)); }

void set_text(GtkWidget* widget, const std::string& text) { gtk_editable_set_text(GTK_EDITABLE(widget), text.c_str()); }

void show_status(std::string_view text) {
    const std::string copy{text};
    gtk_label_set_text(GTK_LABEL(g.status), copy.c_str());
    trace("status: " + copy);
}

GtkWidget* field_widget(Field field) {
    switch (field) {
        case Field::name: return g.name;
        case Field::host: return g.host;
        case Field::open: return g.open;
        case Field::close: return g.close_sequence;
        case Field::probe: return g.probe;
        case Field::none: break;
    }
    return g.name;
}

void fill_list() {
    g.filling = true;
    while (GtkWidget* row = gtk_widget_get_first_child(g.list)) {
        gtk_list_box_remove(GTK_LIST_BOX(g.list), row);
    }
    for (const pulsa::settings::Entry& entry : g.editor->entries()) {
        GtkWidget* label = gtk_label_new(pulsa::settings::entry_label(entry).c_str());
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_widget_set_margin_start(label, 6);
        gtk_widget_set_margin_end(label, 6);
        gtk_list_box_append(GTK_LIST_BOX(g.list), label);
    }
    g.filling = false;
}

void select_row(std::optional<std::size_t> index) {
    g.filling = true;
    if (index) {
        gtk_list_box_select_row(GTK_LIST_BOX(g.list), gtk_list_box_get_row_at_index(GTK_LIST_BOX(g.list), static_cast<int>(*index)));
    } else {
        gtk_list_box_unselect_all(GTK_LIST_BOX(g.list));
    }
    g.filling = false;
}

// Puts a site in the form, or empties it for a new one. The sequences are hidden again.
void load_form(std::optional<std::size_t> index) {
    g.editing = index;
    gtk_check_button_set_active(GTK_CHECK_BUTTON(g.show), FALSE);
    const Form form = g.editor->form(index);
    set_text(g.name, form.name);
    set_text(g.host, form.host);
    set_text(g.open, form.open);
    set_text(g.close_sequence, form.close);
    set_text(g.probe, form.probe);
    const gboolean editable = g.editor->editable(index) ? TRUE : FALSE;
    for (GtkWidget* widget : {g.name, g.host, g.open, g.close_sequence, g.probe}) {
        gtk_editable_set_editable(GTK_EDITABLE(widget), editable);
    }
    gtk_widget_set_sensitive(g.save, editable);
    gtk_widget_set_sensitive(g.remove, index && editable ? TRUE : FALSE);
    show_status(g.editor->note(index));
}

// --- sources -----------------------------------------------------------------------

void trace_sources() {
    std::string line = "sources:";
    for (const pulsa::settings::SourceEntry& entry : g.editor->sources()) {
        line += (line.size() == 8 ? " " : ", ") + pulsa::settings::source_label(entry);
    }
    trace(line);
}

void show_source_status(std::string_view text) {
    const std::string copy{text};
    gtk_label_set_text(GTK_LABEL(g.source_status), copy.c_str());
    trace("source status: " + copy);
}

void fill_sources(std::optional<std::size_t> select) {
    g.filling = true;
    while (GtkWidget* row = gtk_widget_get_first_child(g.sources)) {
        gtk_list_box_remove(GTK_LIST_BOX(g.sources), row);
    }
    for (const pulsa::settings::SourceEntry& entry : g.editor->sources()) {
        GtkWidget* label = gtk_label_new(pulsa::settings::source_label(entry).c_str());
        gtk_label_set_xalign(GTK_LABEL(label), 0);
        gtk_widget_set_margin_start(label, 6);
        gtk_widget_set_margin_end(label, 6);
        gtk_list_box_append(GTK_LIST_BOX(g.sources), label);
    }
    if (select) {
        gtk_list_box_select_row(GTK_LIST_BOX(g.sources),
                                gtk_list_box_get_row_at_index(GTK_LIST_BOX(g.sources), static_cast<int>(*select)));
    }
    g.filling = false;
}

// What the Sources section lets me do: nothing while gh is checking, nothing but New on a source of
// pulsa.yaml.
void enable_source_controls() {
    const bool chosen = g.source && *g.source < g.editor->sources().size();
    const bool own = !chosen || g.editor->sources()[*g.source].own;
    for (GtkWidget* entry : {g.account, g.link}) {
        gtk_editable_set_editable(GTK_EDITABLE(entry), own && !g.checking ? TRUE : FALSE);
    }
    gtk_widget_set_sensitive(g.save_source, own && !g.checking ? TRUE : FALSE);
    gtk_widget_set_sensitive(g.remove_source, chosen && own && !g.checking ? TRUE : FALSE);
    gtk_widget_set_sensitive(g.new_source, g.checking ? FALSE : TRUE);
    gtk_widget_set_sensitive(g.sources, g.checking ? FALSE : TRUE);
}

// Puts a source in its fields, or empties them for a new one, and says how it stands.
void load_source(std::optional<std::size_t> index) {
    g.source = index;
    const bool chosen = index && *index < g.editor->sources().size();
    const pulsa::settings::SourceEntry entry = chosen ? g.editor->sources()[*index] : pulsa::settings::SourceEntry{};
    set_text(g.account, entry.account);
    set_text(g.link, entry.link);
    enable_source_controls();
    if (!chosen) {
        show_source_status("New source: the gh account that can open the file, and the link to it as GitHub shows it.");
    } else if (!entry.own) {
        show_source_status(entry.status + " It is written by hand in pulsa.yaml; change it there.");
    } else {
        show_source_status(entry.status);
    }
}

void on_source_selected(GtkListBox*, GtkListBoxRow* row, gpointer) {
    if (g.filling || g.checking) {
        return;
    }
    load_source(row == nullptr ? std::nullopt
                               : std::optional<std::size_t>{static_cast<std::size_t>(gtk_list_box_row_get_index(row))});
}

void on_new_source(GtkButton*, gpointer) {
    fill_sources(std::nullopt);
    load_source(std::nullopt);
    gtk_widget_grab_focus(g.account);
}

struct Checked {
    pulsa::settings::SourceCheck result;
    std::string account;
    std::string link;
};

gboolean on_source_checked(gpointer data) {
    std::unique_ptr<Checked> checked{static_cast<Checked*>(data)};
    g.checking = false;
    const std::optional<std::string> problem = g.editor->load();
    fill_list();
    load_form(std::nullopt);
    const std::optional<std::size_t> index =
        checked->result.ok ? g.editor->source_index(checked->result.name) : g.source;
    fill_sources(index);
    load_source(index);
    if (!checked->result.ok) {
        // Keep what was typed, so it can be corrected.
        set_text(g.account, checked->account);
        set_text(g.link, checked->link);
        gtk_widget_grab_focus(checked->account.empty() ? g.account : g.link);
    }
    trace_list();
    trace_sources();
    show_source_status(problem ? "The configuration has an error: " + *problem : checked->result.message);
    return G_SOURCE_REMOVE;
}

// Reads the file through gh on a thread of its own: gh can take a while, and the window keeps answering.
// Enter in either field does the same.
void on_save_source(GtkWidget*, gpointer) {
    if (g.checking) {
        return;
    }
    const std::string replacing =
        g.source && *g.source < g.editor->sources().size() ? g.editor->sources()[*g.source].name : std::string{};
    std::string account = text_of(g.account);
    std::string link = text_of(g.link);
    g.checking = true;
    enable_source_controls();
    show_source_status("Checking with gh\u2026");
    std::thread([folder = g.editor->folder(), replacing, account = std::move(account), link = std::move(link)] {
        pulsa::GhFetcher fetcher;
        auto* checked = new Checked{pulsa::settings::check_source(folder, replacing, account, link, fetcher), account, link};
        g_idle_add(on_source_checked, checked);
    }).detach();
}

void on_row_selected(GtkListBox*, GtkListBoxRow* row, gpointer) {
    if (g.filling) {
        return;
    }
    load_form(row == nullptr ? std::nullopt : std::optional<std::size_t>{static_cast<std::size_t>(gtk_list_box_row_get_index(row))});
}

void on_add(GtkButton*, gpointer) {
    select_row(std::nullopt);
    load_form(std::nullopt);
    show_status("New site: fill it in and save.");
    gtk_widget_grab_focus(g.name);
}

void on_save(GtkButton*, gpointer) {
    const Form form{text_of(g.name), text_of(g.host), text_of(g.open), text_of(g.close_sequence), text_of(g.probe)};
    auto saved = g.editor->save(g.editing, form);
    if (!saved) {
        show_status(saved.error().message);
        gtk_widget_grab_focus(field_widget(saved.error().field));
        return;
    }
    const std::optional<std::size_t> index = g.editor->index_of(*saved);
    fill_list();
    select_row(index);
    load_form(index);
    trace_list();
    show_status("Saved.");
}

void remove_answered(bool yes) {
    const std::optional<std::size_t> index = g.question_for_source ? g.source : g.editing;
    gtk_window_destroy(GTK_WINDOW(g.question));
    g.question = nullptr;
    if (!yes || !index) {
        return;
    }
    if (g.question_for_source) {
        const std::string name = g.editor->sources()[*index].name;
        auto removed = g.editor->remove_source_at(*index);
        if (!removed) {
            show_source_status(removed.error());
            return;
        }
        fill_list();
        load_form(std::nullopt);
        fill_sources(std::nullopt);
        load_source(std::nullopt);
        trace_list();
        trace_sources();
        show_source_status("Removed the source " + name + ".");
        return;
    }
    auto removed = g.editor->remove(*index);
    if (!removed) {
        show_status(removed.error());
        return;
    }
    fill_list();
    load_form(std::nullopt);
    trace_list();
    show_status("Removed.");
}

void on_question_button(GtkButton* button, gpointer) { remove_answered(GTK_WIDGET(button) == g.question_remove); }

gboolean on_question_closed(GtkWindow*, gpointer) {
    remove_answered(false);
    return TRUE;
}

void close_on_escape(GtkWidget* window) {
    GtkEventController* keys = gtk_shortcut_controller_new();
    gtk_shortcut_controller_add_shortcut(GTK_SHORTCUT_CONTROLLER(keys),
                                         gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, static_cast<GdkModifierType>(0)),
                                                          gtk_named_action_new("window.close")));
    gtk_widget_add_controller(window, keys);
}

// A small window of its own asks, so the program needs no dialog that only newer GTK releases have.
void ask_to_remove(const std::string& question, bool for_source) {
    g.question_for_source = for_source;
    trace("question: " + question);
    g.question = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(g.question), "Pulsa settings");
    gtk_window_set_transient_for(GTK_WINDOW(g.question), GTK_WINDOW(g.window));
    gtk_window_set_modal(GTK_WINDOW(g.question), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(g.question), FALSE);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_margin_top(box, 16);
    gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_box_append(GTK_BOX(box), gtk_label_new(question.c_str()));
    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget* keep = gtk_button_new_with_mnemonic("_Cancel");
    g.question_remove = gtk_button_new_with_mnemonic("_Remove");
    gtk_widget_add_css_class(g.question_remove, "destructive-action");
    gtk_box_append(GTK_BOX(buttons), keep);
    gtk_box_append(GTK_BOX(buttons), g.question_remove);
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(g.question), box);
    // Enter keeps the site: the default button is the one that changes nothing.
    gtk_window_set_default_widget(GTK_WINDOW(g.question), keep);
    g_signal_connect(keep, "clicked", G_CALLBACK(on_question_button), nullptr);
    g_signal_connect(g.question_remove, "clicked", G_CALLBACK(on_question_button), nullptr);
    g_signal_connect(g.question, "close-request", G_CALLBACK(on_question_closed), nullptr);
    close_on_escape(g.question);
    gtk_window_present(GTK_WINDOW(g.question));
}

void on_remove(GtkButton*, gpointer) {
    if (!g.editing) {
        show_status("Choose a site first.");
        return;
    }
    ask_to_remove("Remove " + g.editor->entries()[*g.editing].name + "?", false);
}

void on_remove_source(GtkButton*, gpointer) {
    if (!g.source || *g.source >= g.editor->sources().size()) {
        return;
    }
    ask_to_remove("Remove the source " + g.editor->sources()[*g.source].name + "? Its sites leave Pulsa.", true);
}

void on_close(GtkButton*, gpointer) { gtk_window_close(GTK_WINDOW(g.window)); }

// I apply the login choice immediately and keep any error beside the checkbox.
void sync_startup(GtkCheckButton* button, GtkLabel* error, std::optional<bool> enable = std::nullopt) {
    auto state = pulsa::settings::startup(g.editor->folder(), enable);
    gtk_label_set_text(error, state ? "" : state.error().c_str());
    gtk_widget_set_visible(GTK_WIDGET(error), state ? FALSE : TRUE);
    if (!state && enable) {
        trace("startup: change failed");
        state = pulsa::settings::startup(g.editor->folder());
    }

    // Restoring the previous value also emits "toggled".
    g.filling = true;
    gtk_check_button_set_active(button, state.value_or(false));
    gtk_check_button_set_inconsistent(button, !state);
    gtk_widget_set_sensitive(GTK_WIDGET(button), state.has_value());
    g.filling = false;
    trace(!state ? "startup: unavailable" : *state ? "startup: enabled" : "startup: disabled");
}

void on_startup_toggled(GtkCheckButton* button, gpointer data) {
    if (!g.filling) {
        sync_startup(button, GTK_LABEL(data), gtk_check_button_get_active(button) != FALSE);
    }
}

// --accept SOURCE: whether to take a source's change that waits. It names the sites and fields, never a
// value, and Cancel is the default.
struct AcceptAsk {
    std::filesystem::path folder;
    std::string source;
    GtkWidget* window = nullptr;
};

void on_accept_answer(GtkButton* button, gpointer data) {
    auto* ask = static_cast<AcceptAsk*>(data);
    if (g_object_get_data(G_OBJECT(button), "accept") != nullptr) {
        auto done = pulsa::accept_source(ask->folder, ask->source);
        trace(done ? "accept: taken" : "accept: failed");
    } else {
        trace("accept: declined");
    }
    gtk_window_close(GTK_WINDOW(ask->window));
}

void show_accept(const std::filesystem::path& folder, const std::string& source) {
    auto* ask = new AcceptAsk{folder, source, gtk_application_window_new(g.application)};
    std::string text = "The source " + source + " changed these sites:\n\n";
    auto state = pulsa::source_state(folder, source);
    if (!state || state->held.empty()) {
        text = "No change of the source " + source + " waits to be accepted.";
    } else {
        for (const pulsa::HeldSite& site : state->held) {
            text += site.name + ":";
            for (const std::string& name : site.fields) {
                text += " " + name;
            }
            text += "\n";
        }
        text += "\nAccept the change? Pulsa will knock at the new hosts and sequences.";
    }
    trace("accept: asked for " + source);
    gtk_window_set_title(GTK_WINDOW(ask->window), "Pulsa");
    gtk_window_set_resizable(GTK_WINDOW(ask->window), FALSE);
    GtkWidget* box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 14);
    gtk_widget_set_margin_top(box, 16);
    gtk_widget_set_margin_bottom(box, 16);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_box_append(GTK_BOX(box), gtk_label_new(text.c_str()));
    GtkWidget* buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(buttons, GTK_ALIGN_END);
    GtkWidget* cancel = gtk_button_new_with_mnemonic("_Cancel");
    gtk_box_append(GTK_BOX(buttons), cancel);
    g_signal_connect(cancel, "clicked", G_CALLBACK(on_accept_answer), ask);
    if (state && !state->held.empty()) {
        GtkWidget* accept = gtk_button_new_with_mnemonic("_Accept");
        g_object_set_data(G_OBJECT(accept), "accept", accept);
        gtk_box_append(GTK_BOX(buttons), accept);
        g_signal_connect(accept, "clicked", G_CALLBACK(on_accept_answer), ask);
    }
    gtk_box_append(GTK_BOX(box), buttons);
    gtk_window_set_child(GTK_WINDOW(ask->window), box);
    gtk_window_set_default_widget(GTK_WINDOW(ask->window), cancel);
    g_object_set_data_full(G_OBJECT(ask->window), "ask", ask, [](gpointer p) { delete static_cast<AcceptAsk*>(p); });
    close_on_escape(ask->window);
    gtk_window_present(GTK_WINDOW(ask->window));
}

GtkWidget* field(GtkGrid* grid, int row, const char* label_text, GtkWidget* widget) {
    GtkWidget* label = gtk_label_new_with_mnemonic(label_text);
    gtk_widget_set_halign(label, GTK_ALIGN_END);
    gtk_label_set_mnemonic_widget(GTK_LABEL(label), widget);
    gtk_widget_set_hexpand(widget, TRUE);
    g_object_set(widget, "activates-default", TRUE, nullptr);  // Enter in a field is the default button
    gtk_grid_attach(grid, label, 0, row, 1, 1);
    gtk_grid_attach(grid, widget, 1, row, 1, 1);
    return widget;
}

GtkWidget* button(const char* label, GCallback clicked) {
    GtkWidget* widget = gtk_button_new_with_mnemonic(label);
    g_signal_connect(widget, "clicked", clicked, nullptr);
    return widget;
}

void build_window() {
    g.window = gtk_application_window_new(g.application);
    gtk_window_set_title(GTK_WINDOW(g.window), "Pulsa settings");
    gtk_window_set_resizable(GTK_WINDOW(g.window), FALSE);

    g.list = gtk_list_box_new();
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
    gtk_widget_set_size_request(scroll, 250, 230);
    gtk_widget_set_vexpand(scroll, TRUE);

    GtkWidget* add = button("_Add", G_CALLBACK(on_add));
    g.remove = button("_Remove", G_CALLBACK(on_remove));
    GtkWidget* list_buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(list_buttons), add);
    gtk_box_append(GTK_BOX(list_buttons), g.remove);
    GtkWidget* left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_append(GTK_BOX(left), scroll);
    gtk_box_append(GTK_BOX(left), list_buttons);

    GtkWidget* grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    g.name = field(GTK_GRID(grid), 0, "_Name", gtk_entry_new());
    g.host = field(GTK_GRID(grid), 1, "_Host", gtk_entry_new());
    g.open = field(GTK_GRID(grid), 2, "_Open sequence", gtk_password_entry_new());
    g.close_sequence = field(GTK_GRID(grid), 3, "C_lose sequence", gtk_password_entry_new());
    g.show = gtk_check_button_new_with_mnemonic("Sho_w the sequences");
    gtk_grid_attach(GTK_GRID(grid), g.show, 1, 4, 1, 1);
    for (GtkWidget* secret : {g.open, g.close_sequence}) {
        g_object_bind_property(g.show, "active", gtk_editable_get_delegate(GTK_EDITABLE(secret)), "visibility", G_BINDING_DEFAULT);
    }
    g.probe = field(GTK_GRID(grid), 5, "_Probe port", gtk_entry_new());
    gtk_widget_set_size_request(g.name, 460, -1);

    g.status = gtk_label_new("");
    gtk_label_set_wrap(GTK_LABEL(g.status), TRUE);
    gtk_label_set_xalign(GTK_LABEL(g.status), 0);
    gtk_label_set_max_width_chars(GTK_LABEL(g.status), 70);
    gtk_widget_set_size_request(g.status, -1, 40);
    gtk_widget_set_valign(g.status, GTK_ALIGN_START);
    gtk_widget_set_vexpand(g.status, TRUE);

    GtkWidget* close = button("_Close", G_CALLBACK(on_close));
    g.save = button("_Save", G_CALLBACK(on_save));
    // The button that confirms goes last on this desktop.
    GtkWidget* form_buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(form_buttons, GTK_ALIGN_END);
    gtk_box_append(GTK_BOX(form_buttons), close);
    gtk_box_append(GTK_BOX(form_buttons), g.save);

    GtkWidget* right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_append(GTK_BOX(right), grid);
    gtk_box_append(GTK_BOX(right), g.status);
    gtk_box_append(GTK_BOX(right), form_buttons);

    GtkWidget* sites = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_box_append(GTK_BOX(sites), left);
    gtk_box_append(GTK_BOX(sites), right);

    // Sources from GitHub: a list, and the gh account and the link of the one chosen.
    GtkWidget* heading = gtk_label_new("Sources from GitHub");
    gtk_label_set_xalign(GTK_LABEL(heading), 0);
    gtk_widget_add_css_class(heading, "heading");
    g.sources = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g.sources), GTK_SELECTION_SINGLE);
    g_signal_connect(g.sources, "row-selected", G_CALLBACK(on_source_selected), nullptr);
    GtkWidget* source_scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(source_scroll), g.sources);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(source_scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_has_frame(GTK_SCROLLED_WINDOW(source_scroll), TRUE);
    gtk_widget_set_size_request(source_scroll, 250, 84);
    g.new_source = button("N_ew", G_CALLBACK(on_new_source));
    g.remove_source = button("Remo_ve", G_CALLBACK(on_remove_source));
    GtkWidget* source_buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_box_append(GTK_BOX(source_buttons), g.new_source);
    gtk_box_append(GTK_BOX(source_buttons), g.remove_source);
    GtkWidget* source_left = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_append(GTK_BOX(source_left), source_scroll);
    gtk_box_append(GTK_BOX(source_left), source_buttons);

    GtkWidget* source_grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(source_grid), 8);
    gtk_grid_set_column_spacing(GTK_GRID(source_grid), 8);
    g.account = field(GTK_GRID(source_grid), 0, "Accoun_t", gtk_entry_new());
    g.link = field(GTK_GRID(source_grid), 1, "Lin_k", gtk_entry_new());
    gtk_widget_set_size_request(g.link, 460, -1);
    for (GtkWidget* entry : {g.account, g.link}) {
        g_signal_connect(entry, "activate", G_CALLBACK(on_save_source), nullptr);
    }
    g.source_status = gtk_label_new("");
    gtk_label_set_wrap(GTK_LABEL(g.source_status), TRUE);
    gtk_label_set_selectable(GTK_LABEL(g.source_status), TRUE);  // so a command it suggests can be copied
    gtk_label_set_xalign(GTK_LABEL(g.source_status), 0);
    gtk_label_set_max_width_chars(GTK_LABEL(g.source_status), 70);
    gtk_widget_set_size_request(g.source_status, -1, 50);
    g.save_source = gtk_button_new_with_mnemonic("Save so_urce");
    g_signal_connect(g.save_source, "clicked", G_CALLBACK(on_save_source), nullptr);
    gtk_widget_set_halign(g.save_source, GTK_ALIGN_END);
    GtkWidget* source_right = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_box_append(GTK_BOX(source_right), source_grid);
    gtk_box_append(GTK_BOX(source_right), g.source_status);
    gtk_box_append(GTK_BOX(source_right), g.save_source);
    GtkWidget* source_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    gtk_box_append(GTK_BOX(source_row), source_left);
    gtk_box_append(GTK_BOX(source_row), source_right);

    GtkWidget* startup_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16);
    GtkWidget* startup = gtk_check_button_new_with_mnemonic("Start Pulsa when _I sign in");
    GtkWidget* startup_error = gtk_label_new("");
    gtk_label_set_wrap(GTK_LABEL(startup_error), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(startup_error), 60);
    gtk_widget_add_css_class(startup_error, "error");
    gtk_box_append(GTK_BOX(startup_row), startup);
    gtk_box_append(GTK_BOX(startup_row), startup_error);
    sync_startup(GTK_CHECK_BUTTON(startup), GTK_LABEL(startup_error));
    g_signal_connect(startup, "toggled", G_CALLBACK(on_startup_toggled), startup_error);

    GtkWidget* root = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_set_margin_top(root, 16);
    gtk_widget_set_margin_bottom(root, 16);
    gtk_widget_set_margin_start(root, 16);
    gtk_widget_set_margin_end(root, 16);
    gtk_box_append(GTK_BOX(root), sites);
    gtk_box_append(GTK_BOX(root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(root), heading);
    gtk_box_append(GTK_BOX(root), source_row);
    gtk_box_append(GTK_BOX(root), gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(root), startup_row);
    gtk_window_set_child(GTK_WINDOW(g.window), root);
    gtk_window_set_default_widget(GTK_WINDOW(g.window), g.save);
    close_on_escape(g.window);
}

int on_command_line(GApplication*, GApplicationCommandLine* line, gpointer) {
    int argc = 0;
    gchar** argv = g_application_command_line_get_arguments(line, &argc);
    std::optional<std::filesystem::path> folder;
    std::string accept;
    std::string trace_file;
    bool usage = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--config-dir" && i + 1 < argc) {
            folder = std::filesystem::path{argv[++i]};
        } else if (arg == "--trace" && i + 1 < argc) {
            trace_file = argv[++i];
        } else if (arg == "--accept" && i + 1 < argc) {
            accept = argv[++i];
        } else {
            usage = true;
        }
    }
    g_strfreev(argv);
    if (usage) {
        g_application_command_line_printerr(
            line, "usage: pulsa-settings [--config-dir FOLDER] [--trace FILE] [--accept SOURCE]\n");
        return 2;
    }
    if (g.trace.empty()) {
        g.trace = trace_file;
    }
    if (!folder) {
        auto standard = pulsa::config_folder();
        if (!standard) {
            g_application_command_line_printerr(line, "pulsa-settings: no configuration folder: %s\n", standard.error().c_str());
            return 1;
        }
        folder = *standard;
    }
    if (!accept.empty()) {
        show_accept(*folder, accept);
        return 0;
    }
    if (g.window != nullptr) {
        // A second copy: it hands its command line here and leaves.
        trace("window: asked again");
        gtk_window_present(GTK_WINDOW(g.window));
        return 0;
    }
    g.editor.emplace(*folder);
    build_window();
    const std::optional<std::string> problem = g.editor->load();
    fill_list();
    load_form(std::nullopt);
    fill_sources(std::nullopt);
    load_source(std::nullopt);
    if (problem) {
        show_status("The configuration has an error: " + *problem);
    }
    trace_list();
    trace_sources();
    gtk_window_present(GTK_WINDOW(g.window));
    trace(std::string{"window: shown root="} + (geteuid() == 0 ? "1" : "0"));
    return 0;
}

void on_shutdown(GApplication*, gpointer) { trace("stop: closed"); }

}  // namespace

int main(int argc, char** argv) {
    g.application = gtk_application_new(kApplicationId, G_APPLICATION_HANDLES_COMMAND_LINE);
    g_signal_connect(g.application, "command-line", G_CALLBACK(on_command_line), nullptr);
    g_signal_connect(g.application, "shutdown", G_CALLBACK(on_shutdown), nullptr);
    const int status = g_application_run(G_APPLICATION(g.application), argc, argv);
    g_object_unref(g.application);
    return status;
}
