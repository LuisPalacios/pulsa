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
#include "pulsa/version.hpp"

namespace {

using pulsa::settings::Field;
using pulsa::settings::Form;
using pulsa::settings::SiteState;

NSString* ns(std::string_view text) {
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

std::string str(NSString* text) { return text == nil ? std::string{} : std::string{text.UTF8String}; }

void show_state(NSTableCellView* cell, SiteState state) {
    NSString* description = @"Unknown";
    NSColor* color = NSColor.systemGrayColor;
    switch (state) {
        case SiteState::open:
            description = @"Open";
            color = [NSColor colorWithSRGBRed:39 / 255.0 green:133 / 255.0 blue:92 / 255.0 alpha:1];
            break;
        case SiteState::closed:
            description = @"Closed";
            color = [NSColor colorWithSRGBRed:183 / 255.0 green:93 / 255.0 blue:97 / 255.0 alpha:1];
            break;
        case SiteState::busy:
            description = @"Busy";
            color = [NSColor colorWithSRGBRed:140 / 255.0 green:191 / 255.0 blue:195 / 255.0 alpha:1];
            break;
        case SiteState::unknown: break;
    }
    cell.imageView.image = [NSImage imageWithSize:NSMakeSize(10, 10) flipped:NO drawingHandler:^BOOL(NSRect rect) {
        [color setFill];
        [[NSBezierPath bezierPathWithOvalInRect:rect] fill];
        return YES;
    }];
    cell.imageView.toolTip = description;
    [cell.imageView setAccessibilityLabel:description];
}

}  // namespace

@interface PulsaSettings : NSObject <NSApplicationDelegate, NSWindowDelegate, NSTableViewDataSource, NSTableViewDelegate>
- (instancetype)initWithFolder:(std::filesystem::path)folder trace:(std::string)trace;
@end

@implementation PulsaSettings {
    std::optional<pulsa::settings::Editor> _editor;
    std::string _trace;
    std::optional<std::size_t> _editing;
    NSWindow* _window;
    NSStackView* _sitePage;
    NSStackView* _importPage;
    NSButton* _import;
    NSButton* _back;
    NSTimer* _stateTimer;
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
    const auto first = _editor->entries().empty() ? std::nullopt : std::optional<std::size_t>{0};
    [self selectRow:first];
    [self loadForm:first];
    [_sourceTable reloadData];
    [self loadSource:std::nullopt];
    if (problem) {
        [self showStatus:"The configuration has an error: " + *problem];
    }
    [self traceList];
    [_window makeKeyAndOrderFront:nil];
    [self updateStates:nil];
    if (!_trace.empty()) {
        [_window.contentView layoutSubtreeIfNeeded];
        [self trace:"title: " + str(_window.title)];
        [self trace:_startup ? "startup: visible" : "startup: hidden"];
        if (!_sitePage.hidden && _importPage.hidden) {
            [self trace:"action: " + str(_import.title)];
        }
        if (_table.numberOfRows > 0) {
            auto* cell = static_cast<NSTableCellView*>([_table viewAtColumn:0 row:0 makeIfNecessary:YES]);
            if (cell.imageView.image) {
                [self trace:"first indicator: " + str(cell.imageView.toolTip)];
            }
        }
        const auto bounds = [](NSView* view) { return [view convertRect:view.bounds toView:nil]; };
        [self trace:"list frame: " + [self rect:bounds(_table.enclosingScrollView)] +
                    " probe: " + [self rect:bounds(_probe)] + " add: " + [self rect:bounds(_add)] +
                    " save: " + [self rect:bounds(_save)]];
    }
    _stateTimer = [NSTimer scheduledTimerWithTimeInterval:0.4 target:self selector:@selector(updateStates:)
                                                userInfo:nil repeats:YES];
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
    [_stateTimer invalidate];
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

- (NSTextField*)heading:(NSString*)title {
    NSTextField* heading = [NSTextField labelWithString:title];
    heading.font = [NSFont boldSystemFontOfSize:15];
    return heading;
}

- (NSScrollView*)scrollFor:(NSTableView*)table label:(NSString*)label {
    NSTableColumn* column = [[NSTableColumn alloc] initWithIdentifier:label];
    column.resizingMask = NSTableColumnAutoresizingMask;
    [table addTableColumn:column];
    table.headerView = nil;
    table.rowHeight = 28;
    table.allowsMultipleSelection = NO;
    table.dataSource = self;
    table.delegate = self;
    [table setAccessibilityLabel:label];
    NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSZeroRect];
    scroll.documentView = table;
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    return scroll;
}

// Keep the list and form actions on the same baseline. The default action goes last on macOS.
- (NSStackView*)actions:(NSButton*)add remove:(NSButton*)remove close:(NSButton*)close save:(NSButton*)save {
    NSView* gap = [[NSView alloc] initWithFrame:NSZeroRect];
    [gap setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* buttons = [NSStackView stackViewWithViews:@[ add, remove, gap, close, save ]];
    buttons.alignment = NSLayoutAttributeFirstBaseline;
    return buttons;
}

- (NSStackView*)column:(NSArray<NSView*>*)rows {
    NSStackView* stack = [NSStackView stackViewWithViews:rows];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.alignment = NSLayoutAttributeLeading;
    stack.spacing = 12;
    return stack;
}

- (void)buildSites {
    _table = [[NSTableView alloc] initWithFrame:NSZeroRect];
    NSScrollView* scroll = [self scrollFor:_table label:@"Sites"];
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
    grid.rowSpacing = 10;
    grid.columnSpacing = 12;
    grid.rowAlignment = NSGridRowAlignmentNone;
    grid.yPlacement = NSGridCellPlacementCenter;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementLeading;
    [grid columnAtIndex:1].xPlacement = NSGridCellPlacementFill;
    [grid columnAtIndex:1].width = 394;
    [grid cellForView:_show].xPlacement = NSGridCellPlacementLeading;

    NSStackView* left = [self column:@[ [self heading:@"Sites"], scroll ]];
    NSStackView* right = [self column:@[ [self heading:@"Site details"], grid ]];
    NSStackView* sites = [NSStackView stackViewWithViews:@[ left, right ]];
    sites.alignment = NSLayoutAttributeTop;
    sites.spacing = 20;
    _status = [NSTextField wrappingLabelWithString:@""];
    _status.selectable = NO;
    _add = [NSButton buttonWithTitle:@"Add" target:self action:@selector(addSite:)];
    _remove = [NSButton buttonWithTitle:@"Remove" target:self action:@selector(removeSite:)];
    _save = [NSButton buttonWithTitle:@"Save" target:self action:@selector(saveSite:)];
    _close = [NSButton buttonWithTitle:@"Close" target:self action:@selector(closeWindow:)];
    NSStackView* actions = [self actions:_add remove:_remove close:_close save:_save];

    _import = [NSButton buttonWithTitle:@"Import sites from GitHub" target:self action:@selector(openImport:)];
    _import.image = [NSImage imageWithSystemSymbolName:@"square.and.arrow.down" accessibilityDescription:nil];
    _import.imagePosition = NSImageLeading;
    _import.controlSize = NSControlSizeLarge;
    _sitePage = [self column:@[ sites, actions, _status, _import ]];
    [NSLayoutConstraint activateConstraints:@[
        [scroll.widthAnchor constraintEqualToConstant:236],
        [scroll.heightAnchor constraintEqualToAnchor:grid.heightAnchor],
        [actions.widthAnchor constraintEqualToAnchor:sites.widthAnchor],
        [_status.widthAnchor constraintEqualToAnchor:sites.widthAnchor],
        [_status.heightAnchor constraintEqualToConstant:36],
        [_import.widthAnchor constraintEqualToAnchor:sites.widthAnchor],
    ]];
}

- (void)buildImport {
    _sourceTable = [[NSTableView alloc] initWithFrame:NSZeroRect];
    NSScrollView* scroll = [self scrollFor:_sourceTable label:@"Saved imports"];
    _newSource = [NSButton buttonWithTitle:@"New" target:self action:@selector(newSource:)];
    _removeSource = [NSButton buttonWithTitle:@"Remove" target:self action:@selector(removeSource:)];
    _account = [self field:@"gh Account" secure:NO];
    _account.placeholderString = @"GitHub username";
    _link = [self field:@"Raw Link" secure:NO];
    _link.placeholderString = @"https://raw.githubusercontent.com/…";
    NSGridView* grid = [NSGridView gridViewWithViews:@[
        @[ [NSTextField labelWithString:@"gh Account:"], _account ],
        @[ [NSTextField labelWithString:@"Raw Link:"], _link ],
    ]];
    grid.rowSpacing = 10;
    grid.columnSpacing = 12;
    [grid columnAtIndex:0].xPlacement = NSGridCellPlacementLeading;
    [grid columnAtIndex:1].xPlacement = NSGridCellPlacementFill;
    _sourceStatus = [NSTextField wrappingLabelWithString:@""];
    _sourceStatus.selectable = YES;
    _back = [NSButton buttonWithTitle:@"Close" target:self action:@selector(closeImport:)];
    _saveSource = [NSButton buttonWithTitle:@"Import" target:self action:@selector(saveSource:)];
    [_sourceStatus setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    [_sourceStatus setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                            forOrientation:NSLayoutConstraintOrientationHorizontal];
    NSStackView* submit = [NSStackView stackViewWithViews:@[ _sourceStatus, _saveSource ]];
    submit.alignment = NSLayoutAttributeFirstBaseline;
    NSView* gap = [[NSView alloc] initWithFrame:NSZeroRect];
    NSStackView* actions = [NSStackView stackViewWithViews:@[ _newSource, _removeSource, gap, _back ]];
    actions.alignment = NSLayoutAttributeFirstBaseline;
    _importPage = [self column:@[ [self heading:_import.title], grid, submit, [self heading:@"Saved imports"],
                                  scroll, actions ]];
    [NSLayoutConstraint activateConstraints:@[
        [scroll.widthAnchor constraintEqualToAnchor:_importPage.widthAnchor],
        [scroll.heightAnchor constraintEqualToConstant:100],
        [grid.widthAnchor constraintEqualToAnchor:_importPage.widthAnchor],
        [actions.widthAnchor constraintEqualToAnchor:_importPage.widthAnchor],
        [submit.widthAnchor constraintEqualToAnchor:_importPage.widthAnchor],
        [_sourceStatus.heightAnchor constraintEqualToConstant:54],
    ]];
}

- (void)buildWindow {
    [self buildSites];
    [self buildImport];
    NSView* pages = [[NSView alloc] initWithFrame:NSZeroRect];
    for (NSStackView* page in @[ _sitePage, _importPage ]) {
        page.translatesAutoresizingMaskIntoConstraints = NO;
        [pages addSubview:page];
        [NSLayoutConstraint activateConstraints:@[
            [page.leadingAnchor constraintEqualToAnchor:pages.leadingAnchor],
            [page.trailingAnchor constraintEqualToAnchor:pages.trailingAnchor],
            [page.topAnchor constraintEqualToAnchor:pages.topAnchor],
            [page.bottomAnchor constraintLessThanOrEqualToAnchor:pages.bottomAnchor],
        ]];
    }
    _importPage.hidden = YES;
    _save.keyEquivalent = @"\r";
    _close.keyEquivalent = @"\033";
    NSStackView* root = [self column:@[ pages ]];
    root.edgeInsets = NSEdgeInsetsMake(20, 20, 20, 20);

    const auto standard = pulsa::config_folder();
    if (standard && standard->lexically_normal() == _editor->folder().lexically_normal()) {
        NSBox* line = [[NSBox alloc] initWithFrame:NSZeroRect];
        line.boxType = NSBoxSeparator;
        _startup = [NSButton checkboxWithTitle:@"Start Pulsa when I sign in" target:self action:@selector(toggleStartup:)];
        _startupMessage = [NSTextField labelWithString:@""];
        _startupMessage.textColor = NSColor.secondaryLabelColor;
        _startupMessage.lineBreakMode = NSLineBreakByTruncatingTail;
        [_startupMessage setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
        [_startupMessage setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                                 forOrientation:NSLayoutConstraintOrientationHorizontal];
        NSStackView* row = [NSStackView stackViewWithViews:@[ _startup, _startupMessage ]];
        row.alignment = NSLayoutAttributeFirstBaseline;
        row.spacing = 16;
        [root addArrangedSubview:line];
        [root addArrangedSubview:row];
        [line.widthAnchor constraintEqualToAnchor:pages.widthAnchor].active = YES;
        [row.widthAnchor constraintEqualToAnchor:pages.widthAnchor].active = YES;
        [self updateStartup:std::nullopt];
    }

    _window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 600, 320)
                                          styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
                                            backing:NSBackingStoreBuffered
                                              defer:NO];
    _window.title = ns(pulsa::kSettingsTitle);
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
    NSTableCellView* cell = [tableView makeViewWithIdentifier:column.identifier owner:self];
    if (cell == nil) {
        cell = [[NSTableCellView alloc] initWithFrame:NSZeroRect];
        cell.identifier = column.identifier;
        NSTextField* text = [NSTextField labelWithString:@""];
        text.lineBreakMode = NSLineBreakByTruncatingTail;
        [text setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                       forOrientation:NSLayoutConstraintOrientationHorizontal];
        text.translatesAutoresizingMaskIntoConstraints = NO;
        [cell addSubview:text];
        cell.textField = text;
        if (tableView == _table) {
            NSImageView* dot = [[NSImageView alloc] initWithFrame:NSZeroRect];
            dot.translatesAutoresizingMaskIntoConstraints = NO;
            [cell addSubview:dot];
            cell.imageView = dot;
            [NSLayoutConstraint activateConstraints:@[
                [dot.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-6],
                [dot.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
                [dot.widthAnchor constraintEqualToConstant:10],
                [dot.heightAnchor constraintEqualToConstant:10],
            ]];
        }
        [NSLayoutConstraint activateConstraints:@[
            [text.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:6],
            [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:tableView == _table ? -24 : -6],
            [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
        ]];
    }
    const auto at = static_cast<std::size_t>(row);
    cell.textField.stringValue = ns(tableView == _sourceTable ? pulsa::settings::source_label(_editor->sources()[at])
                                                              : pulsa::settings::entry_label(_editor->entries()[at]));
    if (tableView == _table) {
        show_state(cell, _editor->state(at));
    }
    return cell;
}

// Refresh only the visible dots. The selection, field editor and any unsaved changes stay in place.
- (void)updateStates:(NSTimer*)timer {
    if (!_window.visible || _sitePage.hidden || !_editor->refresh_states()) {
        return;
    }
    const NSRange visible = [_table rowsInRect:_table.visibleRect];
    for (NSUInteger i = visible.location; i < NSMaxRange(visible); ++i) {
        auto* cell = static_cast<NSTableCellView*>([_table viewAtColumn:0 row:static_cast<NSInteger>(i) makeIfNecessary:NO]);
        if (cell) {
            show_state(cell, _editor->state(i));
        }
    }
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
    if (!_startup) {
        return;
    }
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

// Only the visible pane owns Return and Escape.
- (void)showImport:(BOOL)importing {
    [_window makeFirstResponder:nil];
    _sitePage.hidden = importing;
    _importPage.hidden = !importing;
    _save.keyEquivalent = importing ? @"" : @"\r";
    _close.keyEquivalent = importing ? @"" : @"\033";
    _saveSource.keyEquivalent = importing ? @"\r" : @"";
    _back.keyEquivalent = importing ? @"\033" : @"";
    [_window recalculateKeyViewLoop];
    if (importing) {
        [_window makeFirstResponder:_account];
    } else {
        [self updateStates:nil];
        [_window makeFirstResponder:_table];
    }
}

- (void)openImport:(id)sender {
    [self showImport:YES];
}

- (void)closeImport:(id)sender {
    [self showImport:NO];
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
    _back.enabled = !_checking;
    _saveSource.title = chosen ? @"Update" : @"Import";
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
        [self showSourceStatus:"I'll use “gh” to download the link. Paste it exactly as shown in GitHub."];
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
    std::string link = str(_link.stringValue);
    if (const auto suffix = link.find_first_of("?#"); suffix != std::string::npos) {
        link.resize(suffix);
        _link.stringValue = ns(link);
    }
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

// Imports can move or remove a site. Keep a draft only if it still belongs to the same editable site.
- (std::optional<pulsa::settings::Entry>)selectedEntry {
    if (_editing && *_editing < _editor->entries().size()) {
        return _editor->entries()[*_editing];
    }
    return std::nullopt;
}

- (void)reloadSitesKeeping:(const std::optional<pulsa::settings::Entry>&)previous {
    _filling = YES;
    [_table reloadData];
    _editing = previous ? _editor->index_of(previous->name) : std::nullopt;
    [self selectRow:_editing];
    if (previous && (!_editing || !_editor->editable(_editing) || _editor->entries()[*_editing] != *previous)) {
        [self loadForm:_editing];
    }
}

- (void)sourceChecked:(const pulsa::settings::SourceCheck&)result
              account:(const std::string&)account
                 link:(const std::string&)link {
    _checking = NO;
    const auto previous = [self selectedEntry];
    const std::optional<std::string> problem = _editor->load();
    [self reloadSitesKeeping:previous];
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
                      const auto previous = [self selectedEntry];
                      auto removed = self->_editor->remove_source_at(index);
                      if (!removed) {
                          [self showSourceStatus:removed.error()];
                          return;
                      }
                      [self reloadSitesKeeping:previous];
                      [self->_sourceTable reloadData];
                      [self selectSource:std::nullopt];
                      [self loadSource:std::nullopt];
                      [self traceList];
                      [self traceSources];
                      [self showSourceStatus:"Removed the source " + name + "."];
                  }];
}

- (void)saveSite:(id)sender {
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
