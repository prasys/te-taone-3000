#import <Cocoa/Cocoa.h>
#include <CommonCrypto/CommonDigest.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "sc3k_config.h"
#include "sc3k_runtime.h"
#include "sc3k_update.h"

/* Update check: asks GitHub's public releases feed which version is newest and, when the player says so,
 * downloads the installer DMG next to their other downloads. It never installs, opens or replaces anything:
 * the game app is built on the player's Mac from their own game files, so updating means running the new
 * installer. All policy (versions, parsing, URLs, timing) lives in sc3k_update.c. */

namespace {

constexpr NSTimeInterval kRequestTimeout = 10, kFeedTimeout = 15, kDownloadTimeout = 600;
constexpr int64_t kMaxInstallerBytes = 256ll << 20;
constexpr int kMaxCopies = 99;
constexpr double kStartDelay = 4, kAskRetry = 2;

/* Main thread only: one check or download at a time. */
bool g_busy = false;

NSString *ns(const char *s) {
    return [NSString stringWithUTF8String:s] ?: @"";
}

} // namespace

@interface SC3KFetch : NSObject <NSURLSessionDataDelegate, NSURLSessionDownloadDelegate>
@end

@implementation SC3KFetch {
    NSMutableData *_data;
    NSURL *_file;
    NSString *_error;
    int64_t _cap;
    BOOL _assetRedirects;
    void (^_done)(NSData *, NSString *);
}

/* A plain GET: no cookies, cache, credentials or locale, and a User-Agent that names only the project.
 * With `file` the body is saved there and `done` gets nil data; `done` runs on a background queue. */
+ (void)get:(NSString *)url
               cap:(int64_t)cap
    assetRedirects:(BOOL)assetRedirects
              file:(NSURL *)file
           timeout:(NSTimeInterval)timeout
              done:(void (^)(NSData *, NSString *))done {
    SC3KFetch *fetch = [SC3KFetch new];
    fetch->_data = [NSMutableData data];
    fetch->_file = file;
    fetch->_cap = cap;
    fetch->_assetRedirects = assetRedirects;
    fetch->_done = [done copy];
    NSURLSessionConfiguration *cfg = NSURLSessionConfiguration.ephemeralSessionConfiguration;
    cfg.HTTPCookieStorage = nil;
    cfg.URLCache = nil;
    cfg.URLCredentialStorage = nil;
    cfg.HTTPShouldSetCookies = NO;
    cfg.requestCachePolicy = NSURLRequestReloadIgnoringLocalCacheData;
    cfg.timeoutIntervalForRequest = kRequestTimeout;
    cfg.timeoutIntervalForResource = timeout;
    cfg.HTTPAdditionalHeaders = @{
        @"User-Agent" : @"te-taone-3000-update-check",
        @"Accept" : @"application/vnd.github+json, application/octet-stream",
        @"Accept-Language" : @"en",
    };
    NSURLSession *session = [NSURLSession sessionWithConfiguration:cfg delegate:fetch delegateQueue:nil];
    NSURL *target = [NSURL URLWithString:url];
    [(file ? [session downloadTaskWithURL:target] : [session dataTaskWithURL:target]) resume];
    [session finishTasksAndInvalidate];
}

- (void)fail:(NSString *)why task:(NSURLSessionTask *)task {
    if (!_error) _error = why;
    [task cancel];
}

- (BOOL)statusOK:(NSURLResponse *)response task:(NSURLSessionTask *)task {
    NSInteger status =
        [response isKindOfClass:NSHTTPURLResponse.class] ? ((NSHTTPURLResponse *)response).statusCode : 0;
    if (status == 200) return YES;
    [self fail:[NSString stringWithFormat:@"GitHub answered with HTTP status %ld.", (long)status] task:task];
    return NO;
}

/* Only a release download may redirect, and only to GitHub's own hosts over https. */
- (void)URLSession:(NSURLSession *)session
                          task:(NSURLSessionTask *)task
    willPerformHTTPRedirection:(NSHTTPURLResponse *)response
                    newRequest:(NSURLRequest *)request
             completionHandler:(void (^)(NSURLRequest *))completionHandler {
    (void)session, (void)task, (void)response;
    NSURL *to = request.URL;
    BOOL ok = _assetRedirects && [to.scheme isEqualToString:@"https"] && to.host != nil &&
              sc3k_update_download_host_allowed(to.host.UTF8String);
    completionHandler(ok ? request : nil);
}

- (void)URLSession:(NSURLSession *)session
              dataTask:(NSURLSessionDataTask *)task
    didReceiveResponse:(NSURLResponse *)response
     completionHandler:(void (^)(NSURLSessionResponseDisposition))completionHandler {
    (void)session;
    completionHandler([self statusOK:response task:task] ? NSURLSessionResponseAllow : NSURLSessionResponseCancel);
}

- (void)URLSession:(NSURLSession *)session dataTask:(NSURLSessionDataTask *)task didReceiveData:(NSData *)data {
    (void)session;
    if ((int64_t)(_data.length + data.length) > _cap) {
        [self fail:@"The answer from GitHub was larger than expected." task:task];
        return;
    }
    [_data appendData:data];
}

- (void)URLSession:(NSURLSession *)session
                 downloadTask:(NSURLSessionDownloadTask *)task
                 didWriteData:(int64_t)written
            totalBytesWritten:(int64_t)total
    totalBytesExpectedToWrite:(int64_t)expected {
    (void)session, (void)written, (void)expected;
    if (total > _cap) [self fail:@"The download was larger than expected." task:task];
}

- (void)URLSession:(NSURLSession *)session
                 downloadTask:(NSURLSessionDownloadTask *)task
    didFinishDownloadingToURL:(NSURL *)location {
    (void)session;
    if (![self statusOK:task.response task:task]) return;
    NSError *error = nil;
    if (![NSFileManager.defaultManager moveItemAtURL:location toURL:_file error:&error])
        [self fail:error.localizedDescription task:task];
}

- (void)URLSession:(NSURLSession *)session task:(NSURLSessionTask *)task didCompleteWithError:(NSError *)error {
    (void)session, (void)task;
    if (!_error && error) _error = error.localizedDescription;
    _done(_error || _file ? nil : _data, _error);
}

@end

namespace {

bool ui_available() {
    return NSApp != nil && !sc3k_host_is_headless();
}

void save_config() {
    if (sc3k_config_save(sc3k_config_global(), sc3k_user_dir()) != 0)
        fprintf(stderr, "[update] could not save %s/%s\n", sc3k_user_dir(), SC3K_CONFIG_FILE);
}

/* nil for a bare executable, which has no Info.plist to say what it is. */
NSString *running_version() {
    id value = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"];
    const char *bundle = [value isKindOfClass:NSString.class] ? [value UTF8String] : nullptr;
    const char *version = sc3k_update_effective_version(bundle, getenv("SC3K_UPDATE_VERSION"));
    return version ? ns(version) : nil;
}

void present(NSAlert *alert, void (^done)(NSModalResponse)) {
    NSWindow *host = nil;
    for (NSWindow *window in NSApp.windows)
        if (window.isVisible && ![window isKindOfClass:NSPanel.class] && window.attachedSheet == nil) {
            host = window;
            break;
        }
    [NSApp activate];
    if (host)
        [alert beginSheetModalForWindow:host completionHandler:done];
    else
        done([alert runModal]);
}

void open_page(NSString *url) {
    if (!sc3k_update_url_allowed(url.UTF8String)) return;
    fprintf(stderr, "[update] opening %s\n", url.UTF8String);
    [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:url]];
}

NSString *release_url(const sc3k_update_release_t &rel, sc3k_update_url_t kind) {
    char url[256];
    return sc3k_update_url(&rel, kind, url, sizeof url) ? ns(url) : nil;
}

void report(NSString *title, NSString *text, NSString *page) {
    fprintf(stderr, "[update] %s %s\n", title.UTF8String, text.UTF8String);
    if (!ui_available()) return;
    NSAlert *alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleInformational;
    alert.messageText = title;
    alert.informativeText = text;
    [alert addButtonWithTitle:@"OK"];
    if (page) [alert addButtonWithTitle:@"View Releases Page"];
    present(alert, ^(NSModalResponse response) {
      if (page && response == NSAlertSecondButtonReturn) open_page(page);
    });
}

NSString *sha256_of(NSURL *file) {
    NSFileHandle *in = [NSFileHandle fileHandleForReadingFromURL:file error:nil];
    if (!in) return nil;
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    for (;;) {
        @autoreleasepool {
            NSData *chunk = [in readDataUpToLength:1 << 20 error:nil];
            if (chunk.length == 0) break;
            CC_SHA256_Update(&ctx, chunk.bytes, (CC_LONG)chunk.length);
        }
    }
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(digest, &ctx);
    NSMutableString *hex = [NSMutableString string];
    for (unsigned char byte : digest)
        [hex appendFormat:@"%02x", byte];
    return hex;
}

/* A name in Downloads that nothing owns yet, so an earlier download or the player's own file is never replaced. */
NSURL *free_name(NSURL *dir, NSString *version) {
    for (int copy = 1; copy <= kMaxCopies; copy++) {
        NSString *suffix = copy == 1 ? @"" : [NSString stringWithFormat:@"-%d", copy];
        NSString *name = [NSString stringWithFormat:@"TeTaone3000-Installer-%@%@.dmg", version, suffix];
        NSURL *url = [dir URLByAppendingPathComponent:name];
        if (![NSFileManager.defaultManager fileExistsAtPath:url.path]) return url;
    }
    return nil;
}

/* Marked like a browser download so Gatekeeper treats the installer inside exactly as it would otherwise. */
void quarantine(NSURL *file, NSString *from) {
    NSDictionary *props = @{
        (__bridge NSString *)kLSQuarantineTypeKey : (__bridge NSString *)kLSQuarantineTypeOtherDownload,
        (__bridge NSString *)kLSQuarantineAgentNameKey : @"Te Tāone 3000",
        (__bridge NSString *)kLSQuarantineDataURLKey : [NSURL URLWithString:from],
    };
    NSError *error = nil;
    if (![file setResourceValue:props forKey:NSURLQuarantinePropertiesKey error:&error])
        fprintf(stderr, "[update] could not mark the download as quarantined: %s\n",
                error.localizedDescription.UTF8String);
}

void download_done(NSURL *saved, NSString *version, NSString *error, NSString *page) {
    dispatch_async(dispatch_get_main_queue(), ^{
      g_busy = false;
      if (!saved) {
          report(@"Couldn't download the installer",
                 [error stringByAppendingString:@" Nothing was changed. You can download it from the release page."],
                 page);
          return;
      }
      fprintf(stderr, "[update] installer %s saved to %s, checksum verified\n", version.UTF8String,
              saved.path.UTF8String);
      if (!ui_available()) return;
      NSAlert *alert = [[NSAlert alloc] init];
      alert.alertStyle = NSAlertStyleInformational;
      alert.messageText = [NSString stringWithFormat:@"The %@ installer is in your Downloads folder", version];
      alert.informativeText = [NSString
          stringWithFormat:@"Saved as %@. Its SHA-256 matches the checksum published with the release.\n\n"
                           @"Nothing has been installed or changed. To update: quit the game, open the disk image, "
                           @"replace Te Tāone 3000 Installer in Applications, then open it and click Build with your "
                           @"GOG installer. Your cities and settings are kept.",
                           saved.lastPathComponent];
      [alert addButtonWithTitle:@"Show in Finder"];
      [alert addButtonWithTitle:@"OK"];
      present(alert, ^(NSModalResponse response) {
        if (response == NSAlertFirstButtonReturn)
            [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[ saved ]];
      });
    });
}

/* Checksum first, then the disk image into a hidden partial file that is only renamed once it matches. */
void download_installer(const sc3k_update_release_t &rel) {
    NSString *version = ns(rel.version), *page = release_url(rel, SC3K_UPDATE_URL_PAGE);
    NSString *dmg = release_url(rel, SC3K_UPDATE_URL_DMG), *sha = release_url(rel, SC3K_UPDATE_URL_SHA256);
    NSURL *dir =
        [NSFileManager.defaultManager URLsForDirectory:NSDownloadsDirectory inDomains:NSUserDomainMask].firstObject;
    if (g_busy || !dmg || !sha || !dir) return;
    g_busy = true;
    fprintf(stderr, "[update] downloading %s\n", dmg.UTF8String);
    [SC3KFetch get:sha
                   cap:SC3K_UPDATE_MAX_SHA_FILE
        assetRedirects:YES
                  file:nil
               timeout:kFeedTimeout
                  done:^(NSData *text, NSString *error) {
                    char expected[65];
                    if (!text) return download_done(nil, version, error, page);
                    if (!sc3k_update_parse_sha256((const char *)text.bytes, text.length, expected))
                        return download_done(nil, version, @"The published checksum could not be read.", page);
                    NSString *want = ns(expected);
                    NSString *partial = [NSString stringWithFormat:@".TeTaone3000-Installer-%@.dmg.download", version];
                    NSURL *part = [dir URLByAppendingPathComponent:partial];
                    [NSFileManager.defaultManager createDirectoryAtURL:dir
                                           withIntermediateDirectories:YES
                                                            attributes:nil
                                                                 error:nil];
                    [NSFileManager.defaultManager removeItemAtURL:part error:nil];
                    [SC3KFetch get:dmg
                                   cap:kMaxInstallerBytes
                        assetRedirects:YES
                                  file:part
                               timeout:kDownloadTimeout
                                  done:^(NSData *unused, NSString *failed) {
                                    (void)unused;
                                    NSFileManager *fm = NSFileManager.defaultManager;
                                    NSString *why = failed;
                                    NSURL *final = nil;
                                    if (!why && ![sha256_of(part) isEqualToString:want])
                                        why = @"The download did not match the checksum published with the release, "
                                              @"so it was deleted.";
                                    if (!why && !(final = free_name(dir, version)))
                                        why = @"Your Downloads folder already holds too many copies of it.";
                                    NSError *moved = nil;
                                    if (!why && ![fm moveItemAtURL:part toURL:final error:&moved])
                                        why = moved.localizedDescription;
                                    if (why) {
                                        [fm removeItemAtURL:part error:nil];
                                        return download_done(nil, version, why, page);
                                    }
                                    /* NSURLSession's temporary file is owner-only; a download is 0644. */
                                    [fm setAttributes:@{
                                        NSFilePosixPermissions : @0644
                                    }
                                         ofItemAtPath:final.path
                                                error:nil];
                                    quarantine(final, dmg);
                                    download_done(final, version, nil, page);
                                  }];
                  }];
}

void prompt(const sc3k_update_release_t &rel, NSString *current) {
    const sc3k_update_release_t found = rel;
    NSString *page = release_url(found, SC3K_UPDATE_URL_PAGE);
    NSString *notes = ns(found.notes);
    NSAlert *alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleInformational;
    alert.messageText = [NSString stringWithFormat:@"Te Tāone 3000 %s is available", found.version];
    alert.informativeText = [NSString
        stringWithFormat:@"You have %@.%@%@\n\nTo update, get the new installer and build the game again with your "
                         @"GOG installer. The rebuild reuses its cache, and your cities and settings are kept.",
                         current, notes.length ? @"\n\n" : @"", notes];
    if (found.has_installer) [alert addButtonWithTitle:@"Download Installer"];
    [alert addButtonWithTitle:@"View Release Page"];
    [alert addButtonWithTitle:@"Remind Me Later"];
    [alert addButtonWithTitle:@"Skip This Version"];
    fprintf(stderr, "[update] prompting: %s available, running %s\n", found.version, current.UTF8String);
    present(alert, ^(NSModalResponse response) {
      /* Without an installer attached the first button is the release page. */
      NSInteger choice = response - NSAlertFirstButtonReturn + (found.has_installer ? 0 : 1);
      if (choice == 0) {
          download_installer(found);
      } else if (choice == 1) {
          if (page) open_page(page);
      } else if (choice == 3) {
          sc3k_config_t *cfg = sc3k_config_global();
          snprintf(cfg->update_skipped, sizeof cfg->update_skipped, "%s", found.version);
          save_config();
          fprintf(stderr, "[update] skipping %s\n", found.version);
      } else {
          fprintf(stderr, "[update] remind later\n");
      }
    });
}

void finish(bool manual, NSString *current, NSData *feed, NSString *error) {
    sc3k_update_release_t rel;
    const int found = feed ? sc3k_update_parse_feed((const char *)feed.bytes, feed.length, &rel) : -1;
    NSString *releases = ns(SC3K_UPDATE_SITE "releases");
    dispatch_async(dispatch_get_main_queue(), ^{
      g_busy = false;
      if (found <= 0) {
          NSString *why = error
                              ?: found == 0 ? @"No published release was found."
                                            : @"The answer from GitHub was not understood.";
          fprintf(stderr, "[update] check failed: %s\n", why.UTF8String);
          if (manual) report(@"Couldn't check for updates", why, releases);
          return;
      }
      const char *skipped = manual ? "" : sc3k_config_global()->update_skipped;
      const sc3k_update_verdict_t verdict = sc3k_update_decide(current.UTF8String, rel.version, skipped);
      fprintf(stderr, "[update] running %s, newest release %s: %s\n", current.UTF8String, rel.version,
              verdict == SC3K_UPDATE_AVAILABLE ? "update available"
              : verdict == SC3K_UPDATE_SKIPPED ? "skipped by the player"
                                               : "up to date");
      if (verdict == SC3K_UPDATE_AVAILABLE && ui_available())
          prompt(rel, current);
      else if (manual)
          report(@"You're up to date", [NSString stringWithFormat:@"Te Tāone 3000 %@ is the newest version.", current],
                 nil);
    });
}

/* SC3K_UPDATE_FEED is a test hook: it can only name a local file, so it cannot aim a run at another host. */
void load_feed(void (^done)(NSData *, NSString *)) {
    const char *test = getenv("SC3K_UPDATE_FEED");
    if (!test || !*test) {
        [SC3KFetch get:ns(SC3K_UPDATE_FEED_URL)
                       cap:SC3K_UPDATE_MAX_FEED
            assetRedirects:NO
                      file:nil
                   timeout:kFeedTimeout
                      done:done];
        return;
    }
    NSString *path = ns(test);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
      NSFileHandle *in = path.isAbsolutePath ? [NSFileHandle fileHandleForReadingAtPath:path] : nil;
      NSData *data = [in readDataUpToLength:SC3K_UPDATE_MAX_FEED + 1 error:nil];
      done(data, data ? nil : @"SC3K_UPDATE_FEED must name a readable local file by its absolute path.");
    });
}

/* Main thread only. The stamp is written before the request so a failing check still waits a day. */
void check(bool manual) {
    if (g_busy) return;
    NSString *current = running_version();
    if (!current) {
        if (manual) report(@"Couldn't check for updates", @"This build has no version number to compare against.", nil);
        return;
    }
    g_busy = true;
    sc3k_config_global()->update_last_check = (int64_t)time(nullptr);
    save_config();
    const char *test = getenv("SC3K_UPDATE_FEED");
    fprintf(stderr, "[update] %s check of %s\n", manual ? "manual" : "automatic",
            test && *test ? test : SC3K_UPDATE_FEED_URL);
    load_feed(^(NSData *feed, NSString *error) {
      finish(manual, current, feed, error);
    });
}

bool sheet_open() {
    for (NSWindow *window in NSApp.windows)
        if (window.attachedSheet != nil) return true;
    return NSApp.modalWindow != nil;
}

void after(double seconds, void (^block)(void)) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(seconds * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
      @autoreleasepool {
          block();
      }
    });
}

/* Waits its turn behind the quick-keys sheet. Saved as it appears, so quitting with it open is not asked again. */
void ask_once() {
    sc3k_config_t *cfg = sc3k_config_global();
    if (cfg->update_asked || cfg->update_check) return;
    if (sheet_open()) {
        after(kAskRetry, ^{
          ask_once();
        });
        return;
    }
    cfg->update_asked = 1;
    save_config();
    fprintf(stderr, "[update] asking about automatic checks\n");
    NSAlert *alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleInformational;
    alert.messageText = @"Check for updates automatically?";
    alert.informativeText = @"Once a day, when the game starts, it can ask GitHub whether a newer version is out. "
                            @"It sends nothing about you or your cities, but like any web request it shows GitHub "
                            @"your IP address. Nothing is ever installed for you.\n\n"
                            @"You can change this in Settings → Game.";
    /* No Return key: a press meant to skip the intro must not switch on network access. */
    [alert addButtonWithTitle:@"Check Automatically"].keyEquivalent = @"";
    [alert addButtonWithTitle:@"Don't Check"].keyEquivalent = @"";
    present(alert, ^(NSModalResponse response) {
      if (response != NSAlertFirstButtonReturn) return;
      sc3k_config_global()->update_check = 1;
      save_config();
      sc3k_macos_ui_sync();
      after(0, ^{
        check(false);
      });
    });
}

} // namespace

/* Opt-in and at most daily; headless and frame-dump runs never reach the network. */
void sc3k_macos_update_start(void) {
    const sc3k_config_t *cfg = sc3k_config_global();
    if (!ui_available() || cfg->dump_frames[0] != '\0') return;
    const char *env = getenv("SC3K_UPDATE_CHECK");
    if (!cfg->update_check && !cfg->update_asked && !(env && *env) && running_version()) {
        after(kStartDelay, ^{
          ask_once();
        });
        return;
    }
    if (!sc3k_update_due(cfg->update_check, cfg->update_last_check, (int64_t)time(nullptr))) {
        fprintf(stderr, "[update] no automatic check: %s\n", cfg->update_check ? "checked within a day" : "off");
        return;
    }
    after(kStartDelay, ^{
      if (sc3k_config_global()->update_check) check(false);
    });
}

void sc3k_macos_update_check_now(void) {
    if (!ui_available()) return;
    dispatch_async(dispatch_get_main_queue(), ^{
      @autoreleasepool {
          check(true);
      }
    });
}
