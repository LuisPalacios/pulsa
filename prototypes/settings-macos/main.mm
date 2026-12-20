// Pulsa settings prototype for macOS, Apple silicon only.
//
// This is a prototype, not product code. It answers one question of the design
// document (section 3.8): can the window that manages sites be a program of its
// own, started from the menu bar item, with a native form and without privileges?
//
// It sends no packet. Its sites are invented. Its file is a throwaway format, one
// site per line with tabs between the fields; it is not the YAML of section 4.3.

#import <AppKit/AppKit.h>

#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

struct Site {
    std::string name;
    std::string host;
    std::string sequence;
    std::string probe;
};

FILE* g_log = nullptr;

// The log names sites and counts steps. It never holds a host, a port or a sequence.
void log_line(std::string_view text) {
    if (g_log == nullptr) return;
    timeval now{};
    gettimeofday(&now, nullptr);
    tm local{};
    localtime_r(&now.tv_sec, &local);
    const std::string line = std::format("{:02}:{:02}:{:02}.{:03} {}\n", local.tm_hour, local.tm_min, local.tm_sec,
                                         static_cast<int>(now.tv_usec / 1000), text);
    fwrite(line.data(), 1, line.size(), g_log);
    fflush(g_log);
}

NSString* ns(std::string_view text) {
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

std::string str(NSString* text) { return text == nil ? std::string{} : std::string(text.UTF8String); }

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

// Writes the whole file beside the old one and then puts it in its place, so a reader never finds half a file.
bool save_sites(const std::string& file, const std::vector<Site>& sites) {
    std::string text = "# Sites of the Pulsa settings prototype: name, host, sequence and probe, with tabs between them.\n"
                       "# A throwaway format with invented sites. It is not the configuration of the product.\n";
    for (const Site& site : sites) text += std::format("{}\t{}\t{}\t{}\n", site.name, site.host, site.sequence, site.probe);

    const std::string temporary = file + ".tmp";
    FILE* out = std::fopen(temporary.c_str(), "w");
    if (out == nullptr) return false;
    const bool written = std::fwrite(text.data(), 1, text.size(), out) == text.size();
    const bool flushed = std::fflush(out) == 0 && fsync(fileno(out)) == 0;
    std::fclose(out);
    if (!written || !flushed || std::rename(temporary.c_str(), file.c_str()) != 0) {
        unlink(temporary.c_str());
        return false;
    }
    return true;
}

int send_command(const char* socket_path, const char* text) {
    const int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    if (fd < 0) return 1;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    strlcpy(address.sun_path, socket_path, sizeof(address.sun_path));
    const ssize_t sent = sendto(fd, text, std::strlen(text), 0, reinterpret_cast<const sockaddr*>(&address), sizeof(address));
    close(fd);
    return sent < 0 ? 2 : 0;
}

}  // namespace

@interface SettingsController : NSObject <NSApplicationDelegate, NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
- (instancetype)initWithSitesFile:(std::string)sitesFile controlPath:(std::string)controlPath activate:(BOOL)activate;
@end

@implementation SettingsController {
    std::vector<Site> _sites;
    std::string _sitesFile;
    std::string _controlPath;
    BOOL _activate;
    NSWindow* _window;
    NSTableView* _table;
    NSTextField* _name;
    NSTextField* _host;
    NSSecureTextField* _sequenceHidden;
    NSTextField* _sequenceShown;
    NSButton* _show;
    NSTextField* _probe;
    NSTextField* _status;
    NSButton* _add;
    NSButton* _remove;
    NSButton* _save;
    NSButton* _close;
    NSAlert* _alert;
    dispatch_source_t _controlSource;
}

- (instancetype)initWithSitesFile:(std::string)sitesFile controlPath:(std::string)controlPath activate:(BOOL)activate {
    self = [super init];
    if (self != nil) {
        _sitesFile = std::move(sitesFile);
        _controlPath = std::move(controlPath);
        _activate = activate;
    }
    return self;
}

// --- application ---------------------------------------------------------------

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    log_line(std::format("start: root={} policy={}", geteuid() == 0 || getuid() == 0 ? 1 : 0,
                         NSApp.activationPolicy == NSApplicationActivationPolicyRegular ? "regular" : "other"));
    [self buildMenu];
    [self buildWindow];

    int ignored = 0;
    _sites = load_sites(_sitesFile, ignored);
    log_line(std::format("file: loaded sites={} ignored_lines={}", _sites.size(), ignored));
    [_table reloadData];

    if (_activate) {
        [_window makeKeyAndOrderFront:nil];
        [NSApp activate];
    } else {
        [_window orderFront:nil];
    }
    log_line(std::format("window: shown activate={} scale={:.1f} appearance={}", _activate ? 1 : 0, _window.backingScaleFactor,
                         str(_window.effectiveAppearance.name)));
    [self startControl];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
    return YES;
}

// LaunchServices runs one copy of a bundle. A second request arrives here, in the copy that runs.
- (BOOL)applicationShouldHandleReopen:(NSApplication*)sender hasVisibleWindows:(BOOL)visible {
    log_line("instance: asked again for the window");
    [_window makeKeyAndOrderFront:nil];
    return NO;
}

- (void)applicationWillTerminate:(NSNotification*)notification {
    if (!_controlPath.empty()) unlink(_controlPath.c_str());
    log_line("stop: closed");
}

// Without an Edit menu a text field has no cut, copy and paste: the keys are the menu's.
- (void)buildMenu {
    NSMenu* bar = [[NSMenu alloc] initWithTitle:@""];

    NSMenu* application = [[NSMenu alloc] initWithTitle:@""];
    [application addItemWithTitle:@"Hide Pulsa settings prototype" action:@selector(hide:) keyEquivalent:@"h"];
    [application addItemWithTitle:@"Quit Pulsa settings prototype" action:@selector(terminate:) keyEquivalent:@"q"];
    [bar addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu = application;

    NSMenu* edit = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    [bar addItemWithTitle:@"Edit" action:nil keyEquivalent:@""].submenu = edit;

    NSMenu* window = [[NSMenu alloc] initWithTitle:@"Window"];
    [window addItemWithTitle:@"Close" action:@selector(performClose:) keyEquivalent:@"w"];
    [window addItemWithTitle:@"Minimize" action:@selector(performMiniaturize:) keyEquivalent:@"m"];
    [bar addItemWithTitle:@"Window" action:nil keyEquivalent:@""].submenu = window;

    NSApp.mainMenu = bar;
    NSApp.windowsMenu = window;
}

// --- the window: a list and a form, laid out by the system ------------------------

- (NSTextField*)fieldNamed:(NSString*)identifier label:(NSString*)label hidden:(BOOL)hidden {
    NSTextField* field = hidden ? [[NSSecureTextField alloc] initWithFrame:NSZeroRect] : [[NSTextField alloc] initWithFrame:NSZeroRect];
    field.identifier = identifier;
    [field setAccessibilityLabel:label];
    return field;
}

- (NSButton*)buttonNamed:(NSString*)identifier title:(NSString*)title action:(SEL)action {
    NSButton* button = [NSButton buttonWithTitle:title target:self action:action];
    button.identifier = identifier;
    return button;
}

- (void)buildWindow {
    _table = [[NSTableView alloc] initWithFrame:NSZeroRect];
    _table.identifier = @"list";
    [_table addTableColumn:[[NSTableColumn alloc] initWithIdentifier:@"name"]];
    _table.headerView = nil;
    _table.allowsMultipleSelection = NO;
    _table.dataSource = self;
    _table.delegate = self;
    [_table setAccessibilityLabel:@"Sites"];
    NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    scroll.documentView = _table;
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;

    _name = [self fieldNamed:@"name" label:@"Name" hidden:NO];
    _host = [self fieldNamed:@"host" label:@"Host" hidden:NO];
    _sequenceHidden = static_cast<NSSecureTextField*>([self fieldNamed:@"sequence" label:@"Sequence" hidden:YES]);
    _sequenceShown = [self fieldNamed:@"sequence" label:@"Sequence" hidden:NO];
    _sequenceShown.hidden = YES;
    _probe = [self fieldNamed:@"probe" label:@"Probe" hidden:NO];
    _show = [NSButton checkboxWithTitle:@"Show the sequence" target:self action:@selector(toggleShow:)];
    _show.identifier = @"show";

    // The hidden and the shown sequence are two fields in one place; one of them is hidden at a time.
    NSView* sequence = [[NSView alloc] initWithFrame:NSZeroRect];
    for (NSTextField* field in @[ _sequenceHidden, _sequenceShown ]) {
        field.translatesAutoresizingMaskIntoConstraints = NO;
        [sequence addSubview:field];
        [NSLayoutConstraint activateConstraints:@[
            [field.leadingAnchor constraintEqualToAnchor:sequence.leadingAnchor],
            [field.trailingAnchor constraintEqualToAnchor:sequence.trailingAnchor],
            [field.topAnchor constraintEqualToAnchor:sequence.topAnchor],
            [field.bottomAnchor constraintEqualToAnchor:sequence.bottomAnchor],
        ]];
    }

    NSGridView* grid = [NSGridView gridViewWithViews:@[
        @[ [NSTextField labelWithString:@"Name"], _name ],
        @[ [NSTextField labelWithString:@"Host"], _host ],
        @[ [NSTextField labelWithString:@"Sequence"], sequence ],
        @[ NSGridCell.emptyContentView, _show ],
        @[ [NSTextField labelWithString:@"Probe"], _probe ],
    ]];
    grid.rowSpacing = 8;
    grid.columnSpacing = 8;
    grid.rowAlignment = NSGridRowAlignmentNone;
    grid.yPlacement = NSGridCellPlacementCenter;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    [grid columnAtIndex:1].xPlacement = NSGridCellPlacementFill;
    [grid columnAtIndex:1].width = 280;
    [grid cellForView:_show].xPlacement = NSGridCellPlacementLeading;

    _status = [NSTextField wrappingLabelWithString:@""];
    _status.identifier = @"status";
    _status.selectable = NO;
    [_status setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical];

    _add = [self buttonNamed:@"add" title:@"Add" action:@selector(addSite:)];
    _remove = [self buttonNamed:@"remove" title:@"Remove" action:@selector(removeSite:)];
    _save = [self buttonNamed:@"save" title:@"Save" action:@selector(saveSite:)];
    _save.keyEquivalent = @"\r";
    _close = [self buttonNamed:@"close" title:@"Close" action:@selector(closeWindow:)];
    _close.keyEquivalent = @"\033";

    NSStackView* listButtons = [NSStackView stackViewWithViews:@[ _add, _remove ]];
    NSView* gap = [[NSView alloc] initWithFrame:NSZeroRect];
    [gap setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    // The default button goes last on this system.
    NSStackView* formButtons = [NSStackView stackViewWithViews:@[ gap, _close, _save ]];

    NSStackView* left = [NSStackView stackViewWithViews:@[ scroll, listButtons ]];
    left.orientation = NSUserInterfaceLayoutOrientationVertical;
    left.alignment = NSLayoutAttributeLeading;
    left.distribution = NSStackViewDistributionFill;
    NSStackView* right = [NSStackView stackViewWithViews:@[ grid, _status, formButtons ]];
    right.orientation = NSUserInterfaceLayoutOrientationVertical;
    right.alignment = NSLayoutAttributeLeading;
    right.distribution = NSStackViewDistributionFill;
    right.spacing = 12;
    NSStackView* root = [NSStackView stackViewWithViews:@[ left, right ]];
    root.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    root.alignment = NSLayoutAttributeTop;
    root.spacing = 16;
    root.edgeInsets = NSEdgeInsetsMake(16, 16, 16, 16);

    [NSLayoutConstraint activateConstraints:@[
        [scroll.widthAnchor constraintEqualToConstant:170],
        [scroll.heightAnchor constraintGreaterThanOrEqualToConstant:190],
        [left.heightAnchor constraintEqualToAnchor:right.heightAnchor],
        [_status.widthAnchor constraintEqualToAnchor:grid.widthAnchor],
        [_status.heightAnchor constraintGreaterThanOrEqualToConstant:34],
        [formButtons.widthAnchor constraintEqualToAnchor:grid.widthAnchor],
    ]];

    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 560, 300)
                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    _window.title = @"Pulsa settings prototype";
    _window.releasedWhenClosed = NO;
    _window.delegate = self;
    _window.contentView = root;
    [_window setContentSize:root.fittingSize];
    _window.initialFirstResponder = _table;
    [_window recalculateKeyViewLoop];
    [_window center];
    const NSSize size = _window.contentView.frame.size;
    log_line(std::format("window: built content={:.0f}x{:.0f}", size.width, size.height));
}

- (NSTextField*)sequenceField {
    return _show.state == NSControlStateValueOn ? _sequenceShown : _sequenceHidden;
}

- (void)showStatus:(std::string_view)text {
    _status.stringValue = ns(text);
    if (text.empty()) return;
    // A screen reader says the message; it does not have to be found.
    NSAccessibilityPostNotificationWithUserInfo(
        _window, NSAccessibilityAnnouncementRequestedNotification,
        @{NSAccessibilityAnnouncementKey : ns(text), NSAccessibilityPriorityKey : @(NSAccessibilityPriorityHigh)});
}

- (void)fillForm:(const Site&)site {
    _name.stringValue = ns(site.name);
    _host.stringValue = ns(site.host);
    [self sequenceField].stringValue = ns(site.sequence);
    _probe.stringValue = ns(site.probe);
}

// --- the list ----------------------------------------------------------------------

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView {
    return static_cast<NSInteger>(_sites.size());
}

- (NSView*)tableView:(NSTableView*)tableView viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    NSTableCellView* cell = [tableView makeViewWithIdentifier:@"site" owner:self];
    if (cell == nil) {
        cell = [[NSTableCellView alloc] initWithFrame:NSZeroRect];
        cell.identifier = @"site";
        NSTextField* text = [NSTextField labelWithString:@""];
        text.translatesAutoresizingMaskIntoConstraints = NO;
        [cell addSubview:text];
        cell.textField = text;
        [NSLayoutConstraint activateConstraints:@[
            [text.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:2],
            [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-2],
            [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
        ]];
    }
    cell.textField.stringValue = ns(_sites[static_cast<size_t>(row)].name);
    return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification*)notification {
    const NSInteger row = _table.selectedRow;
    if (row < 0) return;
    [self fillForm:_sites[static_cast<size_t>(row)]];
    [self showStatus:""];
}

// --- what the buttons do -------------------------------------------------------------

- (void)toggleShow:(id)sender {
    const BOOL show = _show.state == NSControlStateValueOn;
    NSTextField* from = show ? _sequenceHidden : _sequenceShown;
    NSTextField* to = show ? _sequenceShown : _sequenceHidden;
    const BOOL focused = from.currentEditor != nil;
    to.stringValue = from.stringValue;
    from.hidden = YES;
    to.hidden = NO;
    if (focused) [_window makeFirstResponder:to];
    log_line(std::format("form: sequence {}", show ? "shown" : "hidden"));
}

- (void)addSite:(id)sender {
    [_table deselectAll:nil];
    [self fillForm:Site{}];
    [self showStatus:"New site: fill it in and save."];
    [_window makeFirstResponder:_name];
}

- (void)saveSite:(id)sender {
    const NSInteger row = _table.selectedRow;
    const size_t place = row < 0 ? _sites.size() : static_cast<size_t>(row);
    Site site{str(_name.stringValue), str(_host.stringValue), str([self sequenceField].stringValue), str(_probe.stringValue)};
    int steps = 0;
    const Fault fault = check_site(site, _sites, place, steps);
    if (fault.field != nullptr) {
        log_line(std::format("form: rejected field={}", fault.field));
        [self showStatus:fault.message];
        return;
    }
    const bool fresh = place == _sites.size();
    std::vector<Site> next = _sites;
    if (fresh) {
        next.push_back(site);
    } else {
        next[place] = site;
    }
    if (!save_sites(_sitesFile, next)) {
        log_line("file: save failed");
        [self showStatus:"The file could not be written. Nothing changed."];
        return;
    }
    _sites = std::move(next);
    log_line(std::format("site: saved name={} steps={} probe={} new={}", site.name, steps, !site.probe.empty(), fresh));
    log_line(std::format("file: saved sites={} replaced=1", _sites.size()));
    [_table reloadData];
    [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:place] byExtendingSelection:NO];
    [self fillForm:site];
    [self showStatus:"Saved."];
}

- (void)removeSite:(id)sender {
    const NSInteger row = _table.selectedRow;
    if (row < 0) {
        [self showStatus:"Choose a site first."];
        return;
    }
    const std::string name = _sites[static_cast<size_t>(row)].name;
    _alert = [[NSAlert alloc] init];
    _alert.alertStyle = NSAlertStyleWarning;
    _alert.messageText = ns(std::format("Remove {}?", name));
    _alert.informativeText = @"The site leaves the file.";
    // Return keeps the site: the first button is the default one.
    [_alert addButtonWithTitle:@"Cancel"];
    [_alert addButtonWithTitle:@"Remove"].hasDestructiveAction = YES;
    [_alert beginSheetModalForWindow:_window
                   completionHandler:^(NSModalResponse response) {
                       self->_alert = nil;
                       [self removeAnswered:response == NSAlertSecondButtonReturn name:name];
                   }];
}

- (void)removeAnswered:(BOOL)yes name:(std::string)name {
    log_line(std::format("site: remove asked name={} answer={}", name, yes ? "yes" : "no"));
    if (!yes) return;
    std::vector<Site> next = _sites;
    std::erase_if(next, [&name](const Site& site) { return site.name == name; });
    if (!save_sites(_sitesFile, next)) {
        log_line("file: save failed");
        [self showStatus:"The file could not be written. Nothing changed."];
        return;
    }
    _sites = std::move(next);
    log_line(std::format("file: saved sites={} replaced=1", _sites.size()));
    [_table reloadData];
    [_table deselectAll:nil];
    [self fillForm:Site{}];
    [self showStatus:"Removed."];
}

- (void)closeWindow:(id)sender {
    [_window performClose:nil];
}

// --- commands from a second instance, for scripted checks -------------------------------
//
// Working a form from another process needs the accessibility permission, which a person
// grants by hand. The commands below do what the click or the key would do, from inside.

- (void)startControl {
    if (_controlPath.empty()) return;
    const int fd = socket(AF_UNIX, SOCK_DGRAM, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    strlcpy(address.sun_path, _controlPath.c_str(), sizeof(address.sun_path));
    unlink(_controlPath.c_str());
    if (fd < 0 || bind(fd, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0) {
        log_line("control: could not bind");
        return;
    }
    _controlSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, static_cast<uintptr_t>(fd), 0,
                                            dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
    dispatch_source_set_event_handler(_controlSource, ^{
        char buffer[512];
        const ssize_t size = recv(fd, buffer, sizeof(buffer), 0);
        if (size <= 0) return;
        NSString* text = [[NSString alloc] initWithBytes:buffer length:static_cast<NSUInteger>(size) encoding:NSUTF8StringEncoding];
        [self performSelectorOnMainThread:@selector(runCommand:) withObject:text waitUntilDone:NO modes:@[ NSRunLoopCommonModes ]];
    });
    dispatch_resume(_controlSource);
    log_line("control: listening");
}

- (NSButton*)buttonCalled:(std::string_view)name {
    if (name == "add") return _add;
    if (name == "remove") return _remove;
    if (name == "save") return _save;
    if (name == "close") return _close;
    if (name == "show") return _show;
    return nil;
}

- (NSTextField*)fieldCalled:(std::string_view)name {
    if (name == "name") return _name;
    if (name == "host") return _host;
    if (name == "sequence") return [self sequenceField];
    if (name == "probe") return _probe;
    return nil;
}

// The key goes to the window as a key equivalent: it reaches the button that owns it.
- (void)pressKey:(std::string_view)name {
    const bool enter = name == "return";
    NSString* characters = enter ? @"\r" : @"\033";
    NSEvent* event = [NSEvent keyEventWithType:NSEventTypeKeyDown
                                      location:NSZeroPoint
                                 modifierFlags:0
                                     timestamp:NSProcessInfo.processInfo.systemUptime
                                  windowNumber:_window.windowNumber
                                       context:nil
                                    characters:characters
                   charactersIgnoringModifiers:characters
                                     isARepeat:NO
                                       keyCode:enter ? 36 : 53];
    const BOOL taken = [_window performKeyEquivalent:event];
    log_line(std::format("key: {} taken={}", name, taken ? 1 : 0));
}

// The state of the form, for a script to read. It goes to a file of its own, never to the log.
- (void)dumpTo:(const std::string&)path {
    std::string names;
    for (const Site& site : _sites) names += (names.empty() ? "" : ",") + site.name;
    std::string loop;
    NSView* view = _table;
    for (int i = 0; i < 16 && view != nil; ++i) {
        const std::string name = view.identifier != nil ? str(view.identifier) : std::string("?");
        loop += (loop.empty() ? "" : ",") + name;
        view = view.nextValidKeyView;
        if (view == _table) break;
    }
    const NSInteger row = _table.selectedRow;
    std::string text;
    text += std::format("list={}\n", names);
    text += std::format("selected={}\n", row < 0 ? std::string{} : _sites[static_cast<size_t>(row)].name);
    text += std::format("name={}\n", str(_name.stringValue));
    text += std::format("host={}\n", str(_host.stringValue));
    text += std::format("sequence_field={}\n", _sequenceHidden.hidden ? "shown" : "hidden");
    text += std::format("sequence={}\n", str([self sequenceField].stringValue));
    text += std::format("probe={}\n", str(_probe.stringValue));
    text += std::format("status={}\n", str(_status.stringValue));
    text += std::format("key_loop={}\n", loop);
    text += std::format("keyboard_navigation={}\n", NSApp.fullKeyboardAccessEnabled ? 1 : 0);
    text += std::format("visible={}\n", _window.visible ? 1 : 0);
    text += std::format("active={}\n", NSApp.active ? 1 : 0);
    text += std::format("question={}\n", _alert != nil ? str(_alert.messageText) : std::string{});
    text += std::format("appearance={}\n", str(_window.effectiveAppearance.name));
    const std::string temporary = path + ".tmp";
    std::ofstream(temporary) << text;
    std::rename(temporary.c_str(), path.c_str());
}

// Asks the window's own views to draw themselves into a picture. Nothing is copied from the screen.
- (void)pictureTo:(const std::string&)path {
    NSView* frame = _window.contentView.superview != nil ? _window.contentView.superview : _window.contentView;
    [frame layoutSubtreeIfNeeded];
    NSBitmapImageRep* bitmap = [frame bitmapImageRepForCachingDisplayInRect:frame.bounds];
    [frame cacheDisplayInRect:frame.bounds toBitmapImageRep:bitmap];
    NSData* png = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    const BOOL written = [png writeToFile:ns(path) atomically:YES];
    log_line(std::format("picture: written={}", written ? 1 : 0));
}

- (void)runCommand:(NSString*)command {
    const std::string text = str(command);
    const size_t space = text.find(' ');
    const std::string verb = text.substr(0, space);
    const std::string argument = space == std::string::npos ? std::string{} : text.substr(space + 1);
    // A "set" carries what a person would type, so the log keeps its field and drops the rest.
    log_line(std::format("command: {}", verb == "set" ? "set " + argument.substr(0, argument.find(' ')) : text.substr(0, text.find('/'))));
    if (verb == "select") {
        const auto found = std::ranges::find_if(_sites, [&argument](const Site& site) { return site.name == argument; });
        if (found == _sites.end()) return;
        [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:static_cast<NSUInteger>(found - _sites.begin())] byExtendingSelection:NO];
    } else if (verb == "set") {
        const size_t split = argument.find(' ');
        const std::string value = split == std::string::npos ? std::string{} : argument.substr(split + 1);
        [self fieldCalled:argument.substr(0, split)].stringValue = ns(value);
    } else if (verb == "click") {
        [[self buttonCalled:argument] performClick:nil];
    } else if (verb == "answer") {
        // The first button of the question keeps the site, the second removes it.
        [_alert.buttons[argument == "yes" ? 1 : 0] performClick:nil];
    } else if (verb == "key") {
        [self pressKey:argument];
    } else if (verb == "dump") {
        [self dumpTo:argument];
    } else if (verb == "picture") {
        [self pictureTo:argument];
    } else if (verb == "appearance") {
        NSApp.appearance = argument == "system" ? nil : [NSAppearance appearanceNamed:argument == "dark" ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
    } else if (verb == "quit") {
        [NSApp terminate:nil];
    }
}

@end

int main(int argc, char** argv) {
    std::string logPath;
    std::string controlPath;
    std::string sitesFile;
    BOOL activate = YES;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option = argv[i];
        if (option == "--send" && i + 2 < argc) return send_command(argv[i + 1], argv[i + 2]);
        if (option == "--log" && i + 1 < argc) logPath = argv[++i];
        if (option == "--control" && i + 1 < argc) controlPath = argv[++i];
        if (option == "--sites-file" && i + 1 < argc) sitesFile = argv[++i];
        if (option == "--no-activate") activate = NO;
    }
    if (!logPath.empty()) g_log = std::fopen(logPath.c_str(), "a");

    @autoreleasepool {
        // Without a file named, the sites live beside the bundle.
        if (sitesFile.empty()) sitesFile = str([NSBundle.mainBundle.bundlePath.stringByDeletingLastPathComponent stringByAppendingPathComponent:@"sites.txt"]);
        NSApplication* application = [NSApplication sharedApplication];
        SettingsController* controller = [[SettingsController alloc] initWithSitesFile:sitesFile controlPath:controlPath activate:activate];
        application.delegate = controller;
        // A regular application: it has a Dock icon and a menu bar while its window is open.
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];
        [application run];
    }
    return 0;
}
