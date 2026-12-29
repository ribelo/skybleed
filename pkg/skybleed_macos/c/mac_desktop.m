#include "mac_desktop.h"
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#import <CoreVideo/CoreVideo.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <math.h>
#include <unistd.h>

uint32_t sky_mac_permissions(void) {
    return (CGPreflightScreenCaptureAccess() ? 1u : 0u) | (AXIsProcessTrusted() ? 2u : 0u);
}

static uint32_t scaleFor(CGDirectDisplayID display) {
    CGDisplayModeRef mode = CGDisplayCopyDisplayMode(display);
    if (!mode) return 120;
    size_t points = CGDisplayModeGetWidth(mode);
    size_t pixels = CGDisplayModeGetPixelWidth(mode);
    CGDisplayModeRelease(mode);
    return points && pixels ? (uint32_t)((120 * pixels + points / 2) / points) : 120;
}

static MacRectRaw boundsFor(CGRect rect, uint32_t scale) {
    return (MacRectRaw){lround(rect.origin.x), lround(rect.origin.y),
                        lround(rect.size.width), lround(rect.size.height), scale};
}

int32_t sky_mac_displays(MacDisplayRaw *out, size_t capacity) {
    CGDirectDisplayID ids[64];
    uint32_t n = 0;
    if (CGGetActiveDisplayList(64, ids, &n) != kCGErrorSuccess) return -1;
    if (n > capacity) return -6;
    for (uint32_t i = 0; i < n; ++i) {
        out[i] = (MacDisplayRaw){ids[i], boundsFor(CGDisplayBounds(ids[i]), scaleFor(ids[i]))};
    }
    return (int32_t)n;
}

static id attribute(AXUIElementRef element, CFStringRef key) {
    CFTypeRef value = NULL;
    if (!element || AXUIElementCopyAttributeValue(element, key, &value) != kAXErrorSuccess) return nil;
    return CFBridgingRelease(value);
}

static CGRect axBounds(AXUIElementRef window) {
    id pos = attribute(window, kAXPositionAttribute), size = attribute(window, kAXSizeAttribute);
    CGRect r = CGRectZero;
    if (!pos || !size || !AXValueGetValue((__bridge AXValueRef)pos, kAXValueCGPointType, &r.origin) ||
        !AXValueGetValue((__bridge AXValueRef)size, kAXValueCGSizeType, &r.size)) return CGRectNull;
    return CGRectIntegral(r);
}

static NSArray *onScreen(void) {
    return CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly |
                                   kCGWindowListExcludeDesktopElements, kCGNullWindowID));
}

int32_t sky_mac_windows(MacWindowRaw *out, size_t capacity, uint8_t *text, size_t bytes) {
    @autoreleasepool {
        MacDisplayRaw screens[64];
        int32_t count = sky_mac_displays(screens, 64);
        if (count < 0) return count;
        NSArray *windows = onScreen();
        if (!windows) return -1;
        pid_t front = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
        CGRect focus = CGRectNull;
        if (front > 0 && AXIsProcessTrusted()) {
            AXUIElementRef app = AXUIElementCreateApplication(front);
            AXUIElementSetMessagingTimeout(app, 0.1f);
            id window = attribute(app, kAXFocusedWindowAttribute);
            if (window) focus = axBounds((__bridge AXUIElementRef)window);
            CFRelease(app);
        }
        size_t used = 0, n = 0;
        int32_t first = -1, match = -1;
        for (NSDictionary *info in windows) {
            if ([info[(__bridge id)kCGWindowLayer] intValue] != 0) continue;
            pid_t pid = [info[(__bridge id)kCGWindowOwnerPID] intValue];
            CGRect r;
            if (pid <= 0 || !CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)info[(__bridge id)kCGWindowBounds], &r) || CGRectIsEmpty(r)) continue;
            uint32_t scale = 120;
            CGFloat best = 0;
            for (int32_t i = 0; i < count; i++) {
                CGRect visible = CGRectIntersection(r, CGDisplayBounds(screens[i].display_id));
                CGFloat area = visible.size.width * visible.size.height;
                if (area > best) { best = area; scale = screens[i].bounds.scale_x120; }
            }
            if (n == capacity) return -6;
            NSData *owner = [info[(__bridge id)kCGWindowOwnerName] dataUsingEncoding:NSUTF8StringEncoding];
            NSData *title = [info[(__bridge id)kCGWindowName] dataUsingEncoding:NSUTF8StringEncoding];
            if (owner.length + title.length > bytes - used) return -6;
            MacWindowRaw w = { .window_id = [info[(__bridge id)kCGWindowNumber] unsignedIntValue],
                               .pid = pid, .bounds = boundsFor(r, scale), .start = (uint32_t)used };
            [owner getBytes:text + used length:owner.length];
            used += owner.length;
            w.title = (uint32_t)used;
            [title getBytes:text + used length:title.length];
            used += title.length;
            w.end = (uint32_t)used;
            if (pid == front) {
                if (first < 0) first = (int32_t)n;
                if (match < 0 && CGRectEqualToRect(CGRectIntegral(r), focus)) match = (int32_t)n;
            }
            out[n++] = w;
        }
        if (first >= 0) out[match >= 0 ? match : first].focused = 1;
        return (int32_t)n;
    }
}

int32_t sky_mac_focus(uint32_t wid, int32_t pid, const MacRectRaw *bounds) {
    @autoreleasepool {
        NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
        if (!app || app.terminated) return -2;
        if (!AXIsProcessTrusted()) return -5;
        NSString *title = nil;
        BOOL found = NO;
        for (NSDictionary *info in onScreen()) {
            if ([info[(__bridge id)kCGWindowNumber] unsignedIntValue] != wid ||
                [info[(__bridge id)kCGWindowOwnerPID] intValue] != pid) continue;
            title = info[(__bridge id)kCGWindowName];
            found = YES;
            break;
        }
        if (!found) return -2;
        if (!app.active && ![app activateWithOptions:0]) return -1;
        AXUIElementRef ax = AXUIElementCreateApplication(pid);
        AXUIElementSetMessagingTimeout(ax, 0.25f);
        NSArray *windows = attribute(ax, kAXWindowsAttribute);
        CFRelease(ax);
        CGRect requested = CGRectMake(bounds->x, bounds->y, bounds->width, bounds->height);
        for (id item in windows) {
            AXUIElementRef window = (__bridge AXUIElementRef)item;
            if (!CGRectEqualToRect(axBounds(window), requested)) continue;
            NSString *name = attribute(window, kAXTitleAttribute);
            if (title.length && name.length && ![title isEqualToString:name]) continue;
            AXUIElementPerformAction(window, kAXRaiseAction);
            AXUIElementSetAttributeValue(window, kAXMainAttribute, kCFBooleanTrue);
            break;
        }
        return 0;
    }
}

// A completion may be delivered on the main queue. Pump only if this is the main thread.
static BOOL completed(dispatch_semaphore_t sem) {
    if (!pthread_main_np()) return dispatch_semaphore_wait(sem, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC)) == 0;
    NSTimeInterval deadline = NSProcessInfo.processInfo.systemUptime + 5.0;
    while (dispatch_semaphore_wait(sem, DISPATCH_TIME_NOW) != 0) {
        if (NSProcessInfo.processInfo.systemUptime >= deadline) return NO;
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.002, true);
    }
    return YES;
}

static int32_t copyPixels(CGImageRef image, size_t w, size_t h, uint8_t *rgba) {
    if (CGImageGetWidth(image) != w || CGImageGetHeight(image) != h) return -1;
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(rgba, w, h, 8, 4*w, space,
                          kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst);
    CGColorSpaceRelease(space);
    if (!ctx) return -1;
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), image);
    CGContextRelease(ctx);
    // CGBitmapContext produces premultiplied BGRA, DesktopFrame requires straight RGBA.
    for (size_t i = 0; i < w*h*4; i += 4) {
        unsigned b = rgba[i], g = rgba[i+1], r = rgba[i+2], a = rgba[i+3];
        rgba[i] = r;
        rgba[i+2] = b;
        if (a && a != 255) {
            rgba[i] = MIN(255u, (r*255 + a/2)/a);
            rgba[i+1] = MIN(255u, (g*255 + a/2)/a);
            rgba[i+2] = MIN(255u, (b*255 + a/2)/a);
        }
    }
    return 0;
}

int32_t sky_mac_capture(uint32_t window, uint32_t ident, uint32_t w, uint32_t h, uint8_t *rgba, size_t len) {
    @autoreleasepool {
        if (!CGPreflightScreenCaptureAccess()) return -4;
        if (!w || !h || w > 32768 || h > 32768 || len != (size_t)w*h*4) return -1;
        dispatch_semaphore_t ready = dispatch_semaphore_create(0);
        __block SCShareableContent *content = nil;
        [SCShareableContent getShareableContentExcludingDesktopWindows:YES onScreenWindowsOnly:YES
            completionHandler:^(SCShareableContent *result, NSError *error) {
                if (!error) content = result;
                dispatch_semaphore_signal(ready);
            }];
        if (!completed(ready)) return -3;
        if (!content) return -1;
        SCContentFilter *filter = nil;
        if (window) {
            for (SCWindow *item in content.windows) {
                if (item.windowID == ident) { filter = [[SCContentFilter alloc] initWithDesktopIndependentWindow:item]; break; }
            }
        } else {
            NSMutableArray *exclude = [NSMutableArray array];
            for (SCWindow *item in content.windows) {
                if (item.owningApplication.processID == getpid()) [exclude addObject:item];
            }
            for (SCDisplay *item in content.displays) {
                if (item.displayID == ident) { filter = [[SCContentFilter alloc] initWithDisplay:item excludingWindows:exclude]; break; }
            }
        }
        if (!filter) return -2;
        SCStreamConfiguration *config = [SCStreamConfiguration new];
        config.width = w;
        config.height = h;
        config.showsCursor = NO;
        config.ignoreShadowsSingleWindow = YES;
        config.pixelFormat = kCVPixelFormatType_32BGRA;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        // ARC takes our CGImage retain. No callback captures the caller's buffer, even on timeout.
        __block id retained = nil;
        [SCScreenshotManager captureImageWithFilter:filter configuration:config completionHandler:^(CGImageRef image, NSError *error) {
            if (image && !error) retained = CFBridgingRelease(CGImageRetain(image));
            dispatch_semaphore_signal(done);
        }];
        if (!completed(done)) return -3;
        return retained ? copyPixels((__bridge CGImageRef)retained, w, h, rgba) : -1;
    }
}

// Only the physical seat is global. The order here includes temporary chord and stroke edges.
typedef struct { bool key; uint32_t code; } Held;
static pthread_mutex_t seatLock = PTHREAD_MUTEX_INITIALIZER;
static Held held[256];
static size_t heldCount;
static CGPoint cursor;
static bool positioned;
static pthread_once_t cleanupOnce = PTHREAD_ONCE_INIT;

static CGEventFlags flagFor(uint32_t key) {
    switch (key) {
        case 55: return kCGEventFlagMaskCommand;
        case 56: return kCGEventFlagMaskShift;
        case 58: return kCGEventFlagMaskAlternate;
        case 59: return kCGEventFlagMaskControl;
        default: return 0;
    }
}

static CGEventFlags modifiers(void) {
    CGEventFlags flags = 0;
    for (size_t i = 0; i < heldCount; i++) if (held[i].key) flags |= flagFor(held[i].code);
    return flags;
}

static void post(CGEventRef event) {
    CGEventSetFlags(event, modifiers());
    CGEventPost(kCGHIDEventTap, event);
    CFRelease(event);
}

static int32_t edge(bool key, uint32_t code, bool down, uint32_t clicks) {
    static const CGEventType downs[] = {kCGEventLeftMouseDown, kCGEventRightMouseDown, kCGEventOtherMouseDown};
    static const CGEventType ups[] = {kCGEventLeftMouseUp, kCGEventRightMouseUp, kCGEventOtherMouseUp};
    if ((!key && code > 2) || code > UINT16_MAX) return -1;
    size_t i = 0;
    while (i < heldCount && (held[i].key != key || held[i].code != code)) i++;
    if (down && (heldCount == 256 || i < heldCount)) return -1;
    CGEventRef event = key ? CGEventCreateKeyboardEvent(NULL, code, down) :
        CGEventCreateMouseEvent(NULL, down ? downs[code] : ups[code], cursor, code);
    if (!event) return -1;
    if (!key) CGEventSetIntegerValueField(event, kCGMouseEventClickState, clicks);
    if (down) held[heldCount++] = (Held){ key, code };
    else if (i < heldCount) {
        --heldCount;
        memmove(&held[i], &held[i+1], (heldCount - i) * sizeof(Held));
    }
    post(event);
    return 0;
}

static bool stopping;
static bool cleanupReady;
static int signalReader;
static volatile sig_atomic_t signalWriter;

static void releaseAll(void) {
    pthread_mutex_lock(&seatLock);
    stopping = true;
    while (heldCount) {
        Held item = held[heldCount-1];
        if (edge(item.key, item.code, false, 1)) --heldCount;
    }
    pthread_mutex_unlock(&seatLock);
}

// A signal can interrupt the seat owner. Only notify the watcher here;
// a full nonblocking pipe already contains a shutdown request.
static void notifyStop(int sig) {
    int saved = errno;
    unsigned char byte = (unsigned char)sig;
    while (write(signalWriter, &byte, 1) < 0 && errno == EINTR) {}
    errno = saved;
}

static void *watchStop(void *unused) {
    (void)unused;
    unsigned char sig;
    ssize_t n;
    do { n = read(signalReader, &sig, 1); } while (n < 0 && errno == EINTR);
    if (n == 1) {
        @autoreleasepool { releaseAll(); }
        _exit(128 + sig);
    }
    return NULL;
}

// Install before the first injection in every mode, even with no AppKit loop.
// Never accept a down edge unless both signal handlers and the watcher are live.
static void installCleanup(void) {
    int fds[2];
    if (atexit(releaseAll) || pipe(fds)) return;
    signalReader = fds[0];
    signalWriter = fds[1];
    pthread_t watcher;
    if (fcntl(fds[0], F_SETFD, FD_CLOEXEC) || fcntl(fds[1], F_SETFD, FD_CLOEXEC) ||
        fcntl(fds[1], F_SETFL, O_NONBLOCK) || pthread_create(&watcher, NULL, watchStop, NULL)) {
        close(fds[0]);
        close(fds[1]);
        return;
    }
    pthread_detach(watcher);
    struct sigaction action = {0};
    action.sa_handler = notifyStop;
    action.sa_flags = SA_RESTART;
    sigemptyset(&action.sa_mask);
    cleanupReady = !sigaction(SIGINT, &action, NULL) && !sigaction(SIGTERM, &action, NULL);
}

static int32_t inject(uint32_t kind, uint32_t code, uint32_t count, double x, double y,
                      double dx, double dy, const uint16_t *units, size_t length) {
    CGEventRef event = NULL;
    if (!positioned && (kind == 1 || kind == 2)) {
        CGEventRef current = CGEventCreate(NULL);
        if (!current) return -1;
        cursor = CGEventGetLocation(current);
        CFRelease(current);
        positioned = true;
    }
    switch (kind) {
        case 0: {
            static const CGEventType dragged[] = {kCGEventLeftMouseDragged, kCGEventRightMouseDragged, kCGEventOtherMouseDragged};
            CGEventType type = kCGEventMouseMoved;
            CGMouseButton button = kCGMouseButtonLeft;
            for (size_t i = heldCount; i > 0; i--) {
                if (held[i-1].key) continue;
                button = held[i-1].code;
                type = dragged[button];
                break;
            }
            cursor = CGPointMake(x, y);
            positioned = true;
            event = CGEventCreateMouseEvent(NULL, type, cursor, button);
            break;
        }
        case 1: case 2: return edge(false, code, kind == 1, count);
        case 3:
            if (!(fabs(dx) <= INT32_MAX && fabs(dy) <= INT32_MAX)) return -1;
            event = CGEventCreateScrollWheelEvent(NULL, kCGScrollEventUnitPixel, 2, (int32_t)lround(dy), (int32_t)lround(dx));
            if (event) CGEventSetLocation(event, cursor);
            break;
        case 4: case 5: return edge(true, code, kind == 4, 0);
        case 6: {
            if (!length || length > 20) return -1;
            CGEventRef press = CGEventCreateKeyboardEvent(NULL, 0, true);
            CGEventRef release = CGEventCreateKeyboardEvent(NULL, 0, false);
            if (!press || !release) {
                if (press) CFRelease(press);
                if (release) CFRelease(release);
                return -1;
            }
            CGEventKeyboardSetUnicodeString(press, length, units);
            CGEventKeyboardSetUnicodeString(release, length, units);
            post(press);
            post(release);
            return 0;
        }
        default: return -1;
    }
    if (!event) return -1;
    post(event);
    return 0;
}

int32_t sky_mac_input(uint32_t kind, uint32_t code, uint32_t count, double x, double y,
                      double dx, double dy, const uint16_t *units, size_t length) {
    @autoreleasepool {
        if (!AXIsProcessTrusted()) return -5;
        if (pthread_once(&cleanupOnce, installCleanup) || !cleanupReady) return -1;
        pthread_mutex_lock(&seatLock);
        int32_t status = stopping ? -1 : inject(kind, code, count, x, y, dx, dy, units, length);
        pthread_mutex_unlock(&seatLock);
        return status;
    }
}

// Main-thread confined: Blood runs the annotated executor off the Cocoa thread.
static NSWindow *sight;

void sky_mac_pump(void) {
    if (!pthread_main_np()) return;
    @autoreleasepool {
        if (!NSApp) {
            [NSApplication sharedApplication];
            [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
            [NSApp finishLaunching];
        }
        for (int i = 0; i < 32; ++i) {
            NSEvent *event = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:NSDate.distantPast
                                                   inMode:NSDefaultRunLoopMode dequeue:YES];
            if (!event) break;
            [NSApp sendEvent:event];
        }
        [NSApp updateWindows];
    }
}

int32_t sky_mac_overlay(const MacRectRaw *b, const uint8_t *bgra, size_t length) {
    if (!pthread_main_np()) return -1;
    @autoreleasepool {
        if (!length) {
            [sight orderOut:nil];
            sight.contentView = nil;
            return 0;
        }
        size_t w = ((size_t)b->width * b->scale_x120 + 60) / 120;
        size_t h = ((size_t)b->height * b->scale_x120 + 60) / 120;
        if (!w || !h || w > 32768 || h > 32768 || length != w*h*4) return -1;
        CGFloat primary = CGDisplayBounds(CGMainDisplayID()).size.height;
        NSRect frame = NSMakeRect(b->x, primary - b->y - b->height, b->width, b->height);
        if (!sight) {
            sight = [[NSWindow alloc] initWithContentRect:frame styleMask:NSWindowStyleMaskBorderless
                                                 backing:NSBackingStoreBuffered defer:NO];
            sight.ignoresMouseEvents = YES;
            sight.level = NSFloatingWindowLevel;
            sight.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorStationary |
                                       NSWindowCollectionBehaviorIgnoresCycle | NSWindowCollectionBehaviorFullScreenAuxiliary;
            sight.opaque = NO;
            sight.backgroundColor = NSColor.clearColor;
            sight.hasShadow = NO;
        }
        if (!sight) return -1;
        // The image may outlive this call. Copy the borrowed bytes into an owned CFData.
        NSData *bytes = [NSData dataWithBytes:bgra length:length];
        CGDataProviderRef data = CGDataProviderCreateWithCFData((__bridge CFDataRef)bytes);
        CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGImageRef image = CGImageCreate(w, h, 8, 32, w*4, space,
                                         kCGBitmapByteOrder32Little | kCGImageAlphaPremultipliedFirst,
                                         data, NULL, false, kCGRenderingIntentDefault);
        CGDataProviderRelease(data);
        CGColorSpaceRelease(space);
        if (!image) return -1;
        NSImageView *view = [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, b->width, b->height)];
        view.image = [[NSImage alloc] initWithCGImage:image size:frame.size];
        CGImageRelease(image);
        [sight setFrame:frame display:NO];
        sight.contentView = view;
        [sight orderFrontRegardless];
        [sight displayIfNeeded];
        return 0;
    }
}
