// pulsa-settings on macOS: a thin AppKit form over the settings editor (design, section 3.8).
//
// - A regular application, with a Dock icon and a menu bar while its window is open, unlike the tray.
//   The Edit menu is built by hand, because a text field takes cut, copy and paste from it.
// - The system lays the form out from a grid and stacks, with no coordinate.
// - The sequences are secure fields until "Show the sequences" swaps in plain ones.
// - LaunchServices runs one copy of the bundle; asked again, it hands the request to this one.
// - The window opens where it was last closed: AppKit keeps its frame in the program's defaults.
// - --trace FILE writes the list, the status line and the window's state, for scripted checks. It never
//   holds a value of the form: the list holds names, and a status line names a field and never repeats it.
#import <AppKit/AppKit.h>

#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "pulsa/paths.hpp"
#include "pulsa/settings.hpp"
#include "pulsa/startup.hpp"

namespace {

using pulsa::settings::Field;
using pulsa::settings::Form;

NSString* ns(std::string_view text) {
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

std::string str(NSString* text) { return text == nil ? std::string{} : std::string{text.UTF8String}; }

}  // namespace

@interface PulsaSettings : NSObject <NSApplicationDelegate, NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
- (instancetype)initWithFolder:(std::filesystem::path)folder trace:(std::string)trace;
@end

@implementation PulsaSettings {
    std::optional<pulsa::settings::Editor> _editor;
    std::string _trace;
    std::optional<std::size_t> _editing;
    NSWindow* _window;
    NSTableView* _table;
    NSTextField* _name;
    NSTextField* _host;
    NSSecureTextField* _openHidden;
    NSTextField* _openShown;
    NSSecureTextField* _closeHidden;
    NSTextField* _closeShown;
    NSButton* _show;
    NSTextField* _probe;
    NSTextField* _status;
    NSButton* _add;
    NSButton* _remove;
    NSButton* _save;
    NSButton* _close;
    NSTextField* _account;
    NSTextField* _link;
    NSTableView* _sourceTable;
    NSTextField* _sourceStatus;
    NSButton* _newSource;
    NSButton* _removeSource;
    NSButton* _saveSource;
    NSButton* _startup;
    NSTextField* _startupMessage;
    std::optional<std::size_t> _source;  // the source in its fields; none for a new one
    BOOL _checking;                       // a source is being checked through gh
    BOOL _filling;
}

- (instancetype)initWithFolder:(std::filesystem::path)folder trace:(std::string)trace {
    self = [super init];
    if (self != nil) {
        _editor.emplace(std::move(folder));
        _trace = std::move(trace);
    }
    return self;
}

- (void)trace:(std::string_view)line {
    if (_trace.empty()) {
        return;
    }
    if (FILE* out = std::fopen(_trace.c_str(), "a")) {
        std::fprintf(out, "%.*s\n", static_cast<int>(line.size()), line.data());
        std::fclose(out);
    }
}

- (void)traceList {
    std::string line = "list:";
    for (const pulsa::settings::Entry& entry : _editor->entries()) {
        line += (line.size() == 5 ? " " : ", ") + pulsa::settings::entry_label(entry);
    }
    [self trace:line];
}

// --- application ---------------------------------------------------------------------

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    [self buildMenu];
    [self buildWindow];
    const std::optional<std::string> problem = _editor->load();
    [_table reloadData];
    [self loadForm:std::nullopt];
    [_sourceTable reloadData];
    [self loadSource:std::nullopt];
    if (problem) {
        [self showStatus:"The configuration has an error: " + *problem];
    }
    [self traceList];
    [_window makeKeyAndOrderFront:nil];
    [NSApp activate];
    [self trace:std::string{"window: shown policy="} +
                (NSApp.activationPolicy == NSApplicationActivationPolicyRegular ? "regular" : "other") +
                " root=" + (geteuid() == 0 ? "1" : "0") + " frame=" + [self rect:_window.frame] +
                " screen=" + [self rect:_window.screen.frame]];
}

// A rectangle as x,y,width,height in whole points, for the trace.
- (std::string)rect:(NSRect)rect {
    char text[96];
    std::snprintf(text, sizeof(text), "%.0f,%.0f,%.0f,%.0f", rect.origin.x, rect.origin.y, rect.size.width, rect.size.height);
    return text;
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)sender {
    return YES;
}

// LaunchServices runs one copy of a bundle. A second request arrives here, in the copy that runs.
- (BOOL)applicationShouldHandleReopen:(NSApplication*)sender hasVisibleWindows:(BOOL)visible {
    [self trace:"window: asked again"];
    [self updateStartup:std::nullopt];
    [_window makeKeyAndOrderFront:nil];
    return NO;
}

- (void)applicationWillTerminate:(NSNotification*)notification {
    [self trace:"stop: closed"];
}

// Without an Edit menu a text field has no cut, copy and paste: the keys are the menu's.
- (void)buildMenu {
    NSMenu* bar = [[NSMenu alloc] initWithTitle:@""];

    NSMenu* application = [[NSMenu alloc] initWithTitle:@""];
    [application addItemWithTitle:@"Hide Pulsa settings" action:@selector(hide:) keyEquivalent:@"h"];
    [application addItemWithTitle:@"Quit Pulsa settings" action:@selector(terminate:) keyEquivalent:@"q"];
    [bar addItemWithTitle:@"" action:nil keyEquivalent:@""].submenu = application;

    NSMenu* edit = [[NSMenu alloc] initWithTitle:@"Edit"];
    [edit addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    [edit addItem:[NSMenuItem separatorItem]];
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

// --- the window: a list and a form, laid out by the system ------------------------------

- (NSTextField*)field:(NSString*)label secure:(BOOL)secure {
    NSTextField* field = secure ? [[NSSecureTextField alloc] initWithFrame:NSZeroRect] : [[NSTextField alloc] initWithFrame:NSZeroRect];
    [field setAccessibilityLabel:label];
    // One line that scrolls sideways, however long the text: a link must not wrap over the form.
    field.usesSingleLineMode = YES;
    field.cell.wraps = NO;
    field.cell.scrollable = YES;
    field.lineBreakMode = NSLineBreakByClipping;
    return field;
}

// A hidden and a shown field in one place; one of them is visible at a time.
- (NSView*)pairOf:(NSTextField*)hidden and:(NSTextField*)shown {
    NSView* place = [[NSView alloc] initWithFrame:NSZeroRect];
    shown.hidden = YES;
    for (NSTextField* field in @[ hidden, shown ]) {
        field.translatesAutoresizingMaskIntoConstraints = NO;
        [place addSubview:field];
        [NSLayoutConstraint activateConstraints:@[
            [field.leadingAnchor constraintEqualToAnchor:place.leadingAnchor],
            [field.trailingAnchor constraintEqualToAnchor:place.trailingAnchor],
            [field.topAnchor constraintEqualToAnchor:place.topAnchor],
            [field.bottomAnchor constraintEqualToAnchor:place.bottomAnchor],
        ]];
    }
    return place;
}

- (void)buildWindow {
    _table = [[NSTableView alloc] initWithFrame:NSZeroRect];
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

    _name = [self field:@"Name" secure:NO];
    _host = [self field:@"Host" secure:NO];
    _openHidden = static_cast<NSSecureTextField*>([self field:@"Open sequence" secure:YES]);
    _openShown = [self field:@"Open sequence" secure:NO];
    _closeHidden = static_cast<NSSecureTextField*>([self field:@"Close sequence" secure:YES]);
    _closeShown = [self field:@"Close sequence" secure:NO];
    _probe = [self field:@"Probe port" secure:NO];
    _show = [NSButton checkboxWithTitle:@"Show the sequences" target:self action:@selector(toggleShow:)];

    NSGridView* grid = [NSGridView gridViewWithViews:@[
        @[ [NSTextField labelWithString:@"Name"], _name ],
        @[ [NSTextField labelWithString:@"Host"], _host ],
        @[ [NSTextField labelWithString:@"Open sequence"], [self pairOf:_openHidden and:_openShown] ],
        @[ [NSTextField labelWithString:@"Close sequence"], [self pairOf:_closeHidden and:_closeShown] ],
        @[ NSGridCell.emptyContentView, _show ],
        @[ [NSTextField labelWithString:@"Probe port"], _probe ],
    ]];
    grid.rowSpacing = 8;
    grid.columnSpacing = 8;
    grid.rowAlignment = NSGridRowAlignmentNone;
    grid.yPlacement = NSGridCellPlacementCenter;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    [grid columnAtIndex:1].xPlacement = NSGridCellPlacementFill;
    [grid columnAtIndex:1].width = 460;
    [grid cellForView:_show].xPlacement = NSGridCellPlacementLeading;

    _status = [NSTextField wrappingLabelWithString:@""];
    _status.selectable = NO;
    [_status setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationVertical];

    _add = [NSButton buttonWithTitle:@"Add" target:self action:@selector(addSite:)];
    _remove = [NSButton buttonWithTitle:@"Remove" target:self action:@selector(removeSite:)];
    _save = [NSButton buttonWithTitle:@"Save" target:self action:@selector(saveSite:)];
    _save.keyEquivalent = @"\r";
    _close = [NSButton buttonWithTitle:@"Close" target:self action:@selector(closeWindow:)];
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
    NSStackView* sites = [NSStackView stackViewWithViews:@[ left, right ]];
    sites.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    sites.alignment = NSLayoutAttributeTop;
    sites.spacing = 16;

    // Sources from GitHub: a list, and the gh account and the link of the one chosen.
    NSBox* line = [[NSBox alloc] initWithFrame:NSZeroRect];
    line.boxType = NSBoxSeparator;
    NSTextField* heading = [NSTextField labelWithString:@"Sources from GitHub"];
    heading.font = [NSFont boldSystemFontOfSize:NSFont.systemFontSize];
    _sourceTable = [[NSTableView alloc] initWithFrame:NSZeroRect];
    [_sourceTable addTableColumn:[[NSTableColumn alloc] initWithIdentifier:@"source"]];
    _sourceTable.headerView = nil;
    _sourceTable.allowsMultipleSelection = NO;
    _sourceTable.dataSource = self;
    _sourceTable.delegate = self;
    [_sourceTable setAccessibilityLabel:@"Sources"];
    NSScrollView* sourceScroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    sourceScroll.documentView = _sourceTable;
    sourceScroll.hasVerticalScroller = YES;
    sourceScroll.borderType = NSBezelBorder;
    _newSource = [NSButton buttonWithTitle:@"New" target:self action:@selector(newSource:)];
    _removeSource = [NSButton buttonWithTitle:@"Remove" target:self action:@selector(removeSource:)];
    NSStackView* sourceLeft = [NSStackView stackViewWithViews:@[
        sourceScroll, [NSStackView stackViewWithViews:@[ _newSource, _removeSource ]]
    ]];
    sourceLeft.orientation = NSUserInterfaceLayoutOrientationVertical;
    sourceLeft.alignment = NSLayoutAttributeLeading;

    _account = [self field:@"Account" secure:NO];
    _link = [self field:@"Link" secure:NO];
    NSGridView* sourceGrid = [NSGridView gridViewWithViews:@[
        @[ [NSTextField labelWithString:@"Account"], _account ],
        @[ [NSTextField labelWithString:@"Link"], _link ],
    ]];
    sourceGrid.rowSpacing = 8;
    sourceGrid.columnSpacing = 8;
    [sourceGrid columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    [sourceGrid columnAtIndex:1].xPlacement = NSGridCellPlacementFill;
    [sourceGrid columnAtIndex:1].width = 460;
    _sourceStatus = [NSTextField wrappingLabelWithString:@""];
    _sourceStatus.selectable = YES;  // so a command it suggests can be copied
    _saveSource = [NSButton buttonWithTitle:@"Save source" target:self action:@selector(saveSource:)];
    NSView* sourceGap = [[NSView alloc] initWithFrame:NSZeroRect];
    [sourceGap setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* sourceButtons = [NSStackView stackViewWithViews:@[ sourceGap, _saveSource ]];
    NSStackView* sourceRight = [NSStackView stackViewWithViews:@[ sourceGrid, _sourceStatus, sourceButtons ]];
    sourceRight.orientation = NSUserInterfaceLayoutOrientationVertical;
    sourceRight.alignment = NSLayoutAttributeLeading;
    sourceRight.spacing = 12;
    NSStackView* sourceRow = [NSStackView stackViewWithViews:@[ sourceLeft, sourceRight ]];
    sourceRow.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    sourceRow.alignment = NSLayoutAttributeTop;
    sourceRow.spacing = 16;

    NSBox* startupLine = [[NSBox alloc] initWithFrame:NSZeroRect];
    startupLine.boxType = NSBoxSeparator;
    _startup = [NSButton checkboxWithTitle:@"Start Pulsa when I sign in" target:self action:@selector(toggleStartup:)];
    _startupMessage = [NSTextField labelWithString:@""];
    _startupMessage.textColor = NSColor.secondaryLabelColor;
    _startupMessage.lineBreakMode = NSLineBreakByTruncatingTail;
    [_startupMessage setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    [_startupMessage setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                             forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* startupRow = [NSStackView stackViewWithViews:@[ _startup, _startupMessage ]];
    startupRow.alignment = NSLayoutAttributeFirstBaseline;
    startupRow.spacing = 16;
    [self updateStartup:std::nullopt];

    NSStackView* root = [NSStackView stackViewWithViews:@[ sites, line, heading, sourceRow, startupLine, startupRow ]];
    root.orientation = NSUserInterfaceLayoutOrientationVertical;
    root.alignment = NSLayoutAttributeLeading;
    root.spacing = 12;
    root.edgeInsets = NSEdgeInsetsMake(16, 16, 16, 16);

    [NSLayoutConstraint activateConstraints:@[
        [scroll.widthAnchor constraintEqualToConstant:250],
        [scroll.heightAnchor constraintGreaterThanOrEqualToConstant:220],
        [left.heightAnchor constraintEqualToAnchor:right.heightAnchor],
        [_status.widthAnchor constraintEqualToAnchor:grid.widthAnchor],
        [_status.heightAnchor constraintGreaterThanOrEqualToConstant:34],
        [formButtons.widthAnchor constraintEqualToAnchor:grid.widthAnchor],
        [line.widthAnchor constraintEqualToAnchor:sites.widthAnchor],
        [sourceScroll.widthAnchor constraintEqualToConstant:250],
        [sourceScroll.heightAnchor constraintEqualToConstant:84],
        [_sourceStatus.widthAnchor constraintEqualToAnchor:sourceGrid.widthAnchor],
        [_sourceStatus.heightAnchor constraintGreaterThanOrEqualToConstant:50],
        [sourceButtons.widthAnchor constraintEqualToAnchor:sourceGrid.widthAnchor],
        [startupLine.widthAnchor constraintEqualToAnchor:sites.widthAnchor],
        [startupRow.widthAnchor constraintEqualToAnchor:sites.widthAnchor],
    ]];

    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 600, 320)
                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    _window.title = @"Pulsa settings";
    _window.releasedWhenClosed = NO;
    _window.delegate = self;
    _window.contentView = root;
    [_window setContentSize:root.fittingSize];
    _window.initialFirstResponder = _table;
    [_window recalculateKeyViewLoop];
    // The window opens where it was last closed. AppKit keeps the frame in the program's defaults
    // and saves it on each move; the size always comes from the form.
    [_window center];
    [_window setFrameUsingName:@"Pulsa settings"];
    [_window setContentSize:root.fittingSize];
    [_window setFrameAutosaveName:@"Pulsa settings"];
}

- (BOOL)showing {
    return _show.state == NSControlStateValueOn;
}

- (NSTextField*)openField {
    return [self showing] ? _openShown : _openHidden;
}

- (NSTextField*)closeField {
    return [self showing] ? _closeShown : _closeHidden;
}

- (NSTextField*)fieldFor:(Field)field {
    switch (field) {
        case Field::name: return _name;
        case Field::host: return _host;
        case Field::open: return [self openField];
        case Field::close: return [self closeField];
        case Field::probe: return _probe;
        case Field::none: break;
    }
    return _name;
}

- (void)showStatus:(std::string_view)text {
    _status.stringValue = ns(text);
    [self trace:std::string{"status: "} + std::string{text}];
    if (text.empty()) {
        return;
    }
    // A screen reader says the message; it does not have to be found.
    NSAccessibilityPostNotificationWithUserInfo(
        _window, NSAccessibilityAnnouncementRequestedNotification,
        @{NSAccessibilityAnnouncementKey : ns(text), NSAccessibilityPriorityKey : @(NSAccessibilityPriorityHigh)});
}

// Puts a site in the form, or empties it for a new one. The sequences are hidden again.
- (void)loadForm:(std::optional<std::size_t>)index {
    _editing = index;
    if (self.showing) {
        _show.state = NSControlStateValueOff;
        [self swapShown:NO];
    }
    const Form form = _editor->form(index);
    _name.stringValue = ns(form.name);
    _host.stringValue = ns(form.host);
    _openHidden.stringValue = ns(form.open);
    _closeHidden.stringValue = ns(form.close);
    _probe.stringValue = ns(form.probe);
    const BOOL editable = _editor->editable(index) ? YES : NO;
    for (NSTextField* field in @[ _name, _host, _openHidden, _openShown, _closeHidden, _closeShown, _probe ]) {
        field.editable = editable;
    }
    _save.enabled = editable;
    _remove.enabled = index && editable;
    [self showStatus:_editor->note(index)];
}

- (void)selectRow:(std::optional<std::size_t>)index {
    _filling = YES;
    if (index) {
        [_table selectRowIndexes:[NSIndexSet indexSetWithIndex:*index] byExtendingSelection:NO];
    } else {
        [_table deselectAll:nil];
    }
    _filling = NO;
}

// --- the list ----------------------------------------------------------------------

- (NSInteger)numberOfRowsInTableView:(NSTableView*)tableView {
    if (tableView == _sourceTable) {
        return static_cast<NSInteger>(_editor->sources().size());
    }
    return static_cast<NSInteger>(_editor->entries().size());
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
    const auto at = static_cast<std::size_t>(row);
    cell.textField.stringValue = ns(tableView == _sourceTable ? pulsa::settings::source_label(_editor->sources()[at])
                                                              : pulsa::settings::entry_label(_editor->entries()[at]));
    return cell;
}

- (void)tableViewSelectionDidChange:(NSNotification*)notification {
    if (_filling) {
        return;
    }
    if (notification.object == _sourceTable) {
        const NSInteger row = _sourceTable.selectedRow;
        [self loadSource:row < 0 ? std::nullopt : std::optional<std::size_t>{static_cast<std::size_t>(row)}];
        return;
    }
    const NSInteger row = _table.selectedRow;
    [self loadForm:row < 0 ? std::nullopt : std::optional<std::size_t>{static_cast<std::size_t>(row)}];
}

// --- what the buttons do -------------------------------------------------------------

- (void)swapShown:(BOOL)show {
    const std::pair<NSTextField*, NSTextField*> pairs[] = {{_openHidden, _openShown}, {_closeHidden, _closeShown}};
    for (const auto& [hidden, shown] : pairs) {
        NSTextField* from = show ? hidden : shown;
        NSTextField* to = show ? shown : hidden;
        const BOOL focused = from.currentEditor != nil;
        to.stringValue = from.stringValue;
        from.stringValue = @"";
        from.hidden = YES;
        to.hidden = NO;
        if (focused) {
            [_window makeFirstResponder:to];
        }
    }
}

- (void)toggleShow:(id)sender {
    [self swapShown:self.showing];
}

// This preference takes effect on its own, without saving a site or source.
- (void)updateStartup:(std::optional<bool>)desired {
    auto state = pulsa::settings::startup(_editor->folder(), desired);
    NSString* message = state ? @"" : ns(state.error());
    if (!state && desired.has_value()) {
        state = pulsa::settings::startup(_editor->folder());
    }
    _startup.enabled = state.has_value();
    _startup.allowsMixedState = !state;
    if (state) {
        _startup.state = *state ? NSControlStateValueOn : NSControlStateValueOff;
        [self trace:(*state ? "startup: on" : "startup: off")];
    } else {
        _startup.state = NSControlStateValueMixed;
    }
    _startupMessage.stringValue = message;
    _startupMessage.toolTip = message;
    _startup.toolTip = message;
    if (desired.has_value() && message.length > 0) {
        NSAccessibilityPostNotificationWithUserInfo(
            _window, NSAccessibilityAnnouncementRequestedNotification,
            @{NSAccessibilityAnnouncementKey : message, NSAccessibilityPriorityKey : @(NSAccessibilityPriorityHigh)});
    }
}

- (void)toggleStartup:(NSButton*)sender {
    [self updateStartup:(sender.state == NSControlStateValueOn)];
}

- (void)addSite:(id)sender {
    [self selectRow:std::nullopt];
    [self loadForm:std::nullopt];
    [self showStatus:"New site: fill it in and save."];
    [_window makeFirstResponder:_name];
}

// Return in a source's field saves the source; anywhere else it saves the site.
- (BOOL)editingSource {
    NSResponder* responder = _window.firstResponder;
    if ([responder isKindOfClass:[NSText class]]) {
        id field = static_cast<NSText*>(responder).delegate;
        return field == _account || field == _link;
    }
    return responder == _account || responder == _link;
}

// --- sources -----------------------------------------------------------------------

- (void)traceSources {
    std::string line = "sources:";
    for (const pulsa::settings::SourceEntry& entry : _editor->sources()) {
        line += (line.size() == 8 ? " " : ", ") + pulsa::settings::source_label(entry);
    }
    [self trace:line];
}

- (void)showSourceStatus:(std::string_view)text {
    _sourceStatus.stringValue = ns(text);
    [self trace:"source status: " + std::string{text}];
}

// What the Sources section lets me do: nothing while gh is checking, nothing but New on a source of
// pulsa.yaml.
- (void)enableSourceControls {
    const bool chosen = _source && *_source < _editor->sources().size();
    const bool own = !chosen || _editor->sources()[*_source].own;
    _account.editable = own && !_checking;
    _link.editable = own && !_checking;
    _saveSource.enabled = own && !_checking;
    _removeSource.enabled = chosen && own && !_checking;
    _newSource.enabled = !_checking;
    _sourceTable.enabled = !_checking;
}

// Puts a source in its fields, or empties them for a new one, and says how it stands.
- (void)loadSource:(std::optional<std::size_t>)index {
    _source = index;
    const bool chosen = index && *index < _editor->sources().size();
    const pulsa::settings::SourceEntry entry = chosen ? _editor->sources()[*index] : pulsa::settings::SourceEntry{};
    _account.stringValue = ns(entry.account);
    _link.stringValue = ns(entry.link);
    [self enableSourceControls];
    if (!chosen) {
        [self showSourceStatus:"New source: the gh account that can open the file, and the link to it as GitHub shows it."];
    } else if (!entry.own) {
        [self showSourceStatus:entry.status + " It is written by hand in pulsa.yaml; change it there."];
    } else {
        [self showSourceStatus:entry.status];
    }
}

- (void)selectSource:(std::optional<std::size_t>)index {
    _filling = YES;
    if (index) {
        [_sourceTable selectRowIndexes:[NSIndexSet indexSetWithIndex:*index] byExtendingSelection:NO];
    } else {
        [_sourceTable deselectAll:nil];
    }
    _filling = NO;
}

- (void)newSource:(id)sender {
    [self selectSource:std::nullopt];
    [self loadSource:std::nullopt];
    [_window makeFirstResponder:_account];
}

// Reads the file through gh off the main thread: gh can take a while, and the window keeps answering.
- (void)saveSource:(id)sender {
    if (_checking) {
        return;
    }
    const std::string replacing =
        _source && *_source < _editor->sources().size() ? _editor->sources()[*_source].name : std::string{};
    const std::string account = str(_account.stringValue);
    const std::string link = str(_link.stringValue);
    const std::filesystem::path folder = _editor->folder();
    _checking = YES;
    [self enableSourceControls];
    [self showSourceStatus:"Checking with gh\u2026"];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        pulsa::GhFetcher fetcher;
        const pulsa::settings::SourceCheck result =
            pulsa::settings::check_source(folder, replacing, account, link, fetcher);
        dispatch_async(dispatch_get_main_queue(), ^{
            [self sourceChecked:result account:account link:link];
        });
    });
}

- (void)sourceChecked:(const pulsa::settings::SourceCheck&)result
              account:(const std::string&)account
                 link:(const std::string&)link {
    _checking = NO;
    const std::optional<std::string> problem = _editor->load();
    [_table reloadData];
    [self selectRow:std::nullopt];
    [self loadForm:std::nullopt];
    const std::optional<std::size_t> index = result.ok ? _editor->source_index(result.name) : _source;
    [_sourceTable reloadData];
    [self selectSource:index];
    [self loadSource:index];
    if (!result.ok) {
        // Keep what was typed, so it can be corrected.
        _account.stringValue = ns(account);
        _link.stringValue = ns(link);
        [_window makeFirstResponder:(account.empty() ? _account : _link)];
    }
    [self traceList];
    [self traceSources];
    [self showSourceStatus:problem ? "The configuration has an error: " + *problem : result.message];
}

- (void)removeSource:(id)sender {
    if (!_source || *_source >= _editor->sources().size()) {
        return;
    }
    const std::size_t index = *_source;
    const std::string name = _editor->sources()[index].name;
    NSAlert* alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleWarning;
    alert.messageText = ns("Remove the source " + name + "?");
    alert.informativeText = @"Its sites leave Pulsa.";
    [alert addButtonWithTitle:@"Cancel"];
    [alert addButtonWithTitle:@"Remove"].hasDestructiveAction = YES;
    [alert beginSheetModalForWindow:_window
                  completionHandler:^(NSModalResponse response) {
                      if (response != NSAlertSecondButtonReturn) {
                          return;
                      }
                      auto removed = self->_editor->remove_source_at(index);
                      if (!removed) {
                          [self showSourceStatus:removed.error()];
                          return;
                      }
                      [self->_table reloadData];
                      [self selectRow:std::nullopt];
                      [self loadForm:std::nullopt];
                      [self->_sourceTable reloadData];
                      [self selectSource:std::nullopt];
                      [self loadSource:std::nullopt];
                      [self traceList];
                      [self traceSources];
                      [self showSourceStatus:"Removed the source " + name + "."];
                  }];
}

- (void)saveSite:(id)sender {
    if ([self editingSource]) {
        [self saveSource:sender];
        return;
    }
    const Form form{str(_name.stringValue), str(_host.stringValue), str([self openField].stringValue),
                    str([self closeField].stringValue), str(_probe.stringValue)};
    auto saved = _editor->save(_editing, form);
    if (!saved) {
        [self showStatus:saved.error().message];
        [_window makeFirstResponder:[self fieldFor:saved.error().field]];
        return;
    }
    const std::optional<std::size_t> index = _editor->index_of(*saved);
    [_table reloadData];
    [self selectRow:index];
    [self loadForm:index];
    [self traceList];
    [self showStatus:"Saved."];
}

- (void)removeSite:(id)sender {
    if (!_editing) {
        [self showStatus:"Choose a site first."];
        return;
    }
    const std::size_t index = *_editing;
    NSAlert* alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleWarning;
    alert.messageText = ns("Remove " + _editor->entries()[index].name + "?");
    alert.informativeText = @"It leaves Pulsa's own sites file.";
    // Return keeps the site: the first button is the default one.
    [alert addButtonWithTitle:@"Cancel"];
    [alert addButtonWithTitle:@"Remove"].hasDestructiveAction = YES;
    [alert beginSheetModalForWindow:_window
                  completionHandler:^(NSModalResponse response) {
                      if (response == NSAlertSecondButtonReturn) {
                          [self removeAt:index];
                      }
                  }];
}

- (void)removeAt:(std::size_t)index {
    auto removed = _editor->remove(index);
    if (!removed) {
        [self showStatus:removed.error()];
        return;
    }
    [_table reloadData];
    [self selectRow:std::nullopt];
    [self loadForm:std::nullopt];
    [self traceList];
    [self showStatus:"Removed."];
}

- (void)closeWindow:(id)sender {
    [_window performClose:nil];
}

@end

int main(int argc, char** argv) {
    std::optional<std::filesystem::path> folder;
    std::string trace;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--config-dir" && i + 1 < argc) {
            folder = std::filesystem::path{argv[++i]};
        } else if (arg == "--trace" && i + 1 < argc) {
            trace = argv[++i];
        } else if (arg.starts_with("-psn_")) {
            // Older systems pass a process serial number to a bundle started from the Finder.
        } else {
            std::fprintf(stderr, "usage: pulsa-settings [--config-dir FOLDER] [--trace FILE]\n");
            return 2;
        }
    }
    if (!folder) {
        auto standard = pulsa::config_folder();
        if (!standard) {
            std::fprintf(stderr, "pulsa-settings: no configuration folder: %s\n", standard.error().c_str());
            return 1;
        }
        folder = *standard;
    }
    @autoreleasepool {
        NSApplication* application = [NSApplication sharedApplication];
        PulsaSettings* settings = [[PulsaSettings alloc] initWithFolder:*folder trace:trace];
        application.delegate = settings;
        // A regular application: it has a Dock icon and a menu bar while its window is open.
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];
        [application run];
    }
    return 0;
}
