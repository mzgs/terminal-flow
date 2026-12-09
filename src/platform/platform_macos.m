#import <Cocoa/Cocoa.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include "app_config.h"
#include "platform.h"
#include <libproc.h>
#include <mach-o/dyld.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool macos_settings_path(char *path, size_t capacity) {
    @autoreleasepool {
        NSURL *support = [[NSFileManager defaultManager] URLsForDirectory:NSApplicationSupportDirectory
                                                               inDomains:NSUserDomainMask].firstObject;
        NSString *name = NSBundle.mainBundle.infoDictionary[@"CFBundleName"];
        if (!name.length) name = @APP_NAME;
        if (!support || !name.length) return false;
        NSURL *folder = [support URLByAppendingPathComponent:name isDirectory:YES];
        NSURL *file = [folder URLByAppendingPathComponent:@"settings.json" isDirectory:NO];
        return [file getFileSystemRepresentation:path maxLength:capacity];
    }
}

int app_system_dark(void) {
    if (@available(macOS 10.14, *)) {
        @autoreleasepool {
            NSAppearance *appearance = NSApp ? [NSApp effectiveAppearance] : nil;
            if (appearance) {
                NSAppearanceName match = [appearance bestMatchFromAppearancesWithNames:@[
                    NSAppearanceNameAqua, NSAppearanceNameDarkAqua
                ]];
                return [match isEqualToString:NSAppearanceNameDarkAqua] ? 1 : 0;
            }
            NSString *style = [[NSUserDefaults standardUserDefaults] stringForKey:@"AppleInterfaceStyle"];
            return [style isEqualToString:@"Dark"] ? 1 : 0;
        }
    }
    return -1;
}

static bool macos_rect_visible_on_any_screen(NSRect frame) {
    /* Ensure the top titlebar band is reachable on at least one active display. */
    CGFloat bar_h = frame.size.height < 32.0 ? frame.size.height : 32.0;
    NSRect titlebar = NSMakeRect(frame.origin.x, NSMaxY(frame) - bar_h, frame.size.width, bar_h);
    for (NSScreen *screen in [NSScreen screens]) {
        NSRect visible = screen.visibleFrame;
        NSRect overlap = NSIntersectionRect(titlebar, visible);
        if (overlap.size.width >= 64.0 && overlap.size.height >= 16.0) return true;
    }
    return false;
}

bool app_window_is_normal(void *native_window, const char *backend) {
    if (!native_window || !backend || strcmp(backend, "cocoa") != 0) return true;
    @autoreleasepool {
        NSWindow *win = (__bridge NSWindow *)native_window;
        return !win.isMiniaturized;
    }
}

bool app_window_get_pos(void *native_window, const char *backend, int *x, int *y) {
    if (!native_window || !backend || !x || !y || strcmp(backend, "cocoa") != 0) return false;
    @autoreleasepool {
        NSWindow *win = (__bridge NSWindow *)native_window;
        if (win.isMiniaturized) return false;
        NSRect frame = win.frame;
        *x = (int)llround(frame.origin.x);
        *y = (int)llround(frame.origin.y);
        return true;
    }
}

bool app_window_get_bounds(void *native_window, const char *backend,
                           bool *fullscreen, bool *normal,
                           int *width, int *height,
                           bool *has_pos, int *x, int *y) {
    if (!native_window || !backend || strcmp(backend, "cocoa") != 0) return false;
    @autoreleasepool {
        NSWindow *win = (__bridge NSWindow *)native_window;
        bool fs = (win.styleMask & NSWindowStyleMaskFullScreen) != 0;
        bool norm = !win.isMiniaturized;
        NSRect frame = win.frame;
        NSRect content = [win contentRectForFrameRect:frame];
        if (fullscreen) *fullscreen = fs;
        if (normal) *normal = norm;
        if (width) *width = (int)llround(content.size.width);
        if (height) *height = (int)llround(content.size.height);
        if (has_pos) *has_pos = norm;
        if (x) *x = norm ? (int)llround(frame.origin.x) : 0;
        if (y) *y = norm ? (int)llround(frame.origin.y) : 0;
        return true;
    }
}

bool app_window_set_pos(void *native_window, const char *backend, int x, int y) {
    if (!native_window || !backend || strcmp(backend, "cocoa") != 0) return false;
    if (x < APP_WINDOW_POS_MIN || x > APP_WINDOW_POS_MAX ||
        y < APP_WINDOW_POS_MIN || y > APP_WINDOW_POS_MAX)
        return false;
    @autoreleasepool {
        NSWindow *win = (__bridge NSWindow *)native_window;
        NSRect frame = win.frame;
        frame.origin = NSMakePoint((CGFloat)x, (CGFloat)y);
        if (!macos_rect_visible_on_any_screen(frame)) return false;
        [win setFrameOrigin:frame.origin];
        return true;
    }
}

void app_window_center(void *native_window, const char *backend, int width, int height) {
    (void)width;
    (void)height;
    if (!native_window || !backend || strcmp(backend, "cocoa") != 0) return;
    @autoreleasepool {
        NSWindow *win = (__bridge NSWindow *)native_window;
        [win center];
    }
}

static void macos_layout_traffic_lights(NSWindow *win) {
    if (!win) return;
    if (win.styleMask & NSWindowStyleMaskFullScreen) return;
    NSButton *closeBtn = [win standardWindowButton:NSWindowCloseButton];
    NSButton *miniBtn  = [win standardWindowButton:NSWindowMiniaturizeButton];
    NSButton *zoomBtn  = [win standardWindowButton:NSWindowZoomButton];
    if (!closeBtn || !miniBtn || !zoomBtn) return;

    NSView *buttonContainer = closeBtn.superview;
    NSView *titlebarContainer = buttonContainer ? buttonContainer.superview : nil;
    if (!titlebarContainer) return;

    NSRect closeFrame = closeBtn.frame;
    NSRect miniFrame  = miniBtn.frame;
    CGFloat btnW = closeFrame.size.width;
    CGFloat btnH = closeFrame.size.height;
    CGFloat pad  = miniFrame.origin.x - closeFrame.origin.x - btnW;
    if (pad < 4.0 || pad > 20.0) pad = 8.0;

    /* Match Rust TerminalFlow: center the 14pt visual traffic light circle in the 48pt header. */
    CGFloat barH = 48.0;
    CGFloat by = (barH - 14.0) * 0.5;
    CGFloat containerH = btnH + by + by;
    CGFloat winH = win.frame.size.height;

    NSRect cf = titlebarContainer.frame;
    cf.size.height = containerH;
    cf.origin.y = winH - containerH;
    [titlebarContainer setFrame:cf];

    CGFloat x0 = 16.0;
    CGFloat x1 = x0 + btnW + pad;
    CGFloat x2 = x1 + btnW + pad;
    [closeBtn setFrameOrigin:NSMakePoint(x0, by)];
    [miniBtn  setFrameOrigin:NSMakePoint(x1, by)];
    [zoomBtn  setFrameOrigin:NSMakePoint(x2, by)];

    [titlebarContainer updateTrackingAreas];
    [closeBtn updateTrackingAreas];
    [miniBtn  updateTrackingAreas];
    [zoomBtn  updateTrackingAreas];
}

static NSRect macos_opaque_titlebar_rect(id self, SEL _cmd) {
    (void)_cmd;
    return [(NSView *)self bounds];
}

static BOOL macos_mouse_down_can_move_window(id self, SEL _cmd) {
    (void)self;
    (void)_cmd;
    return NO;
}

static void macos_claim_titlebar_drag(NSWindow *win) {
    if (!win || !win.contentView) return;
    static bool installed = false;
    if (installed) return;
    installed = true;
    /* Prevent AppKit's titlebar overlay from hijacking tab drag-to-reorder; empty header drags
     * explicitly call app_window_start_drag() -> performWindowDragWithEvent:. */
    Class cls = object_getClass(win.contentView);
    if (cls) {
        char opTypes[64], mvTypes[32];
        snprintf(opTypes, sizeof opTypes, "%s@:", @encode(NSRect));
        snprintf(mvTypes, sizeof mvTypes, "%s@:", @encode(BOOL));
        SEL opSel = NSSelectorFromString(@"_opaqueRectForWindowMoveWhenInTitlebar");
        class_replaceMethod(cls, opSel, (IMP)macos_opaque_titlebar_rect, opTypes);
        SEL mvSel = @selector(mouseDownCanMoveWindow);
        class_replaceMethod(cls, mvSel, (IMP)macos_mouse_down_can_move_window, mvTypes);
    }
}

void app_window_apply_metadata(void *native_window, const char *backend) {
    if (!native_window || !backend || strcmp(backend, "cocoa") != 0) return;
    @autoreleasepool {
        NSWindow *win = (__bridge NSWindow *)native_window;
        win.styleMask |= NSWindowStyleMaskFullSizeContentView;
        win.titlebarAppearsTransparent = YES;
        win.titleVisibility = NSWindowTitleHidden;
        win.movableByWindowBackground = NO;
        if (@available(macOS 11.0, *)) {
            win.titlebarSeparatorStyle = NSTitlebarSeparatorStyleNone;
        }
        macos_claim_titlebar_drag(win);
        macos_layout_traffic_lights(win);
        __weak NSWindow *weakWin = win;
        dispatch_async(dispatch_get_main_queue(), ^{
            macos_layout_traffic_lights(weakWin);
        });
    }
}

static char kMacOSAppearanceContext;

@interface AppWindowDelegateProxy : NSObject <NSWindowDelegate>
@property(nonatomic, weak) id<NSWindowDelegate> target;
@property(nonatomic, assign) bool (*onShouldClose)(void *user);
@property(nonatomic, assign) void *user;
@end

@implementation AppWindowDelegateProxy
- (BOOL)windowShouldClose:(NSWindow *)sender {
    if (self.onShouldClose && !self.onShouldClose(self.user)) {
        if (NSApp) {
            NSEvent *ev = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                             location:NSZeroPoint
                                        modifierFlags:0
                                            timestamp:0
                                         windowNumber:0
                                              context:nil
                                              subtype:0
                                                data1:0
                                                data2:0];
            if (ev) [NSApp postEvent:ev atStart:NO];
        }
        return NO;
    }
    id<NSWindowDelegate> t = self.target;
    if (t && [t respondsToSelector:@selector(windowShouldClose:)]) {
        return [t windowShouldClose:sender];
    }
    return YES;
}

- (BOOL)respondsToSelector:(SEL)aSelector {
    if (aSelector == @selector(windowShouldClose:)) return YES;
    return [super respondsToSelector:aSelector] || [self.target respondsToSelector:aSelector];
}

- (id)forwardingTargetForSelector:(SEL)aSelector {
    id<NSWindowDelegate> t = self.target;
    if (t && [t respondsToSelector:aSelector]) return t;
    return [super forwardingTargetForSelector:aSelector];
}
@end

@interface AppWindowObserver : NSObject
@property(nonatomic, assign) app_window_hooks hooks;
@property(nonatomic, assign) bool observingAppearance;
@property(nonatomic, weak) NSWindow *observedWindow;
@property(nonatomic, strong) AppWindowDelegateProxy *delegateProxy;
- (void)detach;
- (void)windowDidMove:(NSNotification *)note;
- (void)windowWillClose:(NSNotification *)note;
@end

@implementation AppWindowObserver
- (void)detach {
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    if (self.delegateProxy) {
        NSWindow *win = self.observedWindow;
        if (win && win.delegate == self.delegateProxy) {
            win.delegate = self.delegateProxy.target;
        }
        self.delegateProxy.onShouldClose = NULL;
        self.delegateProxy.user = NULL;
        self.delegateProxy = nil;
    }
    self.observedWindow = nil;
    if (self.observingAppearance && NSApp) {
        [NSApp removeObserver:self
                   forKeyPath:@"effectiveAppearance"
                      context:&kMacOSAppearanceContext];
        self.observingAppearance = false;
    }
    memset(&_hooks, 0, sizeof _hooks);
}

- (void)windowDidMove:(NSNotification *)note {
    (void)note;
    if (_hooks.on_moved) {
        _hooks.on_moved(_hooks.user);
    }
}

- (void)windowDidResize:(NSNotification *)note {
    (void)note;
    if (self.observedWindow) {
        macos_layout_traffic_lights(self.observedWindow);
        __weak NSWindow *weakWin = self.observedWindow;
        dispatch_async(dispatch_get_main_queue(), ^{
            macos_layout_traffic_lights(weakWin);
        });
    }
}

- (void)windowWillClose:(NSNotification *)note {
    (void)note;
    void (*on_closing)(void *) = _hooks.on_closing;
    void *user = _hooks.user;
    _hooks.on_closing = NULL;
    if (on_closing) {
        on_closing(user);
    }
}

- (void)observeValueForKeyPath:(NSString *)keyPath
                      ofObject:(id)object
                        change:(NSDictionary<NSKeyValueChangeKey, id> *)change
                       context:(void *)context {
    if (context != &kMacOSAppearanceContext) {
        [super observeValueForKeyPath:keyPath ofObject:object change:change context:context];
        return;
    }
    void (^notify)(void) = ^{
        if (self->_hooks.on_theme_changed) {
            self->_hooks.on_theme_changed(self->_hooks.user);
        }
        if (NSApp) {
            NSEvent *ev = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                             location:NSZeroPoint
                                        modifierFlags:0
                                            timestamp:0
                                         windowNumber:0
                                              context:nil
                                              subtype:0
                                                data1:0
                                                data2:0];
            if (ev) [NSApp postEvent:ev atStart:NO];
        }
    };
    if ([NSThread isMainThread]) notify();
    else dispatch_async(dispatch_get_main_queue(), notify);
}

- (void)dealloc {
    [self detach];
}
@end

static AppWindowObserver *g_window_observer;

void app_window_set_hooks(void *native_window, const char *backend, const app_window_hooks *hooks) {
    @autoreleasepool {
        if (g_window_observer) {
            [g_window_observer detach];
            g_window_observer = nil;
        }
        if (!native_window || !backend || !hooks || strcmp(backend, "cocoa") != 0) return;

        NSWindow *win = (__bridge NSWindow *)native_window;
        AppWindowObserver *obs = [[AppWindowObserver alloc] init];
        obs.hooks = *hooks;
        obs.observedWindow = win;
        if (hooks->on_should_close) {
            AppWindowDelegateProxy *proxy = [[AppWindowDelegateProxy alloc] init];
            proxy.target = win.delegate;
            proxy.onShouldClose = hooks->on_should_close;
            proxy.user = hooks->user;
            win.delegate = proxy;
            obs.delegateProxy = proxy;
        }

        NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
        [nc addObserver:obs selector:@selector(windowDidMove:)
                   name:NSWindowDidMoveNotification object:win];
        [nc addObserver:obs selector:@selector(windowDidResize:)
                   name:NSWindowDidResizeNotification object:win];
        [nc addObserver:obs selector:@selector(windowDidResize:)
                   name:NSWindowDidEndLiveResizeNotification object:win];
        [nc addObserver:obs selector:@selector(windowDidResize:)
                   name:NSWindowDidBecomeKeyNotification object:win];
        [nc addObserver:obs selector:@selector(windowDidResize:)
                   name:NSWindowDidResignKeyNotification object:win];
        [nc addObserver:obs selector:@selector(windowDidResize:)
                   name:NSWindowDidChangeOcclusionStateNotification object:win];
        [nc addObserver:obs selector:@selector(windowDidResize:)
                   name:NSWindowDidExposeNotification object:win];
        [nc addObserver:obs selector:@selector(windowDidResize:)
                   name:NSWindowWillExitFullScreenNotification object:win];
        [nc addObserver:obs selector:@selector(windowDidResize:)
                   name:NSWindowDidExitFullScreenNotification object:win];
        [nc addObserver:obs selector:@selector(windowWillClose:)
                   name:NSWindowWillCloseNotification object:win];
        if (@available(macOS 10.14, *)) {
            if (NSApp && hooks->on_theme_changed) {
                [NSApp addObserver:obs
                        forKeyPath:@"effectiveAppearance"
                           options:0
                           context:&kMacOSAppearanceContext];
                obs.observingAppearance = true;
            }
        }
        g_window_observer = obs;
    }
}

void app_platform_shutdown(void) {
    @autoreleasepool {
        if (g_window_observer) {
            [g_window_observer detach];
            g_window_observer = nil;
        }
    }
}

void app_window_set_dark(void *native_window, const char *backend, bool dark) {
    if (!native_window || !backend || strcmp(backend, "cocoa") != 0) return;
    if (@available(macOS 10.14, *)) {
        @autoreleasepool {
            NSWindow *win = (__bridge NSWindow *)native_window;
            NSAppearanceName desired = dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua;
            if (![win.appearance.name isEqualToString:desired]) {
                win.appearance = [NSAppearance appearanceNamed:desired];
                macos_layout_traffic_lights(win);
            }
        }
    }
}

void app_window_set_bg(void *native_window, const char *backend, uint8_t r, uint8_t g, uint8_t b) {
    if (!native_window || !backend || strcmp(backend, "cocoa") != 0) return;
    static void *last_win = NULL;
    static uint32_t last_rgb = 0xffffffffu;
    uint32_t rgb = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    if (native_window == last_win && rgb == last_rgb) return;
    @autoreleasepool {
        NSWindow *win = (__bridge NSWindow *)native_window;
        win.backgroundColor = [NSColor colorWithSRGBRed:r / 255.0
                                                  green:g / 255.0
                                                   blue:b / 255.0
                                                  alpha:1.0];
    }
    last_win = native_window;
    last_rgb = rgb;
}

static void macos_set_err(char *err, size_t err_cap, const char *msg) {
    if (!err || err_cap == 0) return;
    snprintf(err, err_cap, "%s", msg ? msg : "Unknown error.");
}

static const char *macos_release_arch(void) {
#if defined(__aarch64__) || defined(__arm64__)
    return "arm64";
#elif defined(__x86_64__)
    return "x64";
#else
    return NULL;
#endif
}

bool app_os_info(char *out, size_t capacity) {
    if (!out || capacity == 0) return false;
    @autoreleasepool {
        NSOperatingSystemVersion v = NSProcessInfo.processInfo.operatingSystemVersion;
        const char *arch = macos_release_arch();
        int n = snprintf(out, capacity, "macOS %ld.%ld.%ld (%s)",
                         (long)v.majorVersion, (long)v.minorVersion, (long)v.patchVersion,
                         arch ? arch : "unknown");
        return n > 0 && (size_t)n < capacity;
    }
}

static bool macos_url_fetch(NSURL *url, NSString *destPath,
                            NSTimeInterval reqTimeout, NSTimeInterval resTimeout,
                            app_updater_abort_fn should_abort, void *abort_user,
                            NSString **outFinalUrl, char *err, size_t err_cap) {
    if (should_abort && should_abort(abort_user)) {
        macos_set_err(err, err_cap, destPath ? "Update cancelled." : "Update check cancelled.");
        return false;
    }
    NSURLSessionConfiguration *cfg = [NSURLSessionConfiguration ephemeralSessionConfiguration];
    cfg.timeoutIntervalForRequest = reqTimeout;
    cfg.timeoutIntervalForResource = resTimeout;
    NSURLSession *session = [NSURLSession sessionWithConfiguration:cfg];

    NSMutableURLRequest *req = [NSMutableURLRequest requestWithURL:url];
    if (!destPath) req.HTTPMethod = @"HEAD";
    req.cachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    [req setValue:[NSString stringWithFormat:@"%s/%s", APP_NAME, APP_VERSION]
forHTTPHeaderField:@"User-Agent"];

    dispatch_semaphore_t sem = dispatch_semaphore_create(0);
    __block NSString *resolved = nil;
    __block NSString *errMsg = nil;
    void (^finish)(NSURL *, NSURLResponse *, NSError *) =
        ^(NSURL *location, NSURLResponse *response, NSError *error) {
        if (error) {
            errMsg = error.localizedDescription ?: (destPath ? @"Download failed." : @"Network error.");
        } else if (![response isKindOfClass:[NSHTTPURLResponse class]]) {
            errMsg = destPath ? @"Unexpected download response." : @"Unexpected server response.";
        } else {
            NSHTTPURLResponse *http = (NSHTTPURLResponse *)response;
            NSInteger code = http.statusCode;
            if (!destPath) {
                if (code < 200 || code >= 400) {
                    errMsg = [NSString stringWithFormat:@"Server returned HTTP %ld.", (long)code];
                } else {
                    resolved = http.URL.absoluteString;
                    if (!resolved.length) errMsg = @"Empty redirect response.";
                }
            } else if (code == 200 && location) {
                NSError *moveErr = nil;
                if (![[NSFileManager defaultManager] moveItemAtURL:location
                                                             toURL:[NSURL fileURLWithPath:destPath]
                                                             error:&moveErr]) {
                    errMsg = moveErr.localizedDescription ?: @"Could not save update archive.";
                }
            } else if (code == 404) {
                errMsg = @"No macOS update archive was found for this release.";
            } else {
                errMsg = [NSString stringWithFormat:@"Download failed (HTTP %ld).", (long)code];
            }
        }
        dispatch_semaphore_signal(sem);
    };

    NSURLSessionTask *task = destPath
        ? (NSURLSessionTask *)[session downloadTaskWithRequest:req completionHandler:finish]
        : (NSURLSessionTask *)[session dataTaskWithRequest:req
                                         completionHandler:^(NSData *data, NSURLResponse *r, NSError *e) {
              (void)data;
              finish(nil, r, e);
          }];
    [task resume];

    bool aborted = false;
    for (;;) {
        if (dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC)) == 0) break;
        if (!aborted && should_abort && should_abort(abort_user)) {
            aborted = true;
            [task cancel];
            [session invalidateAndCancel];
        }
    }
    if (!aborted) [session finishTasksAndInvalidate];

    if (aborted || (should_abort && should_abort(abort_user))) {
        macos_set_err(err, err_cap, destPath ? "Update cancelled." : "Update check cancelled.");
        return false;
    }
    if (errMsg) {
        macos_set_err(err, err_cap, errMsg.UTF8String);
        return false;
    }
    if (outFinalUrl) *outFinalUrl = resolved;
    return true;
}

bool app_http_resolve_redirect(const char *url, char *final_url, size_t capacity,
                               app_updater_abort_fn should_abort, void *abort_user,
                               char *err, size_t err_cap) {
    if (!url || !final_url || capacity == 0) {
        macos_set_err(err, err_cap, "Invalid update check request.");
        return false;
    }
    final_url[0] = '\0';
    @autoreleasepool {
        NSString *urlStr = [NSString stringWithUTF8String:url];
        NSURL *nsUrl = urlStr ? [NSURL URLWithString:urlStr] : nil;
        if (!nsUrl) {
            macos_set_err(err, err_cap, "Invalid update URL.");
            return false;
        }
        NSString *resolved = nil;
        if (!macos_url_fetch(nsUrl, nil, 15.0, 20.0, should_abort, abort_user, &resolved, err, err_cap)) {
            return false;
        }
        const char *utf8 = resolved.UTF8String;
        if (!utf8 || strlen(utf8) >= capacity) {
            macos_set_err(err, err_cap, "Resolved URL is too long.");
            return false;
        }
        snprintf(final_url, capacity, "%s", utf8);
        return true;
    }
}

bool app_updater_can_self_update(void) {
    if (!macos_release_arch()) return false;
    @autoreleasepool {
        NSString *bundlePath = NSBundle.mainBundle.bundlePath;
        if (!bundlePath.length || ![bundlePath hasSuffix:@".app"]) return false;
        if ([bundlePath rangeOfString:@"/AppTranslocation/"].location != NSNotFound) return false;
        NSString *parentDir = [bundlePath stringByDeletingLastPathComponent];
        if (!parentDir.length) return false;
        return access(parentDir.fileSystemRepresentation, W_OK) == 0 &&
               access(bundlePath.fileSystemRepresentation, W_OK) == 0;
    }
}

static bool macos_run_tool(NSString *launchPath, NSArray<NSString *> *args,
                           app_updater_abort_fn should_abort, void *abort_user,
                           const char *fail_msg, char *err, size_t err_cap) {
    NSTask *task = [[NSTask alloc] init];
    task.executableURL = [NSURL fileURLWithPath:launchPath];
    task.arguments = args;
    NSFileHandle *nullHandle = [NSFileHandle fileHandleWithNullDevice];
    task.standardOutput = nullHandle;
    task.standardError = nullHandle;
    bool ok = [task launchAndReturnError:nil];
    bool aborted = false;
    if (ok) {
        while ([task isRunning]) {
            if (!aborted && should_abort && should_abort(abort_user)) {
                aborted = true;
                [task terminate];
                break;
            }
            usleep(25000);
        }
        [task waitUntilExit];
        ok = !aborted && task.terminationReason == NSTaskTerminationReasonExit && task.terminationStatus == 0;
    }
    if (!ok && fail_msg) {
        macos_set_err(err, err_cap,
                      (aborted || (should_abort && should_abort(abort_user)))
                          ? "Update cancelled." : fail_msg);
    }
    return ok;
}

static NSString *macos_codesign_designated_req(NSString *bundlePath) {
    NSTask *task = [[NSTask alloc] init];
    task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/codesign"];
    task.arguments = @[ @"-d", @"-r", @"-", bundlePath ];
    NSPipe *outPipe = [NSPipe pipe];
    task.standardOutput = outPipe;
    task.standardError = [NSFileHandle fileHandleWithNullDevice];
    if (![task launchAndReturnError:nil]) return nil;
    NSData *data = [[outPipe fileHandleForReading] readDataToEndOfFile];
    [task waitUntilExit];
    if (task.terminationStatus != 0 || !data.length) return nil;
    NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
    for (NSString *line in [text componentsSeparatedByCharactersInSet:[NSCharacterSet newlineCharacterSet]]) {
        NSString *trimmed = [line stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        if (![trimmed hasPrefix:@"designated => "]) continue;
        NSString *req = [[trimmed substringFromIndex:14]
            stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceCharacterSet]];
        return req.length ? req : nil;
    }
    return nil;
}

bool macos_updater_verify_bundle_signature(const char *installed_bundle,
                                           const char *staged_bundle,
                                           bool *out_has_cert_identity,
                                           app_updater_abort_fn should_abort,
                                           void *abort_user,
                                           char *err, size_t err_cap) {
    if (out_has_cert_identity) *out_has_cert_identity = false;
    if (!installed_bundle || !installed_bundle[0] || !staged_bundle || !staged_bundle[0]) {
        macos_set_err(err, err_cap, "Downloaded app bundle failed code signature verification.");
        return false;
    }
    @autoreleasepool {
        NSFileManager *fm = [NSFileManager defaultManager];
        NSString *bundlePath = [fm stringWithFileSystemRepresentation:installed_bundle
                                                               length:strlen(installed_bundle)];
        NSString *stagedPath = [fm stringWithFileSystemRepresentation:staged_bundle
                                                               length:strlen(staged_bundle)];
        if (!bundlePath.length || !stagedPath.length) {
            macos_set_err(err, err_cap, "Downloaded app bundle failed code signature verification.");
            return false;
        }
        bool curSigned = macos_run_tool(@"/usr/bin/codesign",
                                        @[ @"--verify", @"--deep", @"--strict", bundlePath ],
                                        should_abort, abort_user, NULL, NULL, 0);
        if (should_abort && should_abort(abort_user)) {
            macos_set_err(err, err_cap, "Update cancelled.");
            return false;
        }
        if (!curSigned) return true;

        NSString *desigReq = macos_codesign_designated_req(bundlePath);
        BOOL hasCertIdentity = desigReq != nil &&
            ([desigReq rangeOfString:@"certificate"].location != NSNotFound ||
             [desigReq rangeOfString:@"anchor"].location != NSNotFound);
        if (out_has_cert_identity) *out_has_cert_identity = (bool)hasCertIdentity;
        /* codesign -R treats a bare argument as a file path; '=' marks an inline requirement. */
        NSArray<NSString *> *verifyArgs = hasCertIdentity
            ? @[ @"--verify", @"--deep", @"--strict", @"-R",
                 [@"=" stringByAppendingString:desigReq], stagedPath ]
            : @[ @"--verify", @"--deep", @"--strict", stagedPath ];
        return macos_run_tool(@"/usr/bin/codesign", verifyArgs, should_abort, abort_user,
                              "Downloaded app bundle failed code signature verification.",
                              err, err_cap);
    }
}

bool app_updater_install_release(const char *repo, const char *tag,
                                 char *relaunch_path, size_t relaunch_cap,
                                 app_updater_abort_fn should_abort, void *abort_user,
                                 char *err, size_t err_cap) {
    if (!repo || !tag || !app_updater_can_self_update()) {
        macos_set_err(err, err_cap, "In-place update is unavailable for this installation.");
        return false;
    }
    const char *slash = strchr(repo, '/');
    const char *arch = macos_release_arch();
    if (!slash || !slash[1] || !arch) {
        macos_set_err(err, err_cap, "Invalid repository or architecture.");
        return false;
    }

    @autoreleasepool {
        NSFileManager *fm = [NSFileManager defaultManager];
        NSString *bundlePath = NSBundle.mainBundle.bundlePath;
        NSString *parentDir = [bundlePath stringByDeletingLastPathComponent];
        NSString *bundleName = [bundlePath lastPathComponent];

        NSString *urlStr = [NSString stringWithFormat:
            @"https://github.com/%s/releases/download/%s/%s-%s-macos-%s.zip",
            repo, tag, slash + 1, tag, arch];
        NSURL *url = [NSURL URLWithString:urlStr];
        if (!url) {
            macos_set_err(err, err_cap, "Invalid release download URL.");
            return false;
        }

        NSString *tmpBase = NSTemporaryDirectory();
        if (!tmpBase.length) tmpBase = @"/tmp";
        char tmpTemplate[4096];
        int n = snprintf(tmpTemplate, sizeof tmpTemplate, "%s/app-update.XXXXXX", tmpBase.fileSystemRepresentation);
        if (n < 0 || (size_t)n >= sizeof tmpTemplate || !mkdtemp(tmpTemplate)) {
            macos_set_err(err, err_cap, "Could not create a temporary directory.");
            return false;
        }
        NSString *tmpDir = [fm stringWithFileSystemRepresentation:tmpTemplate length:strlen(tmpTemplate)];
        NSString *archivePath = [tmpDir stringByAppendingPathComponent:@"update.zip"];
        NSString *extractDir = [tmpDir stringByAppendingPathComponent:@"extract"];
        NSString *stagedPath = nil;
        bool ok = false;

        do {
            if (!macos_url_fetch(url, archivePath, 30.0, 180.0, should_abort, abort_user, NULL, err, err_cap)) {
                break;
            }
            if (![fm createDirectoryAtPath:extractDir withIntermediateDirectories:YES attributes:nil error:nil]) {
                macos_set_err(err, err_cap, "Could not prepare extraction directory.");
                break;
            }
            if (!macos_run_tool(@"/usr/bin/ditto", @[ @"-x", @"-k", archivePath, extractDir ],
                                should_abort, abort_user, "Could not extract update archive.", err, err_cap)) {
                break;
            }

            NSString *srcApp = nil;
            for (NSString *entry in [fm contentsOfDirectoryAtPath:extractDir error:nil]) {
                if (![entry hasSuffix:@".app"]) continue;
                NSString *candidate = [extractDir stringByAppendingPathComponent:entry];
                if ([fm fileExistsAtPath:[candidate stringByAppendingPathComponent:@"Contents/Info.plist"]]) {
                    srcApp = candidate;
                    break;
                }
            }
            if (!srcApp) {
                macos_set_err(err, err_cap, "Downloaded archive does not contain an app bundle.");
                break;
            }

            pid_t pid = getpid();
            stagedPath = [parentDir stringByAppendingPathComponent:
                [NSString stringWithFormat:@".%@.updating.%ld", bundleName, (long)pid]];
            NSString *backupPath = [parentDir stringByAppendingPathComponent:
                [NSString stringWithFormat:@".%@.backup.%ld", bundleName, (long)pid]];
            [fm removeItemAtPath:stagedPath error:nil];
            [fm removeItemAtPath:backupPath error:nil];

            if (!macos_run_tool(@"/usr/bin/ditto", @[ srcApp, stagedPath ],
                                should_abort, abort_user, "Could not stage updated app bundle.", err, err_cap)) {
                break;
            }
            /* Verify staged bundle matches the installed bundle's signing identity before stripping quarantine. */
            bool hasCertIdentity = false;
            if (!macos_updater_verify_bundle_signature(bundlePath.fileSystemRepresentation,
                                                       stagedPath.fileSystemRepresentation,
                                                       &hasCertIdentity,
                                                       should_abort, abort_user, err, err_cap)) {
                break;
            }
            if (hasCertIdentity) {
                (void)macos_run_tool(@"/usr/bin/xattr", @[ @"-dr", @"com.apple.quarantine", stagedPath ],
                                     should_abort, abort_user, NULL, NULL, 0);
            }

            if (should_abort && should_abort(abort_user)) {
                macos_set_err(err, err_cap, "Update cancelled.");
                break;
            }

            const char *curFs = bundlePath.fileSystemRepresentation;
            const char *stagedFs = stagedPath.fileSystemRepresentation;
            const char *backupFs = backupPath.fileSystemRepresentation;
            if (rename(curFs, backupFs) != 0) {
                macos_set_err(err, err_cap, "Could not replace the installed app bundle.");
                break;
            }
            if (rename(stagedFs, curFs) != 0) {
                (void)rename(backupFs, curFs);
                macos_set_err(err, err_cap, "Could not move the updated app bundle into place.");
                break;
            }
            stagedPath = nil;
            [fm removeItemAtPath:backupPath error:nil];

            if (relaunch_path && relaunch_cap > 0) {
                if (![bundlePath getFileSystemRepresentation:relaunch_path maxLength:relaunch_cap]) {
                    relaunch_path[0] = '\0';
                }
            }
            ok = true;
        } while (0);

        if (stagedPath) [fm removeItemAtPath:stagedPath error:nil];
        [fm removeItemAtPath:tmpDir error:nil];
        return ok;
    }
}

/* ------------------------------------------------------------------------ */
/* TerminalFlow OS helpers: dirs, procinfo, resources, URL scheme           */
/* ------------------------------------------------------------------------ */

bool app_home_dir(char *out, size_t capacity) {
    if (!out || capacity == 0) return false;
    const char *home = getenv("HOME");
    if (home && home[0]) {
        int n = snprintf(out, capacity, "%s", home);
        return n > 0 && (size_t)n < capacity;
    }
    @autoreleasepool {
        NSString *ns = NSHomeDirectory();
        if (!ns.length) return false;
        return [ns getFileSystemRepresentation:out maxLength:capacity];
    }
}

bool app_downloads_dir(char *out, size_t capacity) {
    if (!out || capacity == 0) return false;
    @autoreleasepool {
        NSURL *u = [[NSFileManager defaultManager] URLsForDirectory:NSDownloadsDirectory
                                                          inDomains:NSUserDomainMask].firstObject;
        if (u && [u getFileSystemRepresentation:out maxLength:capacity]) return true;
    }
    char home[4096];
    if (!app_home_dir(home, sizeof home)) return false;
    int n = snprintf(out, capacity, "%s/Downloads", home);
    return n > 0 && (size_t)n < capacity;
}

bool app_expand_tilde(const char *path, char *out, size_t capacity) {
    if (!path || !out || capacity == 0) return false;
    if (path[0] == '~' && (path[1] == '\0' || path[1] == '/')) {
        char home[4096];
        if (!app_home_dir(home, sizeof home)) return false;
        int n = snprintf(out, capacity, "%s%s", home, path + 1);
        return n > 0 && (size_t)n < capacity;
    }
    int n = snprintf(out, capacity, "%s", path);
    return n >= 0 && (size_t)n < capacity;
}

bool app_is_directory(const char *path) {
    if (!path || !path[0]) return false;
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

bool app_is_regular_file(const char *path) {
    if (!path || !path[0]) return false;
    struct stat st;
    return lstat(path, &st) == 0 && S_ISREG(st.st_mode);
}

bool app_process_cwd(int pid, char *out, size_t capacity) {
    if (pid <= 0 || !out || capacity == 0) return false;
    struct proc_vnodepathinfo vpi;
    int ret = proc_pidinfo(pid, PROC_PIDVNODEPATHINFO, 0, &vpi, (int)sizeof vpi);
    if (ret <= 0 || vpi.pvi_cdir.vip_path[0] == '\0') return false;
    int n = snprintf(out, capacity, "%s", vpi.pvi_cdir.vip_path);
    return n > 0 && (size_t)n < capacity;
}

bool app_process_exe_name(int pid, char *out, size_t capacity) {
    if (pid <= 0 || !out || capacity == 0) return false;
    char buf[PROC_PIDPATHINFO_MAXSIZE];
    int ret = proc_pidpath(pid, buf, (uint32_t)sizeof buf);
    if (ret <= 0) return false;
    const char *base = strrchr(buf, '/');
    base = base ? base + 1 : buf;
    int n = snprintf(out, capacity, "%s", base);
    return n > 0 && (size_t)n < capacity;
}

bool app_executable_path(char *out, size_t capacity) {
    if (!out || capacity == 0) return false;
    uint32_t sz = (uint32_t)capacity;
    if (_NSGetExecutablePath(out, &sz) == 0) return true;
    return false;
}

bool app_resource_path(const char *rel, char *out, size_t capacity) {
    if (!rel || !rel[0] || !out || capacity == 0) return false;
    @autoreleasepool {
        NSString *resDir = NSBundle.mainBundle.resourcePath;
        if (resDir.length) {
            NSString *cand = [resDir stringByAppendingPathComponent:[NSString stringWithUTF8String:rel]];
            if ([[NSFileManager defaultManager] fileExistsAtPath:cand]) {
                return [cand getFileSystemRepresentation:out maxLength:capacity];
            }
        }
    }
#ifdef APP_RESOURCE_DIR
    int n = snprintf(out, capacity, "%s/%s", APP_RESOURCE_DIR, rel);
    if (n > 0 && (size_t)n < capacity && access(out, R_OK) == 0) return true;
#endif
    int n2 = snprintf(out, capacity, "resources/%s", rel);
    if (n2 > 0 && (size_t)n2 < capacity && access(out, R_OK) == 0) return true;
    out[0] = '\0';
    return false;
}

void app_activate_window(void *native_window, const char *backend) {
    (void)backend;
    @autoreleasepool {
        [NSApp activateIgnoringOtherApps:YES];
        if (native_window) {
            NSWindow *win = (__bridge NSWindow *)native_window;
            [win makeKeyAndOrderFront:nil];
        }
    }
}

void app_window_start_drag(void *native_window, const char *backend) {
    if (!native_window || !backend || strcmp(backend, "cocoa") != 0) return;
    @autoreleasepool {
        NSWindow *win = (__bridge NSWindow *)native_window;
        NSEvent *ev = [NSApp currentEvent];
        if (win && ev &&
            (ev.type == NSEventTypeLeftMouseDown || ev.type == NSEventTypeLeftMouseDragged)) {
            [win performWindowDragWithEvent:ev];
        }
    }
}

enum { TF_URL_QUEUE_CAP = 16 };
static pthread_mutex_t g_url_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_url_queue[TF_URL_QUEUE_CAP][2048];
static int g_url_head = 0, g_url_count = 0;

static void push_incoming_url(const char *url) {
    if (!url || !url[0]) return;
    pthread_mutex_lock(&g_url_lock);
    if (g_url_count < TF_URL_QUEUE_CAP) {
        int slot = (g_url_head + g_url_count) % TF_URL_QUEUE_CAP;
        snprintf(g_url_queue[slot], sizeof g_url_queue[slot], "%s", url);
        g_url_count++;
    }
    pthread_mutex_unlock(&g_url_lock);
}

@interface TFUrlHandler : NSObject
- (void)handleGetURLEvent:(NSAppleEventDescriptor *)event withReplyEvent:(NSAppleEventDescriptor *)reply;
@end

@implementation TFUrlHandler
- (void)handleGetURLEvent:(NSAppleEventDescriptor *)event withReplyEvent:(NSAppleEventDescriptor *)reply {
    (void)reply;
    NSString *url = [[event paramDescriptorForKeyword:keyDirectObject] stringValue];
    if (url.length) push_incoming_url(url.UTF8String);
}
@end

static TFUrlHandler *g_url_handler = nil;

bool app_native_file_dialog(app_file_dialog_kind kind, const char *title,
                            const char *default_dir, const char *default_name,
                            const char *filter_ext, char *out, size_t capacity,
                            bool *supported) {
    if (supported) *supported = true;
    if (!out || capacity == 0) return false;
    out[0] = '\0';
    @autoreleasepool {
        NSSavePanel *panel = nil;
        if (kind == APP_FILE_SAVE) {
            panel = [NSSavePanel savePanel];
            if (default_name && default_name[0]) {
                NSString *name = [NSString stringWithUTF8String:default_name];
                if (name) panel.nameFieldStringValue = name;
            }
        } else {
            NSOpenPanel *op = [NSOpenPanel openPanel];
            op.allowsMultipleSelection = NO;
            op.canChooseFiles = (kind == APP_FILE_OPEN);
            op.canChooseDirectories = (kind == APP_FILE_FOLDER);
            op.canCreateDirectories = (kind == APP_FILE_FOLDER);
            panel = op;
        }
        if (!panel) return false;
        if (@available(macOS 10.14, *)) {
            if (NSApp.mainWindow.appearance) panel.appearance = NSApp.mainWindow.appearance;
        }

        if (title && title[0]) {
            NSString *t = [NSString stringWithUTF8String:title];
            if (t) {
                panel.title = t;
                panel.message = t;
            }
        }
        if (default_dir && default_dir[0]) {
            NSString *dir = [NSString stringWithUTF8String:default_dir];
            if (dir) panel.directoryURL = [NSURL fileURLWithPath:dir isDirectory:YES];
        }
        if (filter_ext && filter_ext[0] && kind != APP_FILE_FOLDER) {
            Class utClass = objc_getClass("UTType");
            SEL extSel = sel_registerName("typeWithFilenameExtension:");
            SEL setTypesSel = sel_registerName("setAllowedContentTypes:");
            if (utClass && [utClass respondsToSelector:extSel] && [panel respondsToSelector:setTypesSel]) {
                NSMutableArray *types = [NSMutableArray array];
                NSString *raw = [NSString stringWithUTF8String:filter_ext];
                for (NSString *part in [raw componentsSeparatedByString:@";"]) {
                    NSString *trimmed = [part stringByTrimmingCharactersInSet:
                                         [NSCharacterSet whitespaceCharacterSet]];
                    if (!trimmed.length) continue;
                    id (*msgSend)(id, SEL, NSString *) = (id (*)(id, SEL, NSString *))objc_msgSend;
                    id ut = msgSend(utClass, extSel, trimmed);
                    if (ut) [types addObject:ut];
                }
                if (types.count > 0) {
                    void (*setSend)(id, SEL, NSArray *) = (void (*)(id, SEL, NSArray *))objc_msgSend;
                    setSend(panel, setTypesSel, types);
                }
            }
        }

        if ([panel runModal] != NSModalResponseOK) return false;
        NSURL *url = panel.URL;
        if (!url) return false;
        return [url getFileSystemRepresentation:out maxLength:capacity];
    }
}

void app_url_install_handler(void) {
    @autoreleasepool {
        if (!g_url_handler) {
            g_url_handler = [[TFUrlHandler alloc] init];
            [[NSAppleEventManager sharedAppleEventManager]
                setEventHandler:g_url_handler
                    andSelector:@selector(handleGetURLEvent:withReplyEvent:)
                  forEventClass:kInternetEventClass
                     andEventID:kAEGetURL];
        }
    }
}

bool app_url_pop(char *out, size_t capacity) {
    if (!out || capacity == 0) return false;
    bool got = false;
    pthread_mutex_lock(&g_url_lock);
    if (g_url_count > 0) {
        snprintf(out, capacity, "%s", g_url_queue[g_url_head]);
        g_url_head = (g_url_head + 1) % TF_URL_QUEUE_CAP;
        g_url_count--;
        got = true;
    }
    pthread_mutex_unlock(&g_url_lock);
    return got;
}
