// pulsa-tray on macOS: a thin AppKit layer over the tray controller (design, section 4.2).
//
// - An NSStatusItem with the shared colour logo. Only the busy state animates.
// - LSUIElement in the bundle keeps the tray out of the Dock.
// - Any click toggles a popover. A site's entire row toggles it and leaves the panel open.
// - The controller calls the presenter on the core's thread: the view is copied to the main queue.
// - SIGHUP reloads the configuration, SIGTERM quits and SIGUSR1 opens the settings window.
// - "Settings" opens the bundled helper (a sibling in the build tree) on the same configuration
//   folder. I read the configuration again when that application ends.
// - --trace FILE writes the panel as it is built, one entry per line, for scripted checks.
#import <AppKit/AppKit.h>

#include <signal.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <numbers>
#include <optional>
#include <string>
#include <string_view>

#include "pulsa/paths.hpp"
#include "pulsa/tray.hpp"
#include "pulsa/version.hpp"

namespace {

using pulsa::tray::IconState;
using pulsa::tray::SwitchState;

NSString* ns(std::string_view text) {
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

std::string str(NSString* text) { return text == nil ? std::string{} : std::string{text.UTF8String}; }

// Both resolutions occupy 18 points. Each bitmap owns a copy of the renderer's straight ARGB bytes.
NSImage* make_icon(IconState state, unsigned frame) {
    constexpr int kPoints = 18;
    NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(kPoints, kPoints)];
    [image setTemplate:NO];
    for (int pixels : {kPoints, 2 * kPoints}) {
        NSBitmapImageRep* bitmap = [[NSBitmapImageRep alloc]
            initWithBitmapDataPlanes:nullptr
                          pixelsWide:pixels
                          pixelsHigh:pixels
                       bitsPerSample:8
                     samplesPerPixel:4
                            hasAlpha:YES
                            isPlanar:NO
                      colorSpaceName:NSCalibratedRGBColorSpace
                        bitmapFormat:NSBitmapFormatAlphaFirst | NSBitmapFormatAlphaNonpremultiplied
                         bytesPerRow:pixels * 4
                        bitsPerPixel:32];
        if (bitmap.bitmapData != nullptr) {
            const auto argb = pulsa::tray::render_argb(state, pixels, frame);
            std::memcpy(bitmap.bitmapData, argb.data(), argb.size());
            bitmap.size = image.size;
            [image addRepresentation:bitmap];
        }
    }
    return image;
}

struct Options {
    std::optional<std::filesystem::path> folder;
    std::string trace;
};

}  // namespace

// Flip the document so the first row stays at the top even when the list needs a scrollbar.
@interface PulsaRows : NSView
@end

@implementation PulsaRows
- (BOOL)isFlipped { return YES; }
@end

// A button keeps its target, keyboard focus and place in the scroll view through state changes.
// I draw the switch in the same button so the entire row has one action and one accessible name.
@interface PulsaRow : NSButton
@property(nonatomic, weak) NSPopover* panel;
@property(nonatomic, readonly) SwitchState switchState;
@property(nonatomic, copy) NSString* command;
@property(nonatomic, copy) NSString* progress;
@property(nonatomic) unsigned phase;
- (void)update:(const pulsa::tray::MenuItem&)entry;
@end

@implementation PulsaRow

- (void)update:(const pulsa::tray::MenuItem&)entry {
    self.title = ns(entry.label);
    self.command = ns(entry.id);
    self.progress = ns(entry.progress);
    self.enabled = entry.enabled;
    _switchState = entry.switch_state;
    NSString* status = @"";
    switch (_switchState) {
        case SwitchState::on: status = @"Open"; break;
        case SwitchState::off: status = @"Closed"; break;
        case SwitchState::unknown: status = @"Unknown"; break;
        case SwitchState::busy: status = self.progress; break;
        case SwitchState::none: break;
    }
    [self setAccessibilityLabel:status.length ? [NSString stringWithFormat:@"%@, %@", self.title, status] : self.title];
    self.needsDisplay = YES;
}

- (BOOL)acceptsFirstResponder { return self.enabled; }

- (void)drawFocusRingMask {
    [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:6 yRadius:6] fill];
}

- (void)keyDown:(NSEvent*)event {
    NSString* keys = event.charactersIgnoringModifiers;
    unichar key = keys.length ? [keys characterAtIndex:0] : 0;
    if (key == 0x1b) {
        [self.panel performClose:self];
    } else if (key == '\r' || key == NSEnterCharacter || key == ' ') {
        if (self.enabled && !event.isARepeat) {
            [self performClick:self];
        }
    } else if (key == NSDownArrowFunctionKey || key == NSUpArrowFunctionKey || key == '\t' || key == NSBackTabCharacter) {
        // Arrow navigation also works when the system's Tab navigation skips buttons.
        NSArray<NSView*>* rows = self.superview.subviews;
        NSUInteger index = [rows indexOfObjectIdenticalTo:self];
        const bool back = key == NSUpArrowFunctionKey || key == NSBackTabCharacter ||
                          (key == '\t' && (event.modifierFlags & NSEventModifierFlagShift));
        for (NSUInteger i = 0; i < rows.count; ++i) {
            index = (index + (back ? rows.count - 1 : 1)) % rows.count;
            NSView* row = rows[index];
            if ([row isKindOfClass:PulsaRow.class] && row.acceptsFirstResponder && [self.window makeFirstResponder:row]) {
                [row scrollRectToVisible:row.bounds];
                break;
            }
        }
    } else {
        [super keyDown:event];
    }
}

- (void)drawRect:(NSRect)dirty {
    if (self.highlighted) {
        [NSColor.quaternaryLabelColor setFill];
        [[NSBezierPath bezierPathWithRoundedRect:self.bounds xRadius:6 yRadius:6] fill];
    }
    NSRect text = NSInsetRect(self.bounds, 10, 0);
    if (_switchState != SwitchState::none) {
        NSRect track = NSMakeRect(NSMaxX(text) - 32, NSMidY(text) - 9, 32, 18);
        NSColor* color = NSColor.systemGrayColor;
        CGFloat offset = 0;
        if (_switchState == SwitchState::on) {
            color = [NSColor colorWithSRGBRed:39 / 255.0 green:133 / 255.0 blue:92 / 255.0 alpha:1];
            offset = 7;
        } else if (_switchState == SwitchState::off) {
            color = [NSColor colorWithSRGBRed:183 / 255.0 green:93 / 255.0 blue:97 / 255.0 alpha:1];
            offset = -7;
        } else if (_switchState == SwitchState::busy) {
            color = [NSColor colorWithSRGBRed:140 / 255.0 green:191 / 255.0 blue:195 / 255.0 alpha:1];
            offset = -7 * std::cos(2 * std::numbers::pi * self.phase / pulsa::tray::kIconFrames);
        }
        [color setFill];
        [[NSBezierPath bezierPathWithRoundedRect:track xRadius:9 yRadius:9] fill];
        [NSColor.whiteColor setFill];
        NSRect thumb = NSMakeRect(NSMidX(track) + offset - 7, NSMinY(track) + 2, 14, 14);
        [[NSBezierPath bezierPathWithOvalInRect:thumb] fill];
        text.size.width -= 42;
    }
    if (self.progress.length) {
        NSDictionary* style = @{NSFontAttributeName: [NSFont systemFontOfSize:11],
                                NSForegroundColorAttributeName: NSColor.secondaryLabelColor};
        NSSize size = [self.progress sizeWithAttributes:style];
        [self.progress drawAtPoint:NSMakePoint(NSMaxX(text) - size.width, NSMidY(text) - size.height / 2)
                    withAttributes:style];
        text.size.width -= size.width + 10;
    }
    NSMutableParagraphStyle* paragraph = [[NSMutableParagraphStyle alloc] init];
    paragraph.lineBreakMode = NSLineBreakByTruncatingTail;
    NSColor* ink = self.enabled || self.progress.length ? NSColor.labelColor : NSColor.secondaryLabelColor;
    NSDictionary* style = @{NSFontAttributeName: [NSFont systemFontOfSize:13], NSForegroundColorAttributeName: ink,
                            NSParagraphStyleAttributeName: paragraph};
    NSSize size = [self.title sizeWithAttributes:style];
    text.origin.y = NSMidY(text) - size.height / 2;
    text.size.height = size.height;
    [self.title drawInRect:text withAttributes:style];
}

@end

@interface PulsaTray : NSObject <NSApplicationDelegate>
- (instancetype)initWithFolder:(std::filesystem::path)folder trace:(std::string)trace;
@end

@implementation PulsaTray {
    std::filesystem::path _folder;
    std::string _trace;
    std::unique_ptr<pulsa::Network> _network;
    std::unique_ptr<pulsa::tray::TrayController> _controller;
    NSStatusItem* _item;
    NSPopover* _panel;
    PulsaRows* _rows;
    NSMutableDictionary<NSNumber*, NSImage*>* _icons;
    NSTimer* _animation;
    unsigned _frame;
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
    _icons = [NSMutableDictionary dictionary];
    _item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
    _item.button.target = self;
    _item.button.action = @selector(togglePanel:);
    [_item.button sendActionOn:NSEventMaskLeftMouseUp | NSEventMaskRightMouseUp];

    _panel = [[NSPopover alloc] init];
    _panel.behavior = NSPopoverBehaviorTransient;
    _panel.animates = NO;
    NSViewController* content = [[NSViewController alloc] init];
    NSScrollView* scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(0, 0, 344, 100)];
    scroll.drawsBackground = NO;
    scroll.hasVerticalScroller = YES;
    scroll.autohidesScrollers = YES;
    _rows = [[PulsaRows alloc] initWithFrame:NSMakeRect(0, 0, scroll.contentSize.width, 0)];
    _rows.autoresizingMask = NSViewWidthSizable;
    scroll.documentView = _rows;
    content.view = scroll;
    _panel.contentViewController = content;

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
    [_animation invalidate];
    // The controller stops the core's thread and the monitor before the network goes.
    _controller.reset();
    _network.reset();
    [[NSStatusBar systemStatusBar] removeStatusItem:_item];
    [self trace:"stop: item removed"];
}

- (void)reload {
    if (_controller != nullptr) {
        _controller->reload();
        [self apply:_controller->view()];
        [self trace:"configuration: reloaded"];
    }
}

// Read signals on the main queue instead of in a signal handler.
- (void)watchSignals {
    signal(SIGHUP, SIG_IGN);
    signal(SIGTERM, SIG_IGN);
    signal(SIGUSR1, SIG_IGN);
    __weak PulsaTray* weakSelf = self;
    _hangup = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGHUP, 0, dispatch_get_main_queue());
    dispatch_source_set_event_handler(_hangup, ^{
        [weakSelf reload];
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
                        [weakSelf reload];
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

- (void)showIcon:(IconState)state {
    NSNumber* key = @(static_cast<unsigned>(state) * pulsa::tray::kIconFrames + _frame);
    if (_icons[key] == nil) {
        _icons[key] = make_icon(state, _frame);
    }
    _item.button.image = _icons[key];
}

- (void)advanceIcon:(NSTimer*)timer {
    _frame = (_frame + 1) % pulsa::tray::kIconFrames;
    [self showIcon:IconState::busy];
    if (_panel.isShown) {
        for (NSView* row in _rows.subviews) {
            if ([row isKindOfClass:PulsaRow.class] && ((PulsaRow*)row).switchState == SwitchState::busy) {
                ((PulsaRow*)row).phase = _frame;
                row.needsDisplay = YES;
            }
        }
    }
}

- (void)apply:(const pulsa::tray::View&)view {
    if (_controller == nullptr || (_shown && *_shown == view)) {
        return;
    }
    if (!_shown || _shown->icon != view.icon) {
        [_animation invalidate];
        _animation = nil;
        _frame = 0;
        [self showIcon:view.icon];
        if (view.icon == IconState::busy) {
            _animation = [NSTimer timerWithTimeInterval:pulsa::tray::kFrameMs / 1000.0
                                                 target:self
                                               selector:@selector(advanceIcon:)
                                               userInfo:nil
                                                repeats:YES];
            [NSRunLoop.mainRunLoop addTimer:_animation forMode:NSRunLoopCommonModes];
        }
    }
    _shown = view;
    _item.button.toolTip = ns(view.tooltip);
    [_item.button setAccessibilityLabel:ns(view.tooltip)];
    [self build:view];
}

- (void)togglePanel:(NSStatusBarButton*)button {
    if (_panel.isShown) {
        [_panel performClose:self];
        return;
    }
    [self apply:_controller->view()];
    [NSApp activate];
    [_panel showRelativeToRect:button.bounds ofView:button preferredEdge:NSMinYEdge];
    [_rows.window makeKeyWindow];
    for (NSView* row in _rows.subviews) {
        if ([row isKindOfClass:PulsaRow.class] && row.acceptsFirstResponder) {
            [_rows.window makeFirstResponder:row];
            break;
        }
    }
}

- (void)build:(const pulsa::tray::View&)view {
    // Reuse the controls for ordinary updates, including a change from open to close.
    NSArray<NSView*>* old = [_rows.subviews copy];
    CGFloat y = 8;
    NSUInteger index = 0;
    for (const auto& entry : view.menu) {
        NSView* row = index < old.count ? old[index] : nil;
        NSView* next;
        CGFloat height = 32;
        if (entry.separator) {
            NSBox* rule = [row isKindOfClass:NSBox.class] ? (NSBox*)row : [[NSBox alloc] init];
            rule.boxType = NSBoxSeparator;
            next = rule;
            height = 1;
            y += 5;
        } else if (entry.id.empty() && entry.switch_state == SwitchState::none) {
            NSTextField* label = [row isKindOfClass:NSTextField.class] ? (NSTextField*)row :
                [NSTextField labelWithString:@""];
            label.stringValue = ns(entry.label);
            label.font = index == 0 ? [NSFont boldSystemFontOfSize:14] : [NSFont systemFontOfSize:12];
            label.textColor = index == 0 ? NSColor.labelColor : NSColor.secondaryLabelColor;
            label.lineBreakMode = NSLineBreakByWordWrapping;
            label.maximumNumberOfLines = 0;
            label.preferredMaxLayoutWidth = NSWidth(_rows.bounds) - 36;
            height = label.fittingSize.height;
            y += 6;
            next = label;
        } else {
            PulsaRow* button = [row isKindOfClass:PulsaRow.class] ? (PulsaRow*)row : [[PulsaRow alloc] init];
            button.bordered = NO;
            button.focusRingType = NSFocusRingTypeExterior;
            button.panel = _panel;
            button.target = self;
            button.action = @selector(rowAction:);
            button.phase = _frame;
            [button update:entry];
            next = button;
        }
        const CGFloat margin = [next isKindOfClass:PulsaRow.class] ? 8 : 18;
        next.frame = NSMakeRect(margin, y, NSWidth(_rows.bounds) - margin * 2, height);
        next.autoresizingMask = NSViewWidthSizable;
        if (row == nil) {
            [_rows addSubview:next];
        } else if (next != row) {
            [_rows replaceSubview:row with:next];
        }
        y += height + (entry.separator ? 5 : entry.id.empty() ? 6 : 0);
        ++index;
    }
    while (index < old.count) {
        [old[index++] removeFromSuperview];
    }
    const CGFloat height = y + 8;
    if (NSHeight(_rows.frame) != height) {
        [_rows setFrameSize:NSMakeSize(NSWidth(_rows.bounds), height)];
        _panel.contentSize = NSMakeSize(344, std::min(height, 450.0));
    }
    if (_trace.empty()) {
        return;
    }
    // Read back the live controls without opening the panel or requiring accessibility permission.
    [self trace:NSHeight(_rows.frame) > _panel.contentSize.height ? "panel: scrollable" : "panel: fits"];
    NSImage* image = _item.button.image;
    [self trace:std::string{"icon: "} + std::string{pulsa::tray::to_string(view.icon)} + " template=" +
                (image.isTemplate ? "1" : "0") + " pixels=" + std::to_string(image.representations.firstObject.pixelsWide) +
                "," + std::to_string(image.representations.lastObject.pixelsWide) + " animated=" +
                (_animation.isValid ? "1" : "0")];
    for (NSView* row in _rows.subviews) {
        std::string line = "---";
        if ([row isKindOfClass:NSTextField.class]) {
            line = str(((NSTextField*)row).stringValue);
        } else if ([row isKindOfClass:PulsaRow.class]) {
            PulsaRow* button = (PulsaRow*)row;
            line = str(button.title);
            if (button.switchState != SwitchState::none) {
                line += button.switchState == SwitchState::on ? " [on" :
                        button.switchState == SwitchState::off ? " [off" :
                        button.switchState == SwitchState::busy ? " [busy" : " [neutral";
                line += button.enabled && button.action == @selector(rowAction:) ? " enabled]" : " disabled]";
                if (button.progress.length) {
                    line += " " + str(button.progress);
                }
            }
        }
        [self trace:"menu: " + line];
    }
    [self trace:"menu-end"];
}

- (void)rowAction:(PulsaRow*)button {
    if (button.enabled) {
        [self choose:str(button.command)];
    }
}

- (void)openProject:(id)sender {
    [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:ns(pulsa::kProjectUrl)]];
}

- (void)showAbout {
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = ns(pulsa::kAppTitle);
    alert.informativeText = ns(pulsa::kCopyright);
    NSButton* link = [NSButton buttonWithTitle:ns(pulsa::kProjectUrl) target:self action:@selector(openProject:)];
    link.bordered = NO;
    link.attributedTitle = [[NSAttributedString alloc] initWithString:link.title
        attributes:@{NSForegroundColorAttributeName: NSColor.linkColor,
                     NSUnderlineStyleAttributeName: @(NSUnderlineStyleSingle)}];
    [link sizeToFit];
    alert.accessoryView = link;
    [alert addButtonWithTitle:@"OK"];
    [NSApp activate];
    [alert runModal];
}

- (void)choose:(const std::string&)id {
    if (!id.starts_with("open:") && !id.starts_with("close:")) {
        [_panel close];
    }
    if (id == "quit") {
        [NSApp terminate:nil];
        return;
    }
    if (id == "settings") {
        [self openSettings];
        return;
    }
    if (id == "about") {
        [self showAbout];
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
