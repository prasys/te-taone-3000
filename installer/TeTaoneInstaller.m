// Te Tāone 3000 installer: a native AppKit window around the bundled tools/package_app.sh, plus a
// --cli mode used by the packaging tests. Nothing here contains game data; the app only builds the
// game out of the user's own GOG installer.
#import <AppKit/AppKit.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

#include <signal.h>
#include <unistd.h>

static NSString *const kAppName = @"Te Tāone 3000";
static NSString *const kBundleID = @"nz.tetaone.sc3k";
static NSString *const kWorkDirName = @"Te Taone 3000";

#pragma mark - Small helpers

static NSString *HomePath(NSString *relative) {
    return [NSHomeDirectory() stringByAppendingPathComponent:relative];
}

static NSString *Trimmed(NSString *text) {
    return [text stringByTrimmingCharactersInSet:[NSCharacterSet whitespaceAndNewlineCharacterSet]];
}

static BOOL IsDirectory(NSString *path) {
    BOOL dir = NO;
    return path != nil && [[NSFileManager defaultManager] fileExistsAtPath:path isDirectory:&dir] && dir;
}

static BOOL IsFile(NSString *path) {
    BOOL dir = NO;
    return path != nil && [[NSFileManager defaultManager] fileExistsAtPath:path isDirectory:&dir] && !dir;
}

static NSString *Capitalized(NSString *text) {
    if (text.length == 0) return text;
    return [[text substringToIndex:1].uppercaseString stringByAppendingString:[text substringFromIndex:1]];
}

static NSString *HumanSize(unsigned long long bytes) {
    if (bytes >= (1ULL << 30)) return [NSString stringWithFormat:@"%.1f GB", (double)bytes / (double)(1ULL << 30)];
    return [NSString stringWithFormat:@"%llu MB", (bytes + (1ULL << 20) - 1) >> 20];
}

static NSTextField *MakeLabel(NSRect frame, NSString *text, CGFloat size, BOOL bold, NSColor *color) {
    NSTextField *field = [[NSTextField alloc] initWithFrame:frame];
    field.bezeled = NO;
    field.drawsBackground = NO;
    field.editable = NO;
    field.selectable = NO;
    field.stringValue = text ?: @"";
    field.font = bold ? [NSFont boldSystemFontOfSize:size] : [NSFont systemFontOfSize:size];
    field.textColor = color ?: [NSColor labelColor];
    field.lineBreakMode = NSLineBreakByWordWrapping;
    field.maximumNumberOfLines = 0;
    [field.cell setWraps:YES];
    return field;
}

// Runs a tool to completion and returns its exit status; output goes to *output when given.
static int RunCapturing(NSString *launch, NSArray<NSString *> *arguments, NSString **output) {
    NSTask *task = [[NSTask alloc] init];
    task.executableURL = [NSURL fileURLWithPath:launch];
    task.arguments = arguments;
    NSPipe *pipe = [NSPipe pipe];
    task.standardOutput = pipe;
    task.standardError = pipe;
    task.standardInput = [NSFileHandle fileHandleWithNullDevice];
    NSError *error = nil;
    if (![task launchAndReturnError:&error]) return -1;
    NSData *data = [pipe.fileHandleForReading readDataToEndOfFile];
    [task waitUntilExit];
    if (output != NULL) {
        NSString *text = [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding];
        if (text == nil) text = [[NSString alloc] initWithData:data encoding:NSISOLatin1StringEncoding];
        *output = Trimmed(text ?: @"");
    }
    return task.terminationStatus;
}

// Every launch, prerequisite result and build milestone lands in the same log the error alert points at.
static void AppendInstallerLog(NSString *message) {
    NSString *path = HomePath(@"Library/Logs/Te Taone 3000/installer.log");
    NSFileManager *files = [NSFileManager defaultManager];
    [files createDirectoryAtPath:[path stringByDeletingLastPathComponent]
        withIntermediateDirectories:YES
                         attributes:nil
                              error:NULL];
    if (![files fileExistsAtPath:path]) [files createFileAtPath:path contents:nil attributes:nil];
    NSDateFormatter *formatter = [[NSDateFormatter alloc] init];
    formatter.dateFormat = @"yyyy-MM-dd HH:mm:ss";
    NSString *line =
        [NSString stringWithFormat:@"%@ [installer] %@\n", [formatter stringFromDate:[NSDate date]], message];
    NSFileHandle *handle = [NSFileHandle fileHandleForWritingAtPath:path];
    [handle seekToEndOfFile];
    [handle writeData:[line dataUsingEncoding:NSUTF8StringEncoding]];
    [handle closeFile];
}

static NSString *ValueForOption(NSArray<NSString *> *argv, NSString *name) {
    for (NSUInteger i = 0; i + 1 < argv.count; i++) {
        if ([argv[i] isEqualToString:name]) return argv[i + 1];
        NSString *prefix = [name stringByAppendingString:@"="];
        if ([argv[i] hasPrefix:prefix]) return [argv[i] substringFromIndex:prefix.length];
    }
    return nil;
}

static NSString *ExpandPath(NSString *path) {
    if ([path hasPrefix:@"~"]) return [path stringByExpandingTildeInPath];
    if ([path hasPrefix:@"/"]) return path;
    return [[[NSFileManager defaultManager] currentDirectoryPath] stringByAppendingPathComponent:path];
}

#pragma mark - Pipeline

@interface Pipeline : NSObject
@property(nonatomic, copy) NSString *installerPath;
@property(nonatomic, copy) NSString *srcRoot;
@property(nonatomic, copy) NSString *toolsDir;
@property(nonatomic, copy) NSString *sdl3Dir;
@property(nonatomic, copy) NSString *wheelsDir;
@property(nonatomic, copy) NSString *stageDir;
@property(nonatomic, copy) NSString *cacheDir;
@property(nonatomic, copy) NSString *logPath;
@property(nonatomic, copy) NSString *appPath;
@property(nonatomic, copy) NSString *errorMessage;
@property(nonatomic, copy) void (^onLine)(NSString *line);
@property(nonatomic, copy) void (^onStage)(NSInteger step, NSInteger total, NSString *name);
@property(nonatomic, copy) void (^onFinish)(int status);
@property(nonatomic) BOOL cancelled;
@property(nonatomic) int exitStatus;
@property(nonatomic, strong) NSTask *task;
@property(nonatomic, strong) NSMutableData *buffer;
@property(nonatomic, strong) NSFileHandle *logFile;
@property(nonatomic, copy) NSString *logHeader;
- (void)configureBundledTools;
- (BOOL)prepareSourcesWithError:(NSError **)error;
- (BOOL)startWithError:(NSError **)error;
- (int)runHeadlessWithError:(NSError **)error;
- (void)cancel;
@end

@implementation Pipeline

- (instancetype)init {
    if ((self = [super init])) _buffer = [NSMutableData data];
    return self;
}

- (void)configureBundledTools {
    NSString *resources = [[NSBundle mainBundle] resourcePath];
    self.toolsDir = [resources stringByAppendingPathComponent:@"tools"];
    self.sdl3Dir = [resources stringByAppendingPathComponent:@"sdl3"];
    self.wheelsDir = [resources stringByAppendingPathComponent:@"wheels"];
}

- (NSString *)bundleText:(NSString *)name {
    NSString *path = [[[NSBundle mainBundle] resourcePath] stringByAppendingPathComponent:name];
    NSString *text = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:NULL];
    NSString *trimmed = Trimmed(text ?: @"");
    return trimmed.length ? trimmed : nil;
}

- (NSString *)bundleVersion {
    return [self bundleText:@"VERSION"] ?: @"dev";
}

- (BOOL)prepareSourcesWithError:(NSError **)error {
    NSString *source = [[[NSBundle mainBundle] resourcePath] stringByAppendingPathComponent:@"src"];
    if (!IsDirectory(source)) {
        if (error)
            *error = [NSError
                errorWithDomain:@"TeTaoneInstaller"
                           code:1
                       userInfo:@{
                           NSLocalizedDescriptionKey : @"The installer bundle is damaged (no source snapshot inside)."
                       }];
        return NO;
    }
    NSString *version = [self bundleVersion];
    NSString *sourceID = [self bundleText:@"SRC_ID"] ?: version;
    NSString *target =
        HomePath([NSString stringWithFormat:@"Library/Application Support/%@/installer-src/%@", kWorkDirName, version]);
    NSString *marker = [target stringByAppendingPathComponent:@".sc3k-src-id"];
    NSString *have =
        Trimmed([NSString stringWithContentsOfFile:marker encoding:NSUTF8StringEncoding error:NULL] ?: @"");
    if ([have isEqualToString:sourceID] && IsFile([target stringByAppendingPathComponent:@"tools/package_app.sh"])) {
        self.srcRoot = target;
        return YES;
    }

    [[NSFileManager defaultManager] removeItemAtPath:target error:NULL];
    [[NSFileManager defaultManager] createDirectoryAtPath:[target stringByDeletingLastPathComponent]
                              withIntermediateDirectories:YES
                                               attributes:nil
                                                    error:NULL];
    int status = RunCapturing(@"/usr/bin/ditto", @[ source, target ], NULL);
    if (status != 0 || !IsFile([target stringByAppendingPathComponent:@"tools/package_app.sh"])) {
        if (error)
            *error = [NSError
                errorWithDomain:@"TeTaoneInstaller"
                           code:2
                       userInfo:@{
                           NSLocalizedDescriptionKey : @"Could not unpack the build sources into Application Support."
                       }];
        return NO;
    }
    [sourceID writeToFile:marker atomically:YES encoding:NSUTF8StringEncoding error:NULL];
    self.srcRoot = target;
    return YES;
}

- (NSDictionary<NSString *, NSString *> *)childEnvironment {
    NSMutableDictionary *environment = [[[NSProcessInfo processInfo] environment] mutableCopy];
    environment[@"PATH"] = [NSString stringWithFormat:@"%@/bin:/usr/bin:/bin:/usr/sbin:/sbin", self.toolsDir];
    environment[@"SC3K_TOOLS_DIR"] = self.toolsDir;
    environment[@"SC3K_SDL3_DIR"] = self.sdl3Dir;
    environment[@"SC3K_WHEELS_DIR"] = self.wheelsDir;
    for (NSString *key in @[ @"CMAKE_PREFIX_PATH", @"SDL3_DIR", @"PYTHONHOME", @"PYTHONPATH", @"VIRTUAL_ENV" ]) {
        [environment removeObjectForKey:key];
    }
    return environment;
}

- (NSArray<NSString *> *)scriptArguments {
    NSMutableArray *arguments = [NSMutableArray
        arrayWithObjects:@"-c", @"import os,sys; os.setpgrp(); os.execv(sys.argv[1], sys.argv[1:])", @"/bin/bash",
                         [self.srcRoot stringByAppendingPathComponent:@"tools/package_app.sh"], @"--installer",
                         self.installerPath, @"--out", self.stageDir, nil];
    if (self.cacheDir.length) [arguments addObjectsFromArray:@[ @"--cache", self.cacheDir ]];
    return arguments;
}

- (NSTask *)makeTask {
    NSTask *task = [[NSTask alloc] init];
    task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/python3"];
    task.arguments = [self scriptArguments];
    task.environment = [self childEnvironment];
    task.standardInput = [NSFileHandle fileHandleWithNullDevice];
    return task;
}

- (void)openLog {
    self.logPath = HomePath(@"Library/Logs/Te Taone 3000/installer.log");
    [[NSFileManager defaultManager] createDirectoryAtPath:[self.logPath stringByDeletingLastPathComponent]
                              withIntermediateDirectories:YES
                                               attributes:nil
                                                    error:NULL];
    if (![[NSFileManager defaultManager] fileExistsAtPath:self.logPath]) {
        [[NSFileManager defaultManager] createFileAtPath:self.logPath contents:nil attributes:nil];
    }
    self.logFile = [NSFileHandle fileHandleForWritingAtPath:self.logPath];
    [self.logFile seekToEndOfFile];
    NSDateFormatter *formatter = [[NSDateFormatter alloc] init];
    formatter.dateFormat = @"yyyy-MM-dd HH:mm:ss";
    NSString *header = [NSString stringWithFormat:@"\n==== %@ · %@ · %@\n", [formatter stringFromDate:[NSDate date]],
                                                  self.installerPath.lastPathComponent ?: @"?", self.stageDir ?: @""];
    [self.logFile writeData:[header dataUsingEncoding:NSUTF8StringEncoding]];
}

- (BOOL)startWithError:(NSError **)error {
    [self openLog];
    NSTask *task = [self makeTask];
    NSPipe *pipe = [NSPipe pipe];
    task.standardOutput = pipe;
    task.standardError = pipe;
    self.task = task;
    if (![task launchAndReturnError:error]) return NO;
    self.exitStatus = -1;

    __weak Pipeline *weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      NSFileHandle *handle = pipe.fileHandleForReading;
      for (;;) {
          NSData *chunk = [handle readDataOfLength:4096];
          if (chunk.length == 0) break;
          [weakSelf consumeData:chunk];
      }
      [task waitUntilExit];
      int status = task.terminationStatus;
      dispatch_async(dispatch_get_main_queue(), ^{
        Pipeline *strongSelf = weakSelf;
        if (!strongSelf) return;
        [strongSelf flushBuffer];
        [strongSelf.logFile closeFile];
        strongSelf.logFile = nil;
        strongSelf.exitStatus = status;
        if (strongSelf.onFinish) strongSelf.onFinish(status);
      });
    });
    return YES;
}

- (int)runHeadlessWithError:(NSError **)error {
    NSTask *task = [self makeTask];
    task.standardOutput = [NSFileHandle fileHandleWithStandardOutput];
    task.standardError = [NSFileHandle fileHandleWithStandardError];
    if (![task launchAndReturnError:error]) return 1;
    [task waitUntilExit];
    return task.terminationStatus;
}

- (void)cancel {
    NSTask *task = self.task;
    if (task == nil || !task.isRunning) return;
    self.cancelled = YES;
    pid_t pid = task.processIdentifier;
    pid_t group = getpgid(pid);
    if (group == pid) {
        killpg(pid, SIGTERM);
    } else {
        kill(pid, SIGTERM);
    }
    __weak Pipeline *weakSelf = self;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(8 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
      Pipeline *strongSelf = weakSelf;
      NSTask *live = strongSelf.task;
      if (live == nil || !live.isRunning) return;
      pid_t child = live.processIdentifier;
      if (getpgid(child) == child) {
          killpg(child, SIGKILL);
      } else {
          kill(child, SIGKILL);
      }
    });
}

- (void)consumeData:(NSData *)data {
    if (data.length == 0) return;
    [self.buffer appendData:data];
    const char *bytes = self.buffer.bytes;
    NSUInteger length = self.buffer.length;
    NSUInteger start = 0;
    for (NSUInteger i = 0; i < length; i++) {
        if (bytes[i] != '\n') continue;
        NSData *lineData = [self.buffer subdataWithRange:NSMakeRange(start, i - start)];
        [self emitLineData:lineData];
        start = i + 1;
    }
    if (start > 0) [self.buffer replaceBytesInRange:NSMakeRange(0, start) withBytes:NULL length:0];
}

- (void)flushBuffer {
    if (self.buffer.length == 0) return;
    NSData *rest = [self.buffer copy];
    [self.buffer setLength:0];
    [self emitLineData:rest];
}

- (void)emitLineData:(NSData *)lineData {
    NSString *line = [[NSString alloc] initWithData:lineData encoding:NSUTF8StringEncoding];
    if (line == nil) line = [[NSString alloc] initWithData:lineData encoding:NSISOLatin1StringEncoding];
    if (line == nil) return;
    NSString *record = [line stringByAppendingString:@"\n"];
    [self.logFile writeData:[record dataUsingEncoding:NSUTF8StringEncoding]];

    if ([line hasPrefix:@"##stage "]) {
        NSArray<NSString *> *parts = [[line substringFromIndex:8] componentsSeparatedByString:@" "];
        if (parts.count >= 2) {
            NSArray<NSString *> *counts = [parts[0] componentsSeparatedByString:@"/"];
            NSString *name = [[parts subarrayWithRange:NSMakeRange(1, parts.count - 1)] componentsJoinedByString:@" "];
            if (counts.count == 2 && self.onStage) {
                self.onStage(counts[0].integerValue, counts[1].integerValue, name);
            }
        }
    } else if ([line hasPrefix:@"##done "]) {
        self.appPath = Trimmed([line substringFromIndex:7]);
    } else if ([line hasPrefix:@"##error "]) {
        self.errorMessage = Trimmed([line substringFromIndex:8]);
    }
    if (self.onLine) self.onLine(line);
}

@end

#pragma mark - Drop zone

@interface DropZoneView : NSView
@property(nonatomic, copy) void (^onDrop)(NSURL *url);
@property(nonatomic) BOOL highlighted;
@end

@implementation DropZoneView

- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        [self registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
    }
    return self;
}

- (void)setHighlighted:(BOOL)highlighted {
    if (_highlighted == highlighted) return;
    _highlighted = highlighted;
    self.needsDisplay = YES;
}

- (NSURL *)fileURLFromDrag:(id<NSDraggingInfo>)sender {
    NSArray<NSURL *> *urls =
        [sender.draggingPasteboard readObjectsForClasses:@[ [NSURL class] ]
                                                 options:@{NSPasteboardURLReadingFileURLsOnlyKey : @YES}];
    for (NSURL *url in urls) {
        if ([url.pathExtension.lowercaseString isEqualToString:@"exe"]) return url;
    }
    return nil;
}

- (NSDragOperation)draggingEntered:(id<NSDraggingInfo>)sender {
    self.highlighted = [self fileURLFromDrag:sender] != nil;
    return self.highlighted ? NSDragOperationCopy : NSDragOperationNone;
}

- (void)draggingExited:(id<NSDraggingInfo>)__unused sender {
    self.highlighted = NO;
}

- (BOOL)prepareForDragOperation:(id<NSDraggingInfo>)sender {
    return [self fileURLFromDrag:sender] != nil;
}

- (BOOL)performDragOperation:(id<NSDraggingInfo>)sender {
    NSURL *url = [self fileURLFromDrag:sender];
    self.highlighted = NO;
    if (url != nil && self.onDrop) self.onDrop(url);
    return url != nil;
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect box = NSInsetRect(self.bounds, 2, 2);
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:box xRadius:14 yRadius:14];
    path.lineWidth = 2;
    CGFloat dashes[2] = {7, 5};
    [path setLineDash:dashes count:2 phase:0];
    NSColor *accent = [NSColor controlAccentColor];
    [[accent colorWithAlphaComponent:self.highlighted ? 0.10 : 0.04] setFill];
    [path fill];
    [(self.highlighted ? accent : [NSColor tertiaryLabelColor]) setStroke];
    [path stroke];
}

@end

#pragma mark - Controller

@interface InstallerController : NSObject <NSApplicationDelegate, NSWindowDelegate>
@property(nonatomic, strong) NSWindow *window;
@property(nonatomic, strong) NSView *content;
@property(nonatomic, strong) Pipeline *pipeline;
@property(nonatomic, copy) NSURL *installerURL;
@property(nonatomic, copy) NSString *builtAppPath;
@property(nonatomic, copy) NSString *installedAppPath;
@property(nonatomic, copy) NSString *logPath;
@property(nonatomic, strong) NSMutableArray<NSString *> *missingItems;

@property(nonatomic, strong) NSTextField *prereqHint;

@property(nonatomic, strong) NSTextField *fileNameLabel;
@property(nonatomic, strong) NSTextField *validationLabel;
@property(nonatomic, strong) NSButton *buildButton;

@property(nonatomic, strong) NSTextField *stageLabel;
@property(nonatomic, strong) NSProgressIndicator *progress;
@property(nonatomic, strong) NSTextView *logView;
@property(nonatomic, strong) NSButton *cancelButton;

@property(nonatomic, strong) NSTextField *donePathLabel;
@property(nonatomic, strong) NSButton *moveButton;
@end

@implementation InstallerController

#pragma mark Window and pages

- (void)applicationDidFinishLaunching:(NSNotification *)__unused notification {
    [self buildMenu];
    [self buildWindow];
    AppendInstallerLog(
        [NSString stringWithFormat:@"launch: %@ (bundle %@)", self.window.title, [[NSBundle mainBundle] bundlePath]]);
    AppendInstallerLog(@"window: shown at 680x620, title 'Te Tāone 3000 Installer'");
    [self checkPrerequisites:self];
    [NSApp activateIgnoringOtherApps:YES];
}

- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)__unused application {
    return YES;
}

- (void)buildMenu {
    NSMenu *bar = [[NSMenu alloc] init];
    NSMenuItem *appItem = [[NSMenuItem alloc] init];
    [bar addItem:appItem];
    NSMenu *appMenu = [[NSMenu alloc] init];
    [appMenu addItemWithTitle:@"About Te Tāone 3000 Installer"
                       action:@selector(orderFrontStandardAboutPanel:)
                keyEquivalent:@""];
    [appMenu addItem:[NSMenuItem separatorItem]];
    [appMenu addItemWithTitle:@"Quit Te Tāone 3000 Installer" action:@selector(terminate:) keyEquivalent:@"q"];
    appItem.submenu = appMenu;
    NSApp.mainMenu = bar;
}

- (void)buildWindow {
    NSRect frame = NSMakeRect(0, 0, 680, 620);
    self.window = [[NSWindow alloc] initWithContentRect:frame
                                              styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                        NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                                backing:NSBackingStoreBuffered
                                                  defer:NO];
    self.window.title = @"Te Tāone 3000 Installer";
    self.window.delegate = self;
    self.window.minSize = NSMakeSize(680, 560);
    self.content = self.window.contentView;
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
}

- (void)showPage:(NSView *)page {
    for (NSView *view in [self.content.subviews copy])
        [view removeFromSuperview];
    page.frame = self.content.bounds;
    page.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    [self.content addSubview:page];
}

#pragma mark Prerequisites

- (BOOL)hasCommandLineTools {
    return RunCapturing(@"/usr/bin/xcode-select", @[ @"-p" ], NULL) == 0;
}

- (NSArray<NSString *> *)prerequisiteProblems {
    NSMutableArray<NSString *> *problems = [NSMutableArray array];
    BOOL clt = [self hasCommandLineTools] && RunCapturing(@"/usr/bin/xcrun", @[ @"-f", @"clang" ], NULL) == 0 &&
               [[NSFileManager defaultManager] isExecutableFileAtPath:@"/usr/bin/install_name_tool"];
    BOOL python = RunCapturing(@"/usr/bin/python3",
                               @[ @"-c", @"import sys, venv; sys.exit(sys.version_info < (3, 9))" ], NULL) == 0;
    if (!clt) [problems addObject:@"Xcode Command Line Tools (clang, install_name_tool)"];
    if (!python) [problems addObject:@"the Python 3 that comes with the Xcode Command Line Tools"];
    return problems;
}

- (void)checkPrerequisites:(id)__unused sender {
    self.missingItems = [[self prerequisiteProblems] mutableCopy];
    AppendInstallerLog(self.missingItems.count == 0
                           ? @"prerequisites: ok (Xcode Command Line Tools, clang, /usr/bin/python3)"
                           : [NSString stringWithFormat:@"prerequisites: missing %@",
                                                        [self.missingItems componentsJoinedByString:@", "]]);
    if (self.missingItems.count == 0) {
        [self showDropPage];
        return;
    }
    [self showPrereqPage];
}

- (void)showPrereqPage {
    NSView *page = [[NSView alloc] initWithFrame:self.content.bounds];

    NSImageView *icon = [[NSImageView alloc] initWithFrame:NSMakeRect(28, 540, 56, 56)];
    icon.image = [NSImage imageNamed:NSImageNameCaution];
    icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    icon.autoresizingMask = NSViewMinYMargin;
    [page addSubview:icon];

    NSTextField *title = MakeLabel(NSMakeRect(100, 556, 552, 32), @"One thing to install first", 24, YES, nil);
    title.autoresizingMask = NSViewMinYMargin;
    [page addSubview:title];

    NSTextField *body =
        MakeLabel(NSMakeRect(28, 380, 624, 150),
                  @"Te Tāone 3000 builds the game on your Mac, so it needs Apple's free Xcode Command Line "
                  @"Tools. They come with the developer command-line versions of clang and Python, nothing else.\n\n"
                  @"It is a one-time download of a few hundred megabytes. You do not need all of Xcode.",
                  14, NO, nil);
    body.autoresizingMask = NSViewMinYMargin;
    [page addSubview:body];

    NSTextField *list = MakeLabel(NSMakeRect(28, 300, 624, 70), @"", 13, NO, [NSColor secondaryLabelColor]);
    list.autoresizingMask = NSViewMinYMargin;
    [page addSubview:list];

    NSButton *install = [NSButton buttonWithTitle:@"Install Command Line Tools"
                                           target:self
                                           action:@selector(installCommandLineTools:)];
    install.frame = NSMakeRect(28, 240, 260, 34);
    install.bezelStyle = NSBezelStyleRounded;
    install.keyEquivalent = @"\r";
    install.autoresizingMask = NSViewMinYMargin;
    [page addSubview:install];

    NSButton *recheck = [NSButton buttonWithTitle:@"Check again" target:self action:@selector(checkPrerequisites:)];
    recheck.frame = NSMakeRect(300, 240, 140, 34);
    recheck.bezelStyle = NSBezelStyleRounded;
    recheck.autoresizingMask = NSViewMinYMargin;
    [page addSubview:recheck];

    NSTextField *hint = MakeLabel(NSMakeRect(28, 90, 624, 130), @"", 12, NO, [NSColor secondaryLabelColor]);
    hint.autoresizingMask = NSViewMinYMargin;
    [page addSubview:hint];

    self.prereqHint = hint;
    [self updatePrereqList:list];
    [self showPage:page];
}

- (void)updatePrereqList:(NSTextField *)list {
    NSMutableString *text = [NSMutableString string];
    BOOL clt = [self hasCommandLineTools];
    BOOL python =
        RunCapturing(@"/usr/bin/python3", @[ @"-c", @"import sys; sys.exit(sys.version_info < (3, 9))" ], NULL) == 0;
    [text appendFormat:@"%@ Xcode Command Line Tools\n", clt ? @"✓" : @"✗"];
    [text appendFormat:@"%@ Python 3 (Apple's)\n", python ? @"✓" : @"✗"];
    [text appendString:@"✓ macOS 15 or later, Apple Silicon"];
    list.stringValue = text;
    self.prereqHint.stringValue = @"After the download finishes, click Check again. If macOS says the "
                                   "tools are already installed, click Check again anyway.";
}

- (void)installCommandLineTools:(id)__unused sender {
    NSTask *task = [[NSTask alloc] init];
    task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/xcode-select"];
    task.arguments = @[ @"--install" ];
    NSError *error = nil;
    if (![task launchAndReturnError:&error]) {
        self.prereqHint.stringValue = @"macOS could not open the installation. Run xcode-select --install in Terminal.";
        return;
    }
    [task waitUntilExit];
    self.prereqHint.stringValue = task.terminationStatus == 0
                                      ? @"Follow Apple's prompt, then click Check again when it finishes."
                                      : @"Apple says the tools may already be installed or being installed. "
                                        @"Click Check again.";
}

#pragma mark Drop page

- (void)showDropPage {
    NSView *page = [[NSView alloc] initWithFrame:self.content.bounds];

    NSTextField *title = MakeLabel(NSMakeRect(28, 560, 624, 32), @"Te Tāone 3000", 24, YES, nil);
    title.autoresizingMask = NSViewMinYMargin;
    [page addSubview:title];

    NSTextField *subtitle =
        MakeLabel(NSMakeRect(28, 500, 624, 52),
                  @"SimCity 3000 Unlimited on your Mac, built from the copy you already own. Everything happens on "
                  @"this Mac; nothing is uploaded.",
                  13, NO, [NSColor secondaryLabelColor]);
    subtitle.autoresizingMask = NSViewMinYMargin;
    [page addSubview:subtitle];

    DropZoneView *zone = [[DropZoneView alloc] initWithFrame:NSMakeRect(28, 280, 624, 200)];
    zone.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [page addSubview:zone];

    NSTextField *dropTitle = MakeLabel(NSMakeRect(24, 108, 576, 48),
                                       @"Drop your GOG SimCity 3000 Unlimited installer (.exe) here", 17, YES, nil);
    dropTitle.alignment = NSTextAlignmentCenter;
    dropTitle.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [zone addSubview:dropTitle];

    NSTextField *dropHint =
        MakeLabel(NSMakeRect(24, 74, 576, 24), @"or choose the file below", 12, NO, [NSColor secondaryLabelColor]);
    dropHint.alignment = NSTextAlignmentCenter;
    dropHint.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [zone addSubview:dropHint];

    NSTextField *chosen =
        MakeLabel(NSMakeRect(24, 24, 576, 40), @"No file chosen yet", 13, NO, [NSColor secondaryLabelColor]);
    chosen.alignment = NSTextAlignmentCenter;
    chosen.lineBreakMode = NSLineBreakByTruncatingMiddle;
    chosen.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
    [zone addSubview:chosen];

    __weak InstallerController *weakSelf = self;
    zone.onDrop = ^(NSURL *url) {
      [weakSelf useInstallerAtURL:url];
    };

    NSButton *choose = [NSButton buttonWithTitle:@"Choose…" target:self action:@selector(chooseInstaller:)];
    choose.frame = NSMakeRect(28, 228, 120, 34);
    choose.bezelStyle = NSBezelStyleRounded;
    choose.autoresizingMask = NSViewMinYMargin;
    [page addSubview:choose];

    NSButton *build = [NSButton buttonWithTitle:@"Build" target:self action:@selector(beginBuild:)];
    build.frame = NSMakeRect(532, 228, 120, 34);
    build.bezelStyle = NSBezelStyleRounded;
    build.keyEquivalent = @"\r";
    build.enabled = NO;
    build.autoresizingMask = NSViewMinXMargin | NSViewMinYMargin;
    [page addSubview:build];

    NSTextField *status = MakeLabel(NSMakeRect(28, 170, 624, 44), @"", 13, NO, [NSColor secondaryLabelColor]);
    status.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [page addSubview:status];

    NSTextField *footnote =
        MakeLabel(NSMakeRect(28, 28, 624, 110),
                  @"The first build takes about 3 minutes and needs roughly 5 GB of free space. The app it makes "
                  @"contains your own game files, so keep it on this Mac and do not share it.",
                  12, NO, [NSColor tertiaryLabelColor]);
    footnote.autoresizingMask = NSViewWidthSizable | NSViewMaxYMargin;
    [page addSubview:footnote];

    self.fileNameLabel = chosen;
    self.validationLabel = status;
    self.buildButton = build;

    if (self.installerURL != nil) [self refreshInstallerLabels];
    [self showPage:page];
}

- (void)chooseInstaller:(id)__unused sender {
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.canChooseDirectories = NO;
    panel.canChooseFiles = YES;
    panel.allowsMultipleSelection = NO;
    panel.message = @"Choose your GOG SimCity 3000 Unlimited installer";
    panel.prompt = @"Use this installer";
    UTType *exe = [UTType typeWithFilenameExtension:@"exe"];
    if (exe != nil) panel.allowedContentTypes = @[ exe ];
    if ([panel runModal] == NSModalResponseOK && panel.URL != nil) [self useInstallerAtURL:panel.URL];
}

- (void)refreshInstallerLabels {
    self.fileNameLabel.stringValue = self.installerURL.path.lastPathComponent ?: @"";
    self.fileNameLabel.textColor = [NSColor labelColor];
    self.validationLabel.stringValue = @"";
    self.buildButton.enabled = NO;
}

- (void)useInstallerAtURL:(NSURL *)url {
    self.installerURL = url;
    self.builtAppPath = nil;
    self.installedAppPath = nil;
    AppendInstallerLog([NSString stringWithFormat:@"installer chosen: %@", url.path]);
    [self refreshInstallerLabels];
    self.validationLabel.stringValue = [NSString stringWithFormat:@"Checking %@…", url.path.lastPathComponent];

    __weak InstallerController *weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      NSString *summary = nil;
      BOOL usable = [weakSelf validateInstaller:url summary:&summary known:NULL];
      dispatch_async(dispatch_get_main_queue(), ^{
        InstallerController *strongSelf = weakSelf;
        if (strongSelf == nil || strongSelf.installerURL != url) return;
        strongSelf.validationLabel.stringValue = summary ?: @"";
        strongSelf.validationLabel.textColor = usable ? [NSColor secondaryLabelColor] : [NSColor systemRedColor];
        strongSelf.buildButton.enabled = usable;
        AppendInstallerLog(
            [NSString stringWithFormat:@"installer check: %@ (%@)", usable ? @"usable" : @"rejected", summary ?: @""]);
      });
    });
}

- (BOOL)validateInstaller:(NSURL *)url summary:(NSString **)summary known:(BOOL *)known {
    NSFileManager *fm = [NSFileManager defaultManager];
    if (![fm isReadableFileAtPath:url.path]) {
        if (summary) *summary = @"That file can't be read. Is it still on this Mac?";
        return NO;
    }
    NSDictionary *attributes = [fm attributesOfItemAtPath:url.path error:NULL];
    unsigned long long size = [attributes fileSize];
    if (size < (50ULL << 20)) {
        if (summary) *summary = @"That file is too small to be the GOG installer (it should be about 560 MB).";
        return NO;
    }
    NSFileHandle *handle = [NSFileHandle fileHandleForReadingAtPath:url.path];
    NSData *magic = [handle readDataOfLength:2];
    [handle closeFile];
    NSString *magicText = [[NSString alloc] initWithData:magic encoding:NSISOLatin1StringEncoding];
    if (![magicText isEqualToString:@"MZ"]) {
        if (summary) *summary = @"That isn't a Windows installer (.exe) file.";
        return NO;
    }
    NSString *sha = nil;
    int status = RunCapturing(@"/usr/bin/shasum", @[ @"-a", @"256", url.path ], &sha);
    NSString *hash = status == 0 ? [[sha componentsSeparatedByString:@" "] firstObject] : nil;
    BOOL inList = NO;
    NSString *listPath =
        [[[NSBundle mainBundle] resourcePath] stringByAppendingPathComponent:@"src/packaging/known_installers.sha256"];
    NSString *list = [NSString stringWithContentsOfFile:listPath encoding:NSUTF8StringEncoding error:NULL] ?: @"";
    for (NSString *line in [list componentsSeparatedByString:@"\n"]) {
        NSString *entry = Trimmed(line);
        if (entry.length == 0 || [entry hasPrefix:@"#"]) continue;
        NSString *listedHash = [entry componentsSeparatedByString:@" "].firstObject;
        if (hash != nil && [listedHash isEqualToString:hash]) inList = YES;
    }
    if (known != NULL) *known = inList;

    NSString *name = url.path.lastPathComponent.lowercaseString;
    BOOL plausibleName = [name containsString:@"simcity"] && [name containsString:@"3000"];
    if (!inList && !plausibleName) {
        if (summary) {
            *summary = @"That doesn't look like the GOG SimCity 3000 Unlimited installer. "
                       @"Look for setup_simcity_3000_unlimited_2.0.949(a)….exe in your GOG library.";
        }
        return NO;
    }
    if (summary) {
        *summary = inList
                       ? [NSString stringWithFormat:@"GOG 2.0.949(a) installer · %@ · ready to build", HumanSize(size)]
                       : [NSString stringWithFormat:@"%@ · this build is not the known GOG 2.0.949(a) "
                                                    @"one, so the game files are checked after extraction",
                                                    HumanSize(size)];
    }
    return YES;
}

#pragma mark Build

- (void)beginBuild:(id)__unused sender {
    if (self.installerURL == nil || self.pipeline != nil) return;
    NSString *stageDir =
        HomePath([NSString stringWithFormat:@"Library/Application Support/%@/installer-stage", kWorkDirName]);
    Pipeline *pipeline = [[Pipeline alloc] init];
    [pipeline configureBundledTools];
    pipeline.installerPath = self.installerURL.path;
    pipeline.stageDir = stageDir;
    self.pipeline = pipeline;
    AppendInstallerLog([NSString stringWithFormat:@"build start: out %@", stageDir]);
    [self showBuildPage];
    self.logView.string = @"";
    self.stageLabel.stringValue = @"Preparing…";
    self.progress.doubleValue = 0;
    self.logPath = HomePath(@"Library/Logs/Te Taone 3000/installer.log");

    __weak InstallerController *weakSelf = self;
    pipeline.onLine = ^(NSString *line) {
      dispatch_async(dispatch_get_main_queue(), ^{
        [weakSelf appendLogLine:line];
      });
    };
    pipeline.onStage = ^(NSInteger step, NSInteger total, NSString *name) {
      dispatch_async(dispatch_get_main_queue(), ^{
        InstallerController *strongSelf = weakSelf;
        if (strongSelf == nil) return;
        strongSelf.stageLabel.stringValue =
            [NSString stringWithFormat:@"%@ — step %ld of %ld", Capitalized(name), (long)step, (long)total];
        strongSelf.progress.doubleValue = total > 0 ? (double)step / (double)total : 0;
      });
    };
    pipeline.onFinish = ^(int status) {
      dispatch_async(dispatch_get_main_queue(), ^{
        [weakSelf buildFinished:status];
      });
    };

    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      NSError *error = nil;
      if (![pipeline prepareSourcesWithError:&error]) {
          dispatch_async(dispatch_get_main_queue(), ^{
            [weakSelf buildFailedWithMessage:error.localizedDescription ?: @"Could not prepare the sources."];
          });
          return;
      }
      dispatch_async(dispatch_get_main_queue(), ^{
        [weakSelf appendLogLine:[NSString stringWithFormat:@"[installer] sources: %@", pipeline.srcRoot]];
      });
      NSError *startError = nil;
      if (![pipeline startWithError:&startError]) {
          dispatch_async(dispatch_get_main_queue(), ^{
            [weakSelf buildFailedWithMessage:startError.localizedDescription ?: @"Could not start the build."];
          });
      }
    });
}

- (void)showBuildPage {
    NSView *page = [[NSView alloc] initWithFrame:self.content.bounds];

    NSTextField *stageLabel = MakeLabel(NSMakeRect(28, 572, 624, 26), @"Preparing…", 15, YES, nil);
    stageLabel.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [page addSubview:stageLabel];

    NSProgressIndicator *bar = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(28, 548, 624, 14)];
    bar.style = NSProgressIndicatorStyleBar;
    bar.indeterminate = NO;
    bar.minValue = 0;
    bar.maxValue = 1;
    bar.doubleValue = 0;
    bar.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [page addSubview:bar];

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(28, 76, 624, 452)];
    scroll.hasVerticalScroller = YES;
    scroll.borderType = NSBezelBorder;
    scroll.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
    NSTextView *log = [[NSTextView alloc] initWithFrame:scroll.bounds];
    log.editable = NO;
    log.selectable = YES;
    log.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    log.verticallyResizable = YES;
    log.horizontallyResizable = NO;
    log.autoresizingMask = NSViewWidthSizable;
    log.textContainer.widthTracksTextView = YES;
    log.textContainer.containerSize = NSMakeSize(scroll.bounds.size.width, CGFLOAT_MAX);
    scroll.documentView = log;
    [page addSubview:scroll];

    NSButton *cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancelBuild:)];
    cancel.frame = NSMakeRect(28, 26, 110, 34);
    cancel.bezelStyle = NSBezelStyleRounded;
    cancel.autoresizingMask = NSViewMaxYMargin;
    [page addSubview:cancel];

    self.stageLabel = stageLabel;
    self.progress = bar;
    self.logView = log;
    self.cancelButton = cancel;
    [self showPage:page];
}

- (void)appendLogLine:(NSString *)line {
    if (self.logView == nil) return;
    NSTextStorage *storage = self.logView.textStorage;
    NSAttributedString *chunk = [[NSAttributedString alloc] initWithString:[line stringByAppendingString:@"\n"]
                                                                attributes:@{
                                                                    NSFontAttributeName : self.logView.font,
                                                                    NSForegroundColorAttributeName : [NSColor textColor]
                                                                }];
    [storage appendAttributedString:chunk];
    [self.logView scrollRangeToVisible:NSMakeRange(storage.length, 0)];
}

- (void)cancelBuild:(id)__unused sender {
    if (self.pipeline == nil) return;
    self.cancelButton.enabled = NO;
    self.stageLabel.stringValue = @"Cancelling…";
    [self.pipeline cancel];
}

- (void)buildFinished:(int)status {
    Pipeline *pipeline = self.pipeline;
    self.pipeline = nil;
    if (status == 0 && pipeline.appPath.length > 0 && IsDirectory(pipeline.appPath)) {
        self.builtAppPath = pipeline.appPath;
        self.progress.doubleValue = 1;
        self.stageLabel.stringValue = @"Done";
        [self showDonePage];
        return;
    }
    if (pipeline.cancelled) {
        self.validationLabel.stringValue = @"Build cancelled. You can try again.";
        [self showDropPage];
        return;
    }
    [self buildFailedWithMessage:pipeline.errorMessage.length > 0 ? pipeline.errorMessage : nil];
}

- (void)buildFailedWithMessage:(NSString *)message {
    Pipeline *pipeline = self.pipeline;
    self.pipeline = nil;
    NSString *raw = message.length > 0 ? message : (pipeline.errorMessage.length > 0 ? pipeline.errorMessage : @"");
    NSString *friendly = [self friendlyMessageFor:raw];
    self.stageLabel.stringValue = @"Stopped";
    self.progress.doubleValue = 0;
    self.cancelButton.enabled = YES;

    __weak InstallerController *weakSelf = self;
    NSAlert *alert = [[NSAlert alloc] init];
    alert.alertStyle = NSAlertStyleWarning;
    alert.messageText = @"The build didn't finish";
    alert.informativeText =
        [NSString stringWithFormat:@"%@\n\nFull log: %@", friendly,
                                   self.logPath ?: HomePath(@"Library/Logs/Te Taone 3000/installer.log")];
    [alert addButtonWithTitle:@"Copy log"];
    [alert addButtonWithTitle:@"Close"];
    NSModalResponse response = [alert runModal];
    if (response == NSAlertFirstButtonReturn) [self copyLogToPasteboard];
    if (self.pipeline == nil && self.builtAppPath == nil) {
        dispatch_async(dispatch_get_main_queue(), ^{
          if (weakSelf.window.isVisible) [weakSelf showDropPage];
        });
    }
}

- (NSString *)friendlyMessageFor:(NSString *)raw {
    NSString *text = raw.length > 0 ? raw : @"Something went wrong while building the app.";
    if ([text containsString:@"does not contain Apps/SC3U.exe"]) {
        return @"That installer doesn't contain the SimCity 3000 Unlimited game files. "
               @"Use the GOG offline backup installer for SimCity 3000 Unlimited.";
    }
    if ([text containsString:@"is not GOG 2.0.949(a)"]) {
        return @"The game files in that installer aren't version 2.0.949(a), which is the release this "
               @"project can build. Update it from GOG and try again.";
    }
    if ([text containsString:@"Command Line Tools"]) {
        return @"The Xcode Command Line Tools got out of date or incomplete. Run xcode-select --install, "
               @"then reopen this installer.";
    }
    if ([text containsString:@"No space left"] || [text containsString:@"disk is full"]) {
        return @"The disk is full. Free about 5 GB and try again.";
    }
    return text;
}

- (void)copyLogToPasteboard {
    NSString *path = self.logPath ?: HomePath(@"Library/Logs/Te Taone 3000/installer.log");
    NSString *text = [NSString stringWithContentsOfFile:path encoding:NSUTF8StringEncoding error:NULL];
    NSPasteboard *pasteboard = [NSPasteboard generalPasteboard];
    [pasteboard clearContents];
    [pasteboard setString:text.length > 0 ? text : path forType:NSPasteboardTypeString];
}

#pragma mark Done page

- (void)showDonePage {
    NSView *page = [[NSView alloc] initWithFrame:self.content.bounds];

    NSImageView *icon = [[NSImageView alloc] initWithFrame:NSMakeRect(28, 414, 112, 112)];
    icon.image = [[NSWorkspace sharedWorkspace] iconForFile:self.builtAppPath ?: @"/"];
    icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    icon.autoresizingMask = NSViewMinYMargin;
    [page addSubview:icon];

    NSTextField *title = MakeLabel(NSMakeRect(160, 486, 492, 34), @"Te Tāone 3000 is ready", 24, YES, nil);
    title.autoresizingMask = NSViewMinYMargin;
    [page addSubview:title];

    NSTextField *body =
        MakeLabel(NSMakeRect(160, 420, 492, 62),
                  @"Your game is built. Move the app to Applications to keep it with your other apps, or open it "
                  @"straight away.",
                  13, NO, [NSColor secondaryLabelColor]);
    body.autoresizingMask = NSViewMinYMargin;
    [page addSubview:body];

    NSButton *move = [NSButton buttonWithTitle:@"Move to Applications"
                                        target:self
                                        action:@selector(moveToApplications:)];
    move.frame = NSMakeRect(28, 300, 200, 36);
    move.bezelStyle = NSBezelStyleRounded;
    move.keyEquivalent = @"\r";
    [page addSubview:move];

    NSButton *reveal = [NSButton buttonWithTitle:@"Show in Finder" target:self action:@selector(revealInFinder:)];
    reveal.frame = NSMakeRect(240, 300, 160, 36);
    reveal.bezelStyle = NSBezelStyleRounded;
    [page addSubview:reveal];

    NSButton *open = [NSButton buttonWithTitle:@"Open" target:self action:@selector(openApp:)];
    open.frame = NSMakeRect(412, 300, 120, 36);
    open.bezelStyle = NSBezelStyleRounded;
    [page addSubview:open];

    NSTextField *reminder =
        MakeLabel(NSMakeRect(28, 210, 624, 66),
                  @"This app contains your own game files, so keep it on this Mac and don't share or upload it. "
                  @"Your saved cities and settings stay in ~/Library/Application Support/Te Taone 3000/.",
                  12, NO, [NSColor secondaryLabelColor]);
    [page addSubview:reminder];

    NSTextField *path =
        MakeLabel(NSMakeRect(28, 150, 624, 40), self.builtAppPath ?: @"", 11, NO, [NSColor tertiaryLabelColor]);
    path.lineBreakMode = NSLineBreakByTruncatingMiddle;
    path.stringValue = self.installedAppPath.length > 0 ? self.installedAppPath : (self.builtAppPath ?: @"");
    [page addSubview:path];

    self.donePathLabel = path;
    self.moveButton = move;
    [self showPage:page];
}

- (void)moveToApplications:(id)__unused sender {
    if (self.builtAppPath.length == 0) return;
    NSString *root = @"/Applications";
    if (access(root.fileSystemRepresentation, W_OK) != 0) root = HomePath(@"Applications");
    NSString *destination = [root stringByAppendingPathComponent:[kAppName stringByAppendingString:@".app"]];
    self.moveButton.enabled = NO;
    self.moveButton.title = @"Moving…";

    __weak InstallerController *weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      NSString *problem = [weakSelf installBuiltAppFrom:weakSelf.builtAppPath to:destination];
      dispatch_async(dispatch_get_main_queue(), ^{
        InstallerController *strongSelf = weakSelf;
        if (strongSelf == nil) return;
        strongSelf.moveButton.enabled = YES;
        if (problem != nil) {
            strongSelf.moveButton.title = @"Move to Applications";
            NSAlert *alert = [[NSAlert alloc] init];
            alert.messageText = @"Couldn't move the app";
            alert.informativeText = problem;
            [alert runModal];
            return;
        }
        strongSelf.installedAppPath = destination;
        strongSelf.moveButton.title = @"Moved ✓";
        if (strongSelf.donePathLabel != nil) strongSelf.donePathLabel.stringValue = destination;
      });
    });
}

- (NSString *)installBuiltAppFrom:(NSString *)source to:(NSString *)destination {
    NSFileManager *fm = [NSFileManager defaultManager];
    if ([fm fileExistsAtPath:destination]) {
        NSString *plist = [destination stringByAppendingPathComponent:@"Contents/Info.plist"];
        NSString *identifier = nil;
        RunCapturing(@"/usr/libexec/PlistBuddy", @[ @"-c", @"Print :CFBundleIdentifier", plist ], &identifier);
        if (![identifier isEqualToString:kBundleID]) {
            return [NSString stringWithFormat:@"%@ already exists and wasn't made by this installer. "
                                              @"Move or rename it first.",
                                              destination];
        }
        if (![fm removeItemAtPath:destination error:NULL]) {
            return [NSString stringWithFormat:@"%@ couldn't be replaced. Check its permissions.", destination];
        }
    }
    NSString *temporary = [destination stringByAppendingString:@".installing"];
    [fm removeItemAtPath:temporary error:NULL];
    if (RunCapturing(@"/usr/bin/ditto", @[ source, temporary ], NULL) != 0) {
        [fm removeItemAtPath:temporary error:NULL];
        return @"Copying the app failed. Is the disk full?";
    }
    if (![fm moveItemAtPath:temporary toPath:destination error:NULL]) {
        [fm removeItemAtPath:temporary error:NULL];
        return @"The app was copied but couldn't be put in place.";
    }
    return nil;
}

- (NSString *)currentAppPath {
    return self.installedAppPath.length > 0 ? self.installedAppPath : self.builtAppPath;
}

- (void)openApp:(id)__unused sender {
    NSString *path = [self currentAppPath];
    if (path.length == 0) return;
    [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:path]];
}

- (void)revealInFinder:(id)__unused sender {
    NSString *app = [self currentAppPath];
    if (app == nil) return;
    NSString *folder =
        HomePath([NSString stringWithFormat:@"Library/Application Support/%@/Move to Applications", kWorkDirName]);
    NSFileManager *fm = [NSFileManager defaultManager];
    [fm removeItemAtPath:folder error:NULL];
    [fm createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:NULL];
    NSString *escapedFolder = [folder stringByReplacingOccurrencesOfString:@"\"" withString:@"\\\""];
    NSString *escapedApp = [app stringByReplacingOccurrencesOfString:@"\"" withString:@"\\\""];
    NSString *script =
        [NSString stringWithFormat:@"tell application \"Finder\"\n"
                                   @"  set dest to POSIX file \"%@\"\n"
                                   @"  set box to POSIX file \"%@\"\n"
                                   @"  set a to make new alias file at box to (POSIX file \"%@\")\n"
                                   @"  set name of a to \"%@.app\"\n"
                                   @"  set b to make new alias file at box to (POSIX file \"/Applications\")\n"
                                   @"  set name of b to \"Applications\"\n"
                                   @"end tell",
                                   escapedFolder, escapedFolder, escapedApp, kAppName];
    int status = RunCapturing(@"/usr/bin/osascript", @[ @"-e", script ], NULL);
    if (status != 0) {
        [fm createSymbolicLinkAtPath:[folder stringByAppendingPathComponent:[kAppName stringByAppendingString:@".app"]]
                 withDestinationPath:app
                               error:NULL];
        [fm createSymbolicLinkAtPath:[folder stringByAppendingPathComponent:@"Applications"]
                 withDestinationPath:@"/Applications"
                               error:NULL];
    }
    [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:folder]];
}

@end

#pragma mark - CLI

static void PrintCLI(NSString *format, ...) {
    va_list args;
    va_start(args, format);
    NSString *text = [[NSString alloc] initWithFormat:format arguments:args];
    va_end(args);
    fputs([text stringByAppendingString:@"\n"].UTF8String, stdout);
    fflush(stdout);
}

static int RunCLI(NSArray<NSString *> *argv) {
    NSString *installer = ValueForOption(argv, @"--installer");
    NSString *out = ValueForOption(argv, @"--out");
    NSString *cache = ValueForOption(argv, @"--cache");
    if (installer.length == 0 || out.length == 0) {
        fprintf(stderr, "usage: TeTaoneInstaller --cli --installer <gog-setup.exe> --out <dir> [--cache <dir>]\n");
        return 2;
    }
    NSString *installerPath = ExpandPath(installer);
    if (!IsFile(installerPath)) {
        fprintf(stderr, "error: installer not found: %s\n", installerPath.UTF8String);
        return 2;
    }
    Pipeline *pipeline = [[Pipeline alloc] init];
    [pipeline configureBundledTools];
    pipeline.installerPath = installerPath;
    pipeline.stageDir = ExpandPath(out);
    pipeline.cacheDir = cache.length > 0 ? ExpandPath(cache) : nil;

    PrintCLI(@"[installer] bundled tools: %@", pipeline.toolsDir);
    PrintCLI(@"[installer] SDL3: %@", pipeline.sdl3Dir);
    PrintCLI(@"[installer] wheels: %@", pipeline.wheelsDir);
    PrintCLI(@"[installer] output: %@", pipeline.stageDir);
    NSError *error = nil;
    if (![pipeline prepareSourcesWithError:&error]) {
        fprintf(stderr, "error: %s\n", (error.localizedDescription ?: @"could not prepare sources").UTF8String);
        return 1;
    }
    PrintCLI(@"[installer] build sources: %@", pipeline.srcRoot);
    int status = [pipeline runHeadlessWithError:&error];
    if (error != nil) fprintf(stderr, "error: %s\n", error.localizedDescription.UTF8String);
    return status;
}

#pragma mark - main

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        NSMutableArray<NSString *> *arguments = [NSMutableArray array];
        for (int i = 0; i < argc; i++) {
            [arguments addObject:[NSString stringWithUTF8String:argv[i]] ?: @""];
        }
        if ([arguments containsObject:@"--cli"]) return RunCLI(arguments);

        NSApplication *application = [NSApplication sharedApplication];
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];
        InstallerController *controller = [[InstallerController alloc] init];
        application.delegate = controller;
        [application run];
    }
    return 0;
}
