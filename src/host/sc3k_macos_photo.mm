/* Photo mode's macOS half: PNG encoding (ImageIO), the write off thread 0, and a confirmation that neither
 * takes focus nor pauses the game. The pixels come from the presenter, never from the screen. */
#import <Cocoa/Cocoa.h>
#import <ImageIO/ImageIO.h>

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>

#include "sc3k_autosave.h"
#include "sc3k_config.h"
#include "sc3k_photo.h"
#include "sc3k_runtime.h"

namespace {

constexpr const char *kShutterSound =
    "/System/Library/Components/CoreAudio.component/Contents/SharedSupport/SystemSounds/system/Screen Capture.aif";

dispatch_queue_t photo_queue() {
    static dispatch_queue_t q = dispatch_queue_create("nz.tetaone.sc3k.photo", DISPATCH_QUEUE_SERIAL);
    return q;
}

dispatch_group_t photo_group() {
    static dispatch_group_t g = dispatch_group_create();
    return g;
}

/* Alpha is dropped: the presenter's target is opaque, and a PNG with stray alpha would show through. */
NSData *png_data(const uint8_t *rgba, int w, int h) {
    const size_t row = (size_t)w * 4u;
    NSMutableData *out = [NSMutableData data];
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGDataProviderRef src = CGDataProviderCreateWithData(nullptr, rgba, row * (size_t)h, nullptr);
    CGImageRef img = cs && src ? CGImageCreate((size_t)w, (size_t)h, 8, 32, row, cs,
                                               (CGBitmapInfo)kCGImageAlphaNoneSkipLast | kCGBitmapByteOrderDefault, src,
                                               nullptr, false, kCGRenderingIntentDefault)
                               : nullptr;
    CGImageDestinationRef dst =
        img ? CGImageDestinationCreateWithData((__bridge CFMutableDataRef)out, CFSTR("public.png"), 1, nullptr)
            : nullptr;
    bool ok = false;
    if (dst) {
        CGImageDestinationAddImage(dst, img, nullptr);
        ok = CGImageDestinationFinalize(dst);
        CFRelease(dst);
    }
    CGImageRelease(img);
    CGDataProviderRelease(src);
    CGColorSpaceRelease(cs);
    return ok ? out : nil;
}

bool ui_available() {
    return NSApp != nil && !sc3k_host_is_headless();
}

NSWindow *game_window() {
    for (NSWindow *w in NSApp.windows)
        if (w.isVisible && ![w isKindOfClass:[NSPanel class]]) return w;
    return nil;
}

NSPanel *g_toast;
NSTextField *g_toast_text;
NSUInteger g_toast_shown;
NSSound *g_shutter;
std::string g_last_dir;

/* A child of the game window, so it follows it into fullscreen; a borderless panel that ignores the mouse can
 * never become key, which is what keeps the game's keyboard focus where it was. */
void show_toast(NSString *text, NSTimeInterval seconds) {
    NSWindow *host = game_window();
    if (!host) return;
    if (!g_toast) {
        g_toast = [[NSPanel alloc] initWithContentRect:NSZeroRect
                                             styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                                               backing:NSBackingStoreBuffered
                                                 defer:YES];
        g_toast.opaque = NO;
        g_toast.backgroundColor = NSColor.clearColor;
        g_toast.ignoresMouseEvents = YES;
        g_toast.releasedWhenClosed = NO;
        g_toast.appearance = [NSAppearance appearanceNamed:NSAppearanceNameVibrantDark];
        NSVisualEffectView *back = [NSVisualEffectView new];
        back.material = NSVisualEffectMaterialHUDWindow;
        back.state = NSVisualEffectStateActive;
        back.wantsLayer = YES;
        back.layer.cornerRadius = 10;
        back.layer.masksToBounds = YES;
        g_toast_text = [NSTextField wrappingLabelWithString:@""];
        g_toast_text.alignment = NSTextAlignmentCenter;
        g_toast_text.translatesAutoresizingMaskIntoConstraints = NO;
        [back addSubview:g_toast_text];
        [NSLayoutConstraint activateConstraints:@[
            [g_toast_text.topAnchor constraintEqualToAnchor:back.topAnchor constant:10],
            [g_toast_text.bottomAnchor constraintEqualToAnchor:back.bottomAnchor constant:-10],
            [g_toast_text.leadingAnchor constraintEqualToAnchor:back.leadingAnchor constant:16],
            [g_toast_text.trailingAnchor constraintEqualToAnchor:back.trailingAnchor constant:-16],
            [g_toast_text.widthAnchor constraintLessThanOrEqualToConstant:520],
        ]];
        g_toast.contentView = back;
    }
    g_toast_text.stringValue = text;
    [g_toast setContentSize:g_toast.contentView.fittingSize];
    const NSRect area = [host contentRectForFrameRect:host.frame], own = g_toast.frame;
    [g_toast setFrameOrigin:NSMakePoint(NSMidX(area) - own.size.width / 2, NSMaxY(area) - own.size.height - 20)];
    g_toast.alphaValue = 1;
    if (g_toast.parentWindow != host) {
        [g_toast.parentWindow removeChildWindow:g_toast];
        [host addChildWindow:g_toast ordered:NSWindowAbove];
    }
    const NSUInteger shown = ++g_toast_shown;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
      if (shown != g_toast_shown) return;
      [NSAnimationContext
          runAnimationGroup:^(NSAnimationContext *ctx) {
            ctx.duration = 0.4;
            g_toast.animator.alphaValue = 0;
          }
          completionHandler:^{
            if (shown != g_toast_shown) return;
            [g_toast.parentWindow removeChildWindow:g_toast];
            [g_toast orderOut:nil];
          }];
    });
}

/* Thread 0. dir is where the photo went, empty when nothing was stored. */
void confirm(const std::string &dir, NSString *text, NSTimeInterval seconds) {
    if (!dir.empty()) g_last_dir = dir;
    if (!ui_available()) return;
    if (!dir.empty() && sc3k_config_global()->audio_enabled) {
        if (!g_shutter) g_shutter = [[NSSound alloc] initWithContentsOfFile:@(kShutterSound) byReference:YES];
        [g_shutter stop];
        [g_shutter play];
    }
    show_toast(text, seconds);
}

} // namespace

void sc3k_macos_photo_dir(char *out, size_t n) {
    const sc3k_config_t *cfg = sc3k_config_global();
    if (cfg->photo_dir[0])
        snprintf(out, n, "%s", cfg->photo_dir);
    else if (!sc3k_photo_default_dir(NSHomeDirectory().fileSystemRepresentation, out, n))
        out[0] = 0;
}

void sc3k_macos_photo_save(uint8_t *rgba, int w, int h) {
    if (!rgba || w <= 0 || h <= 0) {
        free(rgba);
        fprintf(stderr, "[photo] nothing to save: the game has not drawn a frame yet\n");
        confirm("", @"No photo: the game has not drawn a picture yet.", 3);
        return;
    }
    char city[128], stem_buf[192], dir_buf[PATH_MAX], fallback_buf[PATH_MAX] = "";
    const time_t now = time(nullptr);
    struct tm local;
    sc3k_game_city_name(city, sizeof city);
    sc3k_photo_file_stem(city, localtime_r(&now, &local), stem_buf, sizeof stem_buf);
    sc3k_macos_photo_dir(dir_buf, sizeof dir_buf);
    sc3k_photo_fallback_dir(sc3k_user_dir(), fallback_buf, sizeof fallback_buf);
    const std::string stem = stem_buf, dir = dir_buf, fallback = fallback_buf;
    dispatch_group_async(photo_group(), photo_queue(), ^{
      @autoreleasepool {
          NSData *png = png_data(rgba, w, h);
          free(rgba);
          char path[PATH_MAX] = "";
          std::string used = dir, why = png ? "" : "the picture could not be encoded";
          bool ok = png && sc3k_photo_store(dir.c_str(), stem.c_str(), png.bytes, png.length, path, sizeof path);
          if (png && !ok) {
              why = strerror(errno);
              used = fallback;
              ok = sc3k_photo_store(fallback.c_str(), stem.c_str(), png.bytes, png.length, path, sizeof path);
          }
          NSString *text;
          NSTimeInterval seconds = 2;
          if (!ok) {
              fprintf(stderr, "[photo] not saved: %s (%s)\n", why.c_str(), dir.c_str());
              text = [NSString stringWithFormat:@"Photo not saved: %s\n%s", why.c_str(), dir.c_str()];
              used.clear();
              seconds = 6;
          } else if (used != dir) {
              fprintf(stderr, "[photo] %s could not be written (%s); saved %s (%dx%d) instead\n", dir.c_str(),
                      why.c_str(), path, w, h);
              text = [NSString stringWithFormat:@"Photo saved in %s instead, because %s could not be written (%s). "
                                                @"macOS may be blocking the folder: see System Settings › Privacy & "
                                                @"Security › Files and Folders.",
                                                used.c_str(), dir.c_str(), why.c_str()];
              seconds = 8;
          } else {
              fprintf(stderr, "[photo] saved %s (%dx%d)\n", path, w, h);
              text = [NSString stringWithFormat:@"Photo saved\n%@", @(path).lastPathComponent];
          }
          dispatch_async(dispatch_get_main_queue(), ^{
            confirm(used, text, seconds);
          });
      }
    });
}

void sc3k_macos_photo_flush(void) {
    dispatch_group_wait(photo_group(), DISPATCH_TIME_FOREVER);
}

/* Main thread. Opens the folder the last photo really went to, which is the fallback after a refusal. */
void sc3k_macos_photo_show_in_finder(void) {
    char dir[PATH_MAX];
    if (g_last_dir.empty())
        sc3k_macos_photo_dir(dir, sizeof dir);
    else
        snprintf(dir, sizeof dir, "%s", g_last_dir.c_str());
    if (!dir[0]) return;
    @autoreleasepool {
        NSURL *url = [NSURL fileURLWithPath:@(dir) isDirectory:YES];
        NSError *err = nil;
        if (![NSFileManager.defaultManager createDirectoryAtURL:url
                                    withIntermediateDirectories:YES
                                                     attributes:nil
                                                          error:&err]) {
            fprintf(stderr, "[photo] cannot create %s: %s\n", dir, err.localizedDescription.UTF8String);
            return;
        }
        [NSWorkspace.sharedWorkspace openURL:url];
    }
}
