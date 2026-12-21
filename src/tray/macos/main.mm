// pulsa-tray on macOS: a thin AppKit layer over the tray controller (design, section 4.2).
//
// - An NSStatusItem with a template image, so the system tints it for a light or a dark menu bar,
//   and LSUIElement in the bundle, so there is no Dock icon.
// - Any click opens the menu. It is rebuilt from the controller's view whenever a view arrives, and
//   again in menuNeedsUpdate:, so an estimate of time left is current when it opens.
// - The controller calls the presenter on the core's thread: the view is copied to the main queue.
// - SIGHUP reloads the configuration and SIGTERM quits, as the menu entries do; SIGUSR1 opens the
//   settings window, as "Settings" does.
// - "Settings" opens the bundled helper (a sibling in the build tree) on the same configuration
//   folder. I read the configuration again when that application ends.
// - --trace FILE writes the menu as it is built, one entry per line, for scripted checks.
#import <AppKit/AppKit.h>

#include <signal.h>
#include <unistd.h>

#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "pulsa/paths.hpp"
#include "pulsa/tray.hpp"

namespace {

using pulsa::tray::IconState;

NSString* ns(std::string_view text) {
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

std::string str(NSString* text) { return text == nil ? std::string{} : std::string{text.UTF8String}; }

// Four shapes in one colour: a template image can differ in shape only.
NSImage* make_icon(IconState state) {
    NSImage* image = [NSImage imageWithSize:NSMakeSize(18, 18)
                                    flipped:NO
                             drawingHandler:^BOOL(NSRect bounds) {
                                 NSRect box = NSInsetRect(bounds, 2.5, 2.5);
                                 NSPoint centre = NSMakePoint(NSMidX(box), NSMidY(box));
                                 CGFloat radius = NSWidth(box) / 2;
                                 [[NSColor blackColor] set];
                                 switch (state) {
                                     case IconState::open:
                                         [[NSBezierPath bezierPathWithOvalInRect:box] fill];
                                         break;
                                     case IconState::closed: {
                                         NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(box, 1.1, 1.1)];
                                         ring.lineWidth = 2.2;
                                         [ring stroke];
                                         break;
                                     }
                                     case IconState::busy: {
                                         NSBezierPath* pie = [NSBezierPath bezierPath];
                                         [pie moveToPoint:centre];
                                         [pie appendBezierPathWithArcWithCenter:centre radius:radius startAngle:90 endAngle:360];
                                         [pie closePath];
                                         [pie fill];
                                         break;
                                     }
                                     case IconState::unknown: {
                                         NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(box, 0.8, 0.8)];
                                         ring.lineWidth = 1.6;
                                         [ring stroke];
                                         NSRect dot = NSMakeRect(centre.x - 2, centre.y - 2, 4, 4);
                                         [[NSBezierPath bezierPathWithOvalInRect:dot] fill];
                                         break;
                                     }
                                 }
                                 return YES;
                             }];
    [image setTemplate:YES];  // "template" is a C++ keyword, so no dot syntax here
    return image;
}

struct Options {
    std::optional<std::filesystem::path> folder;
    std::string trace;
};

}  // namespace

@interface PulsaTray : NSObject <NSApplicationDelegate, NSMenuDelegate>
- (instancetype)initWithFolder:(std::filesystem::path)folder trace:(std::string)trace;
@end

@implementation PulsaTray {
    std::filesystem::path _folder;
    std::string _trace;
    std::unique_ptr<pulsa::Network> _network;
    std::unique_ptr<pulsa::tray::TrayController> _controller;
    NSStatusItem* _item;
    NSMenu* _menu;
    std::vector<std::string> _ids;  // the identifier of each entry, by its tag minus one
    std::optional<pulsa::tray::View> _shown;
    dispatch_source_t _hangup;
    dispatch_source_t _terminate;
    dispatch_source_t _user1;
    id _settingsEnded;
}

- (instancetype)initWithFolder:(std::filesystem::path)folder trace:(std::string)trace {
    self = [super init];
    if (self != nil) {
        _folder = std::move(folder);
        _trace = std::move(trace);
    }
    return self;
}

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    _item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
    _menu = [[NSMenu alloc] initWithTitle:@"Pulsa"];
    _menu.delegate = self;
    _menu.autoenablesItems = NO;
    // With a menu attached, any click on the item opens it: the one interaction all systems share.
    _item.menu = _menu;

    _network = pulsa::system_network();
    __weak PulsaTray* weakSelf = self;
    _controller = std::make_unique<pulsa::tray::TrayController>(
        *_network, _folder, [weakSelf](const pulsa::tray::View& view) {
            pulsa::tray::View copy = view;
            dispatch_async(dispatch_get_main_queue(), ^{
                [weakSelf apply:copy];
            });
        });
    [self apply:_controller->view()];
    [self watchSignals];
    [self watchSettings];
}

- (void)applicationWillTerminate:(NSNotification*)notification {
    // The controller stops the core's thread and the monitor before the network goes.
    _controller.reset();
    _network.reset();
    [[NSStatusBar systemStatusBar] removeStatusItem:_item];
    [self trace:"stop: item removed"];
}

// SIGHUP and SIGTERM, read on the main queue instead of in a signal handler.
- (void)watchSignals {
    signal(SIGHUP, SIG_IGN);
    signal(SIGTERM, SIG_IGN);
    signal(SIGUSR1, SIG_IGN);
    __weak PulsaTray* weakSelf = self;
    _hangup = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGHUP, 0, dispatch_get_main_queue());
    dispatch_source_set_event_handler(_hangup, ^{
        [weakSelf choose:"reload"];
    });
    dispatch_resume(_hangup);
    _terminate = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, dispatch_get_main_queue());
    dispatch_source_set_event_handler(_terminate, ^{
        [NSApp terminate:nil];
    });
    dispatch_resume(_terminate);
    _user1 = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGUSR1, 0, dispatch_get_main_queue());
    dispatch_source_set_event_handler(_user1, ^{
        [weakSelf choose:"settings"];
    });
    dispatch_resume(_user1);
}

// The workspace says when an application ends; the settings window ending means the files may have changed.
- (void)watchSettings {
    __weak PulsaTray* weakSelf = self;
    _settingsEnded = [NSWorkspace.sharedWorkspace.notificationCenter
        addObserverForName:NSWorkspaceDidTerminateApplicationNotification
                    object:nil
                     queue:NSOperationQueue.mainQueue
                usingBlock:^(NSNotification* note) {
                    NSRunningApplication* ended = note.userInfo[NSWorkspaceApplicationKey];
                    if ([ended.bundleIdentifier isEqualToString:@"io.github.luispalacios.pulsa-settings"]) {
                        [weakSelf trace:"settings: ended"];
                        [weakSelf choose:"reload"];
                    }
                }];
}

// LaunchServices runs one copy of the bundle: asked again, it brings the open window forward.
- (void)openSettings {
    NSBundle* bundle = NSBundle.mainBundle;
    NSURL* folder = bundle.bundleURL.URLByDeletingLastPathComponent;
    // A packaged app must never fall back to a helper outside its signed bundle.
    if ([[bundle objectForInfoDictionaryKey:@"PulsaBundledSettings"] boolValue]) {
        folder = [bundle.bundleURL URLByAppendingPathComponent:@"Contents/Helpers"];
    }
    NSURL* settings = [folder URLByAppendingPathComponent:@"pulsa-settings.app"];
    NSWorkspaceOpenConfiguration* configuration = [NSWorkspaceOpenConfiguration configuration];
    configuration.arguments = @[ @"--config-dir", ns(_folder.string()) ];
    configuration.activates = YES;
    __weak PulsaTray* weakSelf = self;
    [NSWorkspace.sharedWorkspace openApplicationAtURL:settings
                                        configuration:configuration
                                    completionHandler:^(NSRunningApplication*, NSError* error) {
                                        dispatch_async(dispatch_get_main_queue(), ^{
                                            [weakSelf trace:error == nil ? "settings: started" : "settings: could not start"];
                                        });
                                    }];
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

- (void)apply:(const pulsa::tray::View&)view {
    if (_controller == nullptr || (_shown && *_shown == view)) {
        return;
    }
    _shown = view;
    _item.button.image = make_icon(view.icon);
    _item.button.toolTip = ns(view.tooltip);
    [_item.button setAccessibilityLabel:ns(view.tooltip)];
    [self build:view];
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
    if (menu == _menu && _controller != nullptr) {
        // The view is built now, so an estimate of time left is current.
        _shown = _controller->view();
        [self build:*_shown];
    }
}

- (void)append:(const std::vector<pulsa::tray::MenuItem>&)items to:(NSMenu*)menu line:(std::string&)line {
    const char* comma = "";
    for (const auto& entry : items) {
        if (entry.separator) {
            [menu addItem:[NSMenuItem separatorItem]];
            continue;
        }
        std::string title = entry.detail.empty() ? entry.label : entry.label + ": " + entry.detail;
        NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:ns(title) action:nil keyEquivalent:@""];
        item.enabled = entry.enabled;
        if (!entry.children.empty()) {
            NSMenu* sub = [[NSMenu alloc] initWithTitle:ns(entry.label)];
            sub.autoenablesItems = NO;
            std::string children;
            [self append:entry.children to:sub line:children];
            item.submenu = sub;
            title += " > " + children;
        } else if (!entry.id.empty()) {
            _ids.push_back(entry.id);
            item.tag = static_cast<NSInteger>(_ids.size());
            item.target = self;
            item.action = @selector(menuAction:);
        }
        [menu addItem:item];
        line += comma + title;
        comma = ", ";
    }
}

- (void)build:(const pulsa::tray::View&)view {
    [_menu removeAllItems];
    _ids.clear();
    std::string ignored;
    [self append:view.menu to:_menu line:ignored];
    if (_trace.empty()) {
        return;
    }
    // One line per entry of the menu itself, read back from the NSMenu that was just built.
    [self trace:std::string{"icon: "} + std::string{pulsa::tray::to_string(view.icon)} + " template=" +
                (_item.button.image.isTemplate ? "1" : "0")];
    for (NSMenuItem* item in _menu.itemArray) {
        std::string line = item.isSeparatorItem ? std::string{"---"} : str(item.title);
        if (item.submenu != nil) {
            line += " >";
            const char* separator = " ";
            for (NSMenuItem* child in item.submenu.itemArray) {
                line += separator + str(child.title);
                separator = ", ";
            }
        }
        [self trace:"menu: " + line];
    }
    [self trace:"menu-end"];
}

- (void)menuAction:(NSMenuItem*)sender {
    auto index = static_cast<std::size_t>(sender.tag);
    if (index == 0 || index > _ids.size()) {
        return;
    }
    [self choose:_ids[index - 1]];
}

- (void)choose:(const std::string&)id {
    if (id == "quit") {
        [NSApp terminate:nil];
        return;
    }
    if (id == "settings") {
        [self openSettings];
        return;
    }
    if (id.starts_with("accept:") && _controller != nullptr) {
        // Asks before a changed source is taken: it names the sites and fields, never a value.
        const std::string source = id.substr(7);
        const std::string changes = _controller->describe_change(source);
        NSAlert* alert = [[NSAlert alloc] init];
        alert.alertStyle = NSAlertStyleWarning;
        alert.messageText = [NSString stringWithUTF8String:("The source " + source + " changed these sites").c_str()];
        alert.informativeText =
            [NSString stringWithUTF8String:(changes + "\nAccept the change? Pulsa will knock at the new hosts and "
                                                      "sequences.").c_str()];
        [alert addButtonWithTitle:@"Cancel"];
        [alert addButtonWithTitle:@"Accept"];
        [NSApp activate];
        if ([alert runModal] == NSAlertSecondButtonReturn) {
            _controller->accept(source);
        }
        [self apply:_controller->view()];
        return;
    }
    if (_controller != nullptr) {
        _controller->choose(id);
        [self apply:_controller->view()];
    }
}

@end

int main(int argc, char** argv) {
    Options options;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--config-dir" && i + 1 < argc) {
            options.folder = std::filesystem::path{argv[++i]};
        } else if (arg == "--trace" && i + 1 < argc) {
            options.trace = argv[++i];
        } else if (arg.starts_with("-psn_")) {
            // An older LaunchServices adds a process serial number; it means nothing here.
        } else {
            std::fprintf(stderr, "usage: pulsa-tray [--config-dir FOLDER] [--trace FILE]\n");
            return 2;
        }
    }
    if (!options.folder) {
        auto standard = pulsa::config_folder();
        if (!standard) {
            std::fprintf(stderr, "pulsa-tray: no configuration folder: %s\n", standard.error().c_str());
            return 1;
        }
        options.folder = *standard;
    }
    @autoreleasepool {
        NSApplication* application = [NSApplication sharedApplication];
        PulsaTray* tray = [[PulsaTray alloc] initWithFolder:*options.folder trace:options.trace];
        application.delegate = tray;
        // The bundle declares LSUIElement; this covers a run outside the bundle. No Dock icon either way.
        [application setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [application run];
    }
    return 0;
}
