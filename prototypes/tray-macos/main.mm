// Pulsa tray prototype for macOS, Apple silicon only.
//
// This is a prototype, not product code. It answers one question of the design
// document (section 4.2): does a thin native backend on NSStatusItem give Pulsa
// the menu bar item it needs, in one Objective-C++ file and without privileges?
//
// It sends no packet. The sites are invented and their states are simulated.

#import <AppKit/AppKit.h>
#import <Network/Network.h>

#include <mach-o/dyld.h>
#include <net/route.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr NSTimeInterval kStateTick = 0.25;
constexpr NSTimeInterval kNetworkQuiet = 1.5;

constexpr NSInteger kTagQuit = 1;
constexpr NSInteger kTagAddSite = 2;
constexpr NSInteger kTagRemoveSite = 3;
constexpr NSInteger kTagSimulateNetwork = 4;
constexpr NSInteger kTagSettings = 5;
constexpr NSInteger kTagSiteBase = 100;
constexpr NSInteger kActionsPerSite = 8;

enum class Action : NSInteger { Open = 0, Close = 1, KnockAgain = 2, Check = 3 };
enum class SiteState { Unknown, Closed, Knocking, Verifying, Open };
enum class IconState { Unknown, Closed, Busy, Open };

struct Site {
    std::string name;
    SiteState state = SiteState::Unknown;
    SiteState target = SiteState::Unknown;
    int ticks_left = 0;
};

FILE* g_log = nullptr;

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

bool is_busy(SiteState state) { return state == SiteState::Knocking || state == SiteState::Verifying; }

NSString* ns(std::string_view text) {
    return [[NSString alloc] initWithBytes:text.data() length:text.size() encoding:NSUTF8StringEncoding];
}

std::string str(NSString* text) { return text == nil ? std::string{} : std::string(text.UTF8String); }

// A template image: the system tints it for the light and the dark menu bar, so the
// four states can differ in shape only. The handler draws at whatever scale is asked.
NSImage* make_icon(IconState state) {
    NSImage* image = [NSImage imageWithSize:NSMakeSize(18, 18)
                                    flipped:NO
                             drawingHandler:^BOOL(NSRect bounds) {
                                 const NSRect box = NSInsetRect(bounds, 2.5, 2.5);
                                 const NSPoint centre = NSMakePoint(NSMidX(box), NSMidY(box));
                                 const CGFloat radius = NSWidth(box) / 2;
                                 [[NSColor blackColor] set];
                                 switch (state) {
                                     case IconState::Open: [[NSBezierPath bezierPathWithOvalInRect:box] fill]; break;
                                     case IconState::Closed: {
                                         NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(box, 1.1, 1.1)];
                                         ring.lineWidth = 2.2;
                                         [ring stroke];
                                         break;
                                     }
                                     case IconState::Busy: {
                                         NSBezierPath* pie = [NSBezierPath bezierPath];
                                         [pie moveToPoint:centre];
                                         [pie appendBezierPathWithArcWithCenter:centre radius:radius startAngle:90 endAngle:360];
                                         [pie closePath];
                                         [pie fill];
                                         break;
                                     }
                                     case IconState::Unknown: {
                                         NSBezierPath* ring = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(box, 0.8, 0.8)];
                                         ring.lineWidth = 1.6;
                                         [ring stroke];
                                         const NSRect dot = NSMakeRect(centre.x - 2, centre.y - 2, 4, 4);
                                         [[NSBezierPath bezierPathWithOvalInRect:dot] fill];
                                         break;
                                     }
                                 }
                                 return YES;
                             }];
    [image setTemplate:YES];  // "template" is a C++ keyword, so no dot syntax here
    return image;
}

// Writes the four states at 1x and 2x on a light and a dark bar, tinted as the
// system would tint a template image, so they can be looked at.
bool write_icon_sheet(const char* file) {
    constexpr int cell = 40;
    constexpr int columns = 4;
    constexpr int rows = 4;  // light 1x, light 2x, dark 1x, dark 2x
    NSBitmapImageRep* sheet = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                                                                      pixelsWide:cell * columns
                                                                      pixelsHigh:cell * rows
                                                                   bitsPerSample:8
                                                                 samplesPerPixel:4
                                                                        hasAlpha:YES
                                                                        isPlanar:NO
                                                                  colorSpaceName:NSCalibratedRGBColorSpace
                                                                     bytesPerRow:0
                                                                    bitsPerPixel:0];
    NSGraphicsContext* context = [NSGraphicsContext graphicsContextWithBitmapImageRep:sheet];
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = context;
    for (int row = 0; row < rows; ++row) {
        const bool dark = row >= 2;
        const CGFloat scale = (row % 2 == 0) ? 1 : 2;
        const CGFloat y = cell * (rows - 1 - row);
        [(dark ? [NSColor colorWithWhite:0.13 alpha:1] : [NSColor colorWithWhite:0.95 alpha:1]) set];
        NSRectFill(NSMakeRect(0, y, cell * columns, cell));
        for (int column = 0; column < columns; ++column) {
            const CGFloat side = 18 * scale;
            const NSRect target = NSMakeRect(column * cell + (cell - side) / 2, y + (cell - side) / 2, side, side);
            NSImage* icon = make_icon(static_cast<IconState>(column));
            NSImage* tinted = [NSImage imageWithSize:target.size
                                             flipped:NO
                                      drawingHandler:^BOOL(NSRect bounds) {
                                          [icon drawInRect:bounds];
                                          [(dark ? [NSColor whiteColor] : [NSColor blackColor]) set];
                                          NSRectFillUsingOperation(bounds, NSCompositingOperationSourceIn);
                                          return YES;
                                      }];
            [tinted drawInRect:target];
        }
    }
    [NSGraphicsContext restoreGraphicsState];
    NSData* png = [sheet representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    return [png writeToFile:ns(file) atomically:YES];
}

// True when Xcode's Main Thread Checker was injected into this process, as check.sh does.
bool main_thread_checker_loaded() {
    for (uint32_t i = 0; i < _dyld_image_count(); ++i) {
        const char* name = _dyld_get_image_name(i);
        if (name != nullptr && std::strstr(name, "MainThreadChecker") != nullptr) return true;
    }
    return false;
}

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

@interface TrayController : NSObject <NSApplicationDelegate, NSMenuDelegate>
- (instancetype)initWithSites:(std::vector<Site>)sites controlPath:(std::string)controlPath;
- (void)useSitesFile:(std::string)file settingsApp:(std::string)app arguments:(std::vector<std::string>)arguments;
@end

@implementation TrayController {
    std::vector<Site> _sites;
    std::string _controlPath;
    NSStatusItem* _item;
    NSMenu* _menu;
    NSTimer* _stateTimer;
    NSTimer* _quietTimer;
    IconState _shownIcon;
    std::string _shownTip;
    BOOL _shownOnce;
    int _rawNetworkEvents;
    int _ignoredRouteMessages;
    int _pathUpdates;
    std::string _pathSignature;
    int _nextDemoSite;
    nw_path_monitor_t _pathMonitor;
    dispatch_source_t _routeSource;
    dispatch_source_t _controlSource;
    std::string _sitesFile;
    std::string _settingsApp;
    std::vector<std::string> _settingsArguments;
    NSRunningApplication* _settings;
}

- (instancetype)initWithSites:(std::vector<Site>)sites controlPath:(std::string)controlPath {
    self = [super init];
    if (self != nil) {
        _sites = std::move(sites);
        _controlPath = std::move(controlPath);
        _nextDemoSite = 1;
    }
    return self;
}

- (void)useSitesFile:(std::string)file settingsApp:(std::string)app arguments:(std::vector<std::string>)arguments {
    _sitesFile = std::move(file);
    _settingsApp = std::move(app);
    _settingsArguments = std::move(arguments);
}

// --- application ---------------------------------------------------------------

- (void)applicationDidFinishLaunching:(NSNotification*)notification {
    log_line(std::format("start: root={} policy={} main_thread_checker={}", geteuid() == 0 || getuid() == 0 ? 1 : 0,
                         NSApp.activationPolicy == NSApplicationActivationPolicyAccessory ? "accessory" : "other",
                         main_thread_checker_loaded() ? 1 : 0));

    _item = [[NSStatusBar systemStatusBar] statusItemWithLength:NSSquareStatusItemLength];
    _menu = [[NSMenu alloc] initWithTitle:@"Pulsa"];
    _menu.delegate = self;
    _menu.autoenablesItems = NO;
    // With a menu attached, any click on the item opens it: the one interaction all systems share.
    _item.menu = _menu;
    [self refresh];
    log_line(std::format("item: created button={}", _item.button != nil ? 1 : 0));

    [self startMonitors];
    [self startControl];
    [[[NSWorkspace sharedWorkspace] notificationCenter] addObserver:self
                                                           selector:@selector(applicationEnded:)
                                                               name:NSWorkspaceDidTerminateApplicationNotification
                                                             object:nil];
    [self performSelector:@selector(report) withObject:nil afterDelay:1.0 inModes:@[ NSRunLoopCommonModes ]];
}

- (void)applicationWillTerminate:(NSNotification*)notification {
    [[NSStatusBar systemStatusBar] removeStatusItem:_item];
    if (!_controlPath.empty()) unlink(_controlPath.c_str());
    log_line("stop: item removed");
}

// --- the status item -------------------------------------------------------------

- (IconState)aggregateIcon {
    bool anyOpen = false;
    bool anyUnknown = false;
    for (const Site& site : _sites) {
        if (is_busy(site.state)) return IconState::Busy;
        anyOpen = anyOpen || site.state == SiteState::Open;
        anyUnknown = anyUnknown || site.state == SiteState::Unknown;
    }
    if (anyOpen) return IconState::Open;
    if (anyUnknown || _sites.empty()) return IconState::Unknown;
    return IconState::Closed;
}

- (std::string)summary {
    int open = 0;
    int closed = 0;
    int unknown = 0;
    int busy = 0;
    for (const Site& site : _sites) {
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

- (void)refresh {
    const IconState icon = [self aggregateIcon];
    const std::string tip = [self summary];
    if (_shownOnce && icon == _shownIcon && tip == _shownTip) return;
    _shownOnce = YES;
    _shownIcon = icon;
    _shownTip = tip;
    _item.button.image = make_icon(icon);
    _item.button.toolTip = ns(tip);
    [_item.button setAccessibilityLabel:ns(tip)];
    log_line(std::format("icon: state={} template={} tip=\"{}\"", icon_name(icon), _item.button.image.isTemplate ? 1 : 0, tip));
}

- (void)report {
    NSWindow* window = _item.button.window;
    const NSRect frame = window.frame;
    const bool seen = (window.occlusionState & NSWindowOcclusionStateVisible) != 0;
    log_line(std::format("item: visible={} window={} x={:.0f} y={:.0f} w={:.0f} h={:.0f} on_screen={} shown={} scale={:.1f} appearance={}",
                         _item.visible ? 1 : 0, window != nil ? 1 : 0, frame.origin.x, frame.origin.y, frame.size.width, frame.size.height,
                         window.screen != nil ? 1 : 0, seen ? 1 : 0, window.backingScaleFactor,
                         str(_item.button.effectiveAppearance.name)));
    log_line(std::format("monitor: path_updates={} ignored_route_messages={}", _pathUpdates, _ignoredRouteMessages));
}

// --- sites, with simulated states ------------------------------------------------

- (void)armStateTimer {
    const bool busy = std::ranges::any_of(_sites, [](const Site& site) { return is_busy(site.state); });
    if (busy && _stateTimer == nil) {
        _stateTimer = [NSTimer timerWithTimeInterval:kStateTick target:self selector:@selector(tickStates) userInfo:nil repeats:YES];
        [[NSRunLoop mainRunLoop] addTimer:_stateTimer forMode:NSRunLoopCommonModes];
    } else if (!busy && _stateTimer != nil) {
        [_stateTimer invalidate];
        _stateTimer = nil;
    }
}

- (void)startAction:(Action)action onSite:(size_t)index {
    if (index >= _sites.size()) return;
    Site& site = _sites[index];
    if (is_busy(site.state)) return;
    switch (action) {
        case Action::Open:
        case Action::KnockAgain:
            site.target = SiteState::Open;
            site.state = SiteState::Knocking;
            break;
        case Action::Close:
            site.target = SiteState::Closed;
            site.state = SiteState::Knocking;
            break;
        case Action::Check:
            site.target = site.state == SiteState::Open ? SiteState::Open : SiteState::Closed;
            site.state = SiteState::Verifying;
            break;
    }
    site.ticks_left = 3;
    log_line(std::format("site: {} -> {}", site.name, state_name(site.state)));
    [self armStateTimer];
    [self refresh];
}

- (void)tickStates {
    for (Site& site : _sites) {
        if (!is_busy(site.state) || --site.ticks_left > 0) continue;
        if (site.state == SiteState::Knocking) {
            site.state = SiteState::Verifying;
            site.ticks_left = 3;
        } else {
            site.state = site.target;  // the simulated probe answered
        }
        log_line(std::format("site: {} -> {}", site.name, state_name(site.state)));
    }
    [self armStateTimer];
    [self refresh];
}

- (void)addSite:(std::string)name {
    if (name.empty()) name = std::format("demo-{}", _nextDemoSite++);
    log_line(std::format("sites: added {} (now {})", name, _sites.size() + 1));
    _sites.push_back(Site{.name = std::move(name)});
    [self refresh];
}

- (void)removeSite:(std::string_view)name {
    if (_sites.empty()) return;
    auto found = _sites.end() - 1;
    if (!name.empty()) {
        found = std::ranges::find_if(_sites, [name](const Site& site) { return site.name == name; });
        if (found == _sites.end()) return;
    }
    log_line(std::format("sites: removed {} (now {})", found->name, _sites.size() - 1));
    _sites.erase(found);
    [self armStateTimer];
    [self refresh];
}

- (void)forgetStates:(std::string_view)reason {
    for (Site& site : _sites) {
        site.state = SiteState::Unknown;
        site.ticks_left = 0;
    }
    log_line(std::format("sites: all unknown, reason={}", reason));
    [self armStateTimer];
    [self refresh];
}

// --- the settings program: a bundle of its own, started and waited for ---------------

- (void)reloadSites:(std::string_view)reason {
    std::vector<Site> next;
    int added = 0;
    for (const std::string& name : read_site_names(_sitesFile)) {
        const auto found = std::ranges::find_if(_sites, [&name](const Site& site) { return site.name == name; });
        if (found != _sites.end()) {
            next.push_back(*found);  // a site that stays keeps its state
        } else {
            next.push_back(Site{.name = name});
            ++added;
        }
    }
    const size_t removed = _sites.size() - (next.size() - static_cast<size_t>(added));
    _sites = std::move(next);
    log_line(std::format("sites: reloaded count={} added={} removed={} reason={}", _sites.size(), added, removed, reason));
    [self armStateTimer];
    [self refresh];
}

- (void)startSettings {
    NSURL* url = [NSURL fileURLWithPath:ns(_settingsApp)];
    if (![[NSFileManager defaultManager] fileExistsAtPath:url.path]) {
        log_line("settings: program not found");
        return;
    }
    // LaunchServices runs one copy of a bundle: asked again, it hands the request to the copy that runs.
    if (_settings != nil && !_settings.terminated) log_line("settings: already running, asked for its window");
    NSWorkspaceOpenConfiguration* configuration = [NSWorkspaceOpenConfiguration configuration];
    NSMutableArray<NSString*>* arguments = [NSMutableArray arrayWithObjects:@"--sites-file", ns(_sitesFile), nil];
    BOOL activate = YES;
    for (const std::string& argument : _settingsArguments) {
        [arguments addObject:ns(argument)];
        if (argument == "--no-activate") activate = NO;
    }
    configuration.arguments = arguments;
    configuration.activates = activate;
    configuration.addsToRecentItems = NO;
    [[NSWorkspace sharedWorkspace] openApplicationAtURL:url
                                          configuration:configuration
                                      completionHandler:^(NSRunningApplication* application, NSError* error) {
                                          dispatch_async(dispatch_get_main_queue(), ^{
                                              [self settingsStarted:application error:error];
                                          });
                                      }];
}

- (void)settingsStarted:(NSRunningApplication*)application error:(NSError*)error {
    if (application == nil) {
        log_line(std::format("settings: start failed error={}", static_cast<long>(error.code)));
        return;
    }
    if (_settings != nil && _settings.processIdentifier == application.processIdentifier) return;
    _settings = application;
    log_line("settings: started waiting=1");
}

- (void)applicationEnded:(NSNotification*)notification {
    NSRunningApplication* application = notification.userInfo[NSWorkspaceApplicationKey];
    if (_settings == nil || application.processIdentifier != _settings.processIdentifier) return;
    _settings = nil;
    log_line("settings: ended");
    [self reloadSites:"settings closed"];
}

// --- the menu, rebuilt from the sites each time it is about to open ---------------

- (NSMenuItem*)itemWithTitle:(NSString*)title tag:(NSInteger)tag {
    NSMenuItem* item = [[NSMenuItem alloc] initWithTitle:title action:@selector(menuAction:) keyEquivalent:@""];
    item.target = self;
    item.tag = tag;
    return item;
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
    if (menu != _menu) return;
    [menu removeAllItems];

    NSMenuItem* header = [[NSMenuItem alloc] initWithTitle:ns([self summary]) action:nil keyEquivalent:@""];
    header.enabled = NO;
    [menu addItem:header];
    [menu addItem:[NSMenuItem separatorItem]];

    for (size_t i = 0; i < _sites.size(); ++i) {
        const Site& site = _sites[i];
        const NSInteger base = kTagSiteBase + static_cast<NSInteger>(i) * kActionsPerSite;
        NSMenu* actions = [[NSMenu alloc] initWithTitle:ns(site.name)];
        actions.autoenablesItems = NO;
        if (is_busy(site.state)) {
            NSMenuItem* working = [[NSMenuItem alloc] initWithTitle:@"Working\u2026" action:nil keyEquivalent:@""];
            working.enabled = NO;
            [actions addItem:working];
        } else if (site.state == SiteState::Open) {
            [actions addItem:[self itemWithTitle:@"Close" tag:base + static_cast<NSInteger>(Action::Close)]];
            [actions addItem:[self itemWithTitle:@"Knock again" tag:base + static_cast<NSInteger>(Action::KnockAgain)]];
            [actions addItem:[self itemWithTitle:@"Check now" tag:base + static_cast<NSInteger>(Action::Check)]];
        } else {
            [actions addItem:[self itemWithTitle:@"Open" tag:base + static_cast<NSInteger>(Action::Open)]];
            [actions addItem:[self itemWithTitle:@"Check now" tag:base + static_cast<NSInteger>(Action::Check)]];
        }
        NSMenuItem* entry = [[NSMenuItem alloc] initWithTitle:ns(std::format("{}: {}", site.name, state_name(site.state)))
                                                       action:nil
                                                keyEquivalent:@""];
        entry.submenu = actions;
        [menu addItem:entry];
    }
    if (!_sites.empty()) [menu addItem:[NSMenuItem separatorItem]];

    NSMenu* prototype = [[NSMenu alloc] initWithTitle:@"Prototype"];
    prototype.autoenablesItems = NO;
    [prototype addItem:[self itemWithTitle:@"Add a site" tag:kTagAddSite]];
    NSMenuItem* remove = [self itemWithTitle:@"Remove the last site" tag:kTagRemoveSite];
    remove.enabled = !_sites.empty();
    [prototype addItem:remove];
    [prototype addItem:[self itemWithTitle:@"Simulate a network change" tag:kTagSimulateNetwork]];
    NSMenuItem* prototypeEntry = [[NSMenuItem alloc] initWithTitle:@"Prototype" action:nil keyEquivalent:@""];
    prototypeEntry.submenu = prototype;
    [menu addItem:prototypeEntry];
    [menu addItem:[self itemWithTitle:@"Settings\u2026" tag:kTagSettings]];
    [menu addItem:[self itemWithTitle:@"Quit" tag:kTagQuit]];
    log_line(std::format("menu: rebuilt sites={} main_thread={}", _sites.size(), NSThread.isMainThread ? 1 : 0));
}

- (void)menuWillOpen:(NSMenu*)menu {
    if (menu == _menu) log_line("menu: open");
}

- (void)menuDidClose:(NSMenu*)menu {
    if (menu == _menu) log_line("menu: closed");
}

- (void)menuAction:(NSMenuItem*)sender {
    const NSInteger tag = sender.tag;
    log_line(std::format("menu: command={} title=\"{}\"", tag, str(sender.title)));
    if (tag == kTagQuit) {
        [NSApp terminate:nil];
    } else if (tag == kTagAddSite) {
        [self addSite:{}];
    } else if (tag == kTagRemoveSite) {
        [self removeSite:{}];
    } else if (tag == kTagSimulateNetwork) {
        [self forgetStates:"simulated network change"];
    } else if (tag == kTagSettings) {
        [self startSettings];
    } else if (tag >= kTagSiteBase) {
        const NSInteger offset = tag - kTagSiteBase;
        [self startAction:static_cast<Action>(offset % kActionsPerSite) onSite:static_cast<size_t>(offset / kActionsPerSite)];
    }
}

- (void)openMenu {
    // What a click does: the button shows the attached menu and tracks it until it closes.
    [_item.button performClick:nil];
}

- (void)dumpMenu {
    [self menuNeedsUpdate:_menu];
    for (NSMenuItem* item in _menu.itemArray) {
        if (item.isSeparatorItem) {
            log_line("menu-item: ---");
            continue;
        }
        std::string line = str(item.title);
        if (item.submenu != nil) {
            line += " >";
            const char* separator = " ";
            for (NSMenuItem* child in item.submenu.itemArray) {
                line += separator + str(child.title);
                separator = ", ";
            }
        }
        log_line(std::format("menu-item: {}", line));
    }
    log_line("menu-item: end");
}

// Chooses an action of a site the way the menu would: through the item's target and action.
- (void)pick:(std::string_view)action onSite:(std::string_view)site {
    [self menuNeedsUpdate:_menu];
    const std::string prefix = std::string(site) + ":";
    for (NSMenuItem* item in _menu.itemArray) {
        if (item.submenu == nil || !str(item.title).starts_with(prefix)) continue;
        const NSInteger index = [item.submenu indexOfItemWithTitle:ns(action)];
        if (index >= 0) {
            [item.submenu performActionForItemAtIndex:index];
            return;
        }
    }
    log_line(std::format("pick: no entry \"{}\" on {}", action, site));
}

// --- network and power ---------------------------------------------------------------

- (void)rawNetworkEvent:(std::string_view)source {
    ++_rawNetworkEvents;
    log_line(std::format("monitor: raw event source={}", source));
    [_quietTimer invalidate];  // restarts the quiet period
    _quietTimer = [NSTimer timerWithTimeInterval:kNetworkQuiet target:self selector:@selector(networkQuiet) userInfo:nil repeats:NO];
    [[NSRunLoop mainRunLoop] addTimer:_quietTimer forMode:NSRunLoopCommonModes];
}

- (void)networkQuiet {
    _quietTimer = nil;
    log_line(std::format("monitor: network changed, {} raw events coalesced into one", _rawNetworkEvents));
    _rawNetworkEvents = 0;
    [self forgetStates:"network change"];
}

- (void)startMonitors {
    // Route A: the Network framework's path monitor.
    _pathMonitor = nw_path_monitor_create();
    nw_path_monitor_set_queue(_pathMonitor, dispatch_get_main_queue());
    __weak TrayController* weakSelf = self;
    nw_path_monitor_set_update_handler(_pathMonitor, ^(nw_path_t path) {
        TrayController* strongSelf = weakSelf;
        if (strongSelf == nil) return;
        // The monitor repeats itself, at start above all. Only a path that differs is an event.
        __block std::string interfaces;
        nw_path_enumerate_interfaces(path, ^bool(nw_interface_t interface) {
            interfaces += nw_interface_get_name(interface);
            interfaces += ',';
            return true;
        });
        const std::string signature = std::format("status={} ipv4={} ipv6={} interfaces={}", static_cast<int>(nw_path_get_status(path)),
                                                  nw_path_has_ipv4(path) ? 1 : 0, nw_path_has_ipv6(path) ? 1 : 0, interfaces);
        const bool first = strongSelf->_pathUpdates++ == 0;
        const bool changed = signature != strongSelf->_pathSignature;
        strongSelf->_pathSignature = signature;
        log_line(std::format("monitor: path {} first={} changed={}", signature, first ? 1 : 0, changed ? 1 : 0));
        if (!first && changed) [strongSelf rawNetworkEvent:"path"];
    });
    nw_path_monitor_start(_pathMonitor);

    // Route B: the routing socket, which the design names as the alternative. It must open without root.
    const int fd = socket(PF_ROUTE, SOCK_RAW, AF_UNSPEC);
    log_line(std::format("monitor: route socket opened={} root={}", fd >= 0 ? 1 : 0, geteuid() == 0 ? 1 : 0));
    if (fd >= 0) {
        _routeSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, static_cast<uintptr_t>(fd), 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(_routeSource, ^{
            TrayController* strongSelf = weakSelf;
            char buffer[2048];
            const ssize_t size = read(fd, buffer, sizeof(buffer));
            if (strongSelf == nil || size < static_cast<ssize_t>(sizeof(rt_msghdr))) return;
            const int type = reinterpret_cast<const rt_msghdr*>(buffer)->rtm_type;
            // Addresses and interface state are the signal; route and neighbour churn is noise.
            if (type == RTM_NEWADDR || type == RTM_DELADDR || type == RTM_IFINFO) {
                [strongSelf rawNetworkEvent:std::format("route type={}", type)];
            } else {
                ++strongSelf->_ignoredRouteMessages;
            }
        });
        dispatch_resume(_routeSource);
    }

    NSNotificationCenter* workspace = [[NSWorkspace sharedWorkspace] notificationCenter];
    [workspace addObserver:self selector:@selector(willSleep:) name:NSWorkspaceWillSleepNotification object:nil];
    [workspace addObserver:self selector:@selector(didWake:) name:NSWorkspaceDidWakeNotification object:nil];
    log_line("monitor: path monitor started, sleep and wake observed");
}

- (void)willSleep:(NSNotification*)notification {
    log_line("power: suspend");
}

- (void)didWake:(NSNotification*)notification {
    log_line("power: resume");
    [self forgetStates:"resume"];
}

// --- commands from a second instance, for scripted checks -------------------------------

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
    // Read off the main thread and hand over in the common modes, so a command
    // still arrives while the menu is open and tracking.
    _controlSource = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, static_cast<uintptr_t>(fd), 0,
                                            dispatch_get_global_queue(QOS_CLASS_UTILITY, 0));
    dispatch_source_set_event_handler(_controlSource, ^{
        char buffer[256];
        const ssize_t size = recv(fd, buffer, sizeof(buffer), 0);
        if (size <= 0) return;
        NSString* text = [[NSString alloc] initWithBytes:buffer length:static_cast<NSUInteger>(size) encoding:NSUTF8StringEncoding];
        [self performSelectorOnMainThread:@selector(runCommand:) withObject:text waitUntilDone:NO modes:@[ NSRunLoopCommonModes ]];
    });
    dispatch_resume(_controlSource);
    log_line("control: listening");
}

- (void)runCommand:(NSString*)command {
    const std::string text = str(command);
    const size_t space = text.find(' ');
    const std::string verb = text.substr(0, space);
    const std::string argument = space == std::string::npos ? std::string{} : text.substr(space + 1);
    log_line(std::format("command: {}", text));
    const auto indexOf = [self, &argument]() {
        const auto found = std::ranges::find_if(self->_sites, [&argument](const Site& site) { return site.name == argument; });
        return static_cast<size_t>(found - self->_sites.begin());
    };
    if (verb == "add") {
        [self addSite:argument];
    } else if (verb == "remove") {
        [self removeSite:argument];
    } else if (verb == "open") {
        [self startAction:Action::Open onSite:indexOf()];
    } else if (verb == "close") {
        [self startAction:Action::Close onSite:indexOf()];
    } else if (verb == "check") {
        [self startAction:Action::Check onSite:indexOf()];
    } else if (verb == "network") {
        [self forgetStates:"simulated network change"];
    } else if (verb == "menu") {
        [self performSelector:@selector(openMenu) withObject:nil afterDelay:0 inModes:@[ NSRunLoopCommonModes ]];
    } else if (verb == "endmenu") {
        [_menu cancelTracking];
    } else if (verb == "dump") {
        [self dumpMenu];
    } else if (verb == "pick") {
        // "pick <site> <entry title>"
        const size_t split = argument.find(' ');
        if (split != std::string::npos) [self pick:argument.substr(split + 1) onSite:argument.substr(0, split)];
    } else if (verb == "choose") {
        // "choose <entry title>": an entry of the menu itself, through its target and action.
        [self menuNeedsUpdate:_menu];
        const NSInteger index = [_menu indexOfItemWithTitle:ns(argument)];
        if (index >= 0) [_menu performActionForItemAtIndex:index];
    } else if (verb == "settings") {
        [self startSettings];
    } else if (verb == "report") {
        [self report];
    } else if (verb == "quit") {
        [NSApp terminate:nil];
    }
}

@end

int main(int argc, char** argv) {
    std::string logPath;
    std::string controlPath;
    std::string siteList = "home-ssh,lab-vpn,office";
    std::string sitesFile;
    std::string settingsApp;
    std::string settingsArguments;
    for (int i = 1; i < argc; ++i) {
        const std::string_view option = argv[i];
        if (option == "--send" && i + 2 < argc) return send_command(argv[i + 1], argv[i + 2]);
        if (option == "--render" && i + 1 < argc) {
            @autoreleasepool {
                return write_icon_sheet(argv[i + 1]) ? 0 : 1;
            }
        }
        if (option == "--log" && i + 1 < argc) logPath = argv[++i];
        if (option == "--control" && i + 1 < argc) controlPath = argv[++i];
        if (option == "--sites" && i + 1 < argc) siteList = argv[++i];
        if (option == "--sites-file" && i + 1 < argc) sitesFile = argv[++i];
        if (option == "--settings" && i + 1 < argc) settingsApp = argv[++i];
        if (option == "--settings-args" && i + 1 < argc) settingsArguments = argv[++i];
    }
    if (!logPath.empty()) g_log = std::fopen(logPath.c_str(), "a");

    std::vector<Site> sites;
    if (!sitesFile.empty()) {
        // With a sites file, the sites are the ones the settings prototype keeps in it.
        for (const std::string& name : read_site_names(sitesFile)) sites.push_back(Site{.name = name});
        log_line(std::format("sites: loaded count={} from the file", sites.size()));
    } else {
        size_t start = 0;
        while (start <= siteList.size()) {
            const size_t comma = std::min(siteList.find(',', start), siteList.size());
            if (comma > start) sites.push_back(Site{.name = siteList.substr(start, comma - start)});
            start = comma + 1;
        }
    }
    std::vector<std::string> extra;
    for (size_t start = 0; start <= settingsArguments.size();) {
        const size_t space = std::min(settingsArguments.find(' ', start), settingsArguments.size());
        if (space > start) extra.push_back(settingsArguments.substr(start, space - start));
        start = space + 1;
    }

    @autoreleasepool {
        NSApplication* application = [NSApplication sharedApplication];
        TrayController* controller = [[TrayController alloc] initWithSites:std::move(sites) controlPath:controlPath];
        // Without a path, the settings prototype is the bundle built beside this one, and the sites file lives there.
        NSString* builds = NSBundle.mainBundle.bundlePath.stringByDeletingLastPathComponent.stringByDeletingLastPathComponent
                               .stringByDeletingLastPathComponent;
        NSString* settingsBuild = [builds stringByAppendingPathComponent:@"settings-macos/build"];
        if (settingsApp.empty()) settingsApp = str([settingsBuild stringByAppendingPathComponent:@"PulsaSettingsPrototype.app"]);
        if (sitesFile.empty()) sitesFile = str([settingsBuild stringByAppendingPathComponent:@"sites.txt"]);
        [controller useSitesFile:sitesFile settingsApp:settingsApp arguments:std::move(extra)];
        application.delegate = controller;
        // The bundle also declares LSUIElement; this covers a run outside a bundle. No Dock icon either way.
        [application setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [application run];
    }
    return 0;
}
