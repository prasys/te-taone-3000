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
static const CGFloat kPageW = 740;
static const CGFloat kPageH = 630;
static const CGFloat kMargin = 36;
static const CGFloat kButtonH = 36;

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

static NSString *HumanSize(unsigned long long bytes) {
    if (bytes >= (1ULL << 30)) return [NSString stringWithFormat:@"%.1f GB", (double)bytes / (double)(1ULL << 30)];
    return [NSString stringWithFormat:@"%llu MB", (bytes + (1ULL << 20) - 1) >> 20];
}

/* The mockup palette: white/sea-glass in light mode, charcoal/muted teal in dark mode. */
static NSColor *Dyn(NSColor *light, NSColor *dark) {
    return [NSColor colorWithName:nil
                  dynamicProvider:^NSColor *(NSAppearance *appearance) {
                    NSAppearanceName match = [appearance
                        bestMatchFromAppearancesWithNames:@[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]];
                    return [match isEqualToString:NSAppearanceNameDarkAqua] ? dark : light;
                  }];
}

static NSColor *PageColor(void) {
    return Dyn([NSColor colorWithSRGBRed:1.0 green:1.0 blue:1.0 alpha:1.0], [NSColor colorWithSRGBRed:0.125
                                                                                                green:0.161
                                                                                                 blue:0.176
                                                                                                alpha:1.0]);
}
static NSColor *PanelColor(void) {
    return Dyn([NSColor colorWithSRGBRed:0.937 green:0.969 blue:0.961 alpha:1.0], [NSColor colorWithSRGBRed:0.145
                                                                                                      green:0.220
                                                                                                       blue:0.231
                                                                                                      alpha:1.0]);
}
static NSColor *LineColor(void) {
    return Dyn([NSColor colorWithSRGBRed:0.863 green:0.898 blue:0.898 alpha:1.0], [NSColor colorWithSRGBRed:0.227
                                                                                                      green:0.314
                                                                                                       blue:0.322
                                                                                                      alpha:1.0]);
}
static NSColor *TealColor(void) {
    return Dyn([NSColor colorWithSRGBRed:0.031 green:0.498 blue:0.525 alpha:1.0], [NSColor colorWithSRGBRed:0.247
                                                                                                      green:0.714
                                                                                                       blue:0.741
                                                                                                      alpha:1.0]);
}
static NSColor *StatusColor(void) {
    return Dyn([NSColor colorWithSRGBRed:0.910 green:0.957 blue:0.937 alpha:1.0], [NSColor colorWithSRGBRed:0.141
                                                                                                      green:0.255
                                                                                                       blue:0.247
                                                                                                      alpha:1.0]);
}
static NSColor *WarnPanelColor(void) {
    return Dyn([NSColor colorWithSRGBRed:1.0 green:0.965 blue:0.898 alpha:1.0], [NSColor colorWithSRGBRed:0.227
                                                                                                    green:0.196
                                                                                                     blue:0.133
                                                                                                    alpha:1.0]);
}
static NSColor *WarnLineColor(void) {
    return Dyn([NSColor colorWithSRGBRed:0.922 green:0.851 blue:0.706 alpha:1.0], [NSColor colorWithSRGBRed:0.353
                                                                                                      green:0.290
                                                                                                       blue:0.161
                                                                                                      alpha:1.0]);
}
static NSColor *ChipColor(void) {
    return Dyn([NSColor colorWithSRGBRed:1.0 green:1.0 blue:1.0 alpha:1.0], [NSColor colorWithSRGBRed:0.173
                                                                                                green:0.216
                                                                                                 blue:0.231
                                                                                                alpha:1.0]);
}
static NSColor *GreenDotColor(void) {
    return Dyn([NSColor colorWithSRGBRed:0.024 green:0.451 blue:0.373 alpha:1.0], [NSColor colorWithSRGBRed:0.267
                                                                                                      green:0.816
                                                                                                       blue:0.694
                                                                                                      alpha:1.0]);
}
static NSColor *AmberDotColor(void) {
    return Dyn([NSColor colorWithSRGBRed:0.780 green:0.506 blue:0.075 alpha:1.0], [NSColor colorWithSRGBRed:0.949
                                                                                                      green:0.675
                                                                                                       blue:0.224
                                                                                                      alpha:1.0]);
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

static NSTextField *MakeRichLabel(NSRect frame, NSAttributedString *text) {
    NSTextField *field = [[NSTextField alloc] initWithFrame:frame];
    field.bezeled = NO;
    field.drawsBackground = NO;
    field.editable = NO;
    field.selectable = NO;
    field.attributedStringValue = text;
    field.lineBreakMode = NSLineBreakByWordWrapping;
    field.maximumNumberOfLines = 0;
    [field.cell setWraps:YES];
    return field;
}

static NSMutableAttributedString *RichText(NSString *text, NSFontWeight weight, CGFloat size, NSColor *color) {
    NSMutableAttributedString *s =
        [[NSMutableAttributedString alloc] initWithString:text
                                               attributes:@{
                                                   NSFontAttributeName : [NSFont systemFontOfSize:size weight:weight],
                                                   NSForegroundColorAttributeName : color ?: [NSColor labelColor]
                                               }];
    return s;
}

static void AppendRich(NSMutableAttributedString *base, NSString *text, NSFontWeight weight, CGFloat size,
                       NSColor *color) {
    [base appendAttributedString:RichText(text, weight, size, color)];
}

static NSImage *InstallerIcon(void) {
    NSMutableArray<NSString *> *paths = [NSMutableArray array];
    NSString *resource = [[NSBundle mainBundle] pathForResource:@"TeTaone3000" ofType:@"icns"];
    if (resource.length) [paths addObject:resource];
    NSString *bundle = [NSBundle mainBundle].bundlePath;
    if (bundle.length) {
        [paths addObject:[bundle stringByAppendingPathComponent:@"Contents/Resources/TeTaone3000.icns"]];
        [paths addObject:[bundle stringByAppendingPathComponent:@"../Resources/TeTaone3000.icns"]];
    }
    NSString *cwd = [[NSFileManager defaultManager] currentDirectoryPath] ?: @"";
    [paths addObject:[cwd stringByAppendingPathComponent:@"assets/TeTaone3000.icns"]];
    [paths addObject:[cwd stringByAppendingPathComponent:@"docs/images/TeTaone3000-256.png"]];
    for (NSString *path in paths) {
        if (path.length == 0) continue;
        NSImage *image = [[NSImage alloc] initWithContentsOfFile:path];
        if (image) return image;
    }
    return [NSImage imageNamed:NSImageNameApplicationIcon];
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

// Every launch, prerequisite result and build milestone lands in the same log the error page points at.
static void AppendInstallerLog(NSString *message) {
    NSString *path = HomePath(@"Library/Logs/Te Taone 3000/installer.log");
    NSFileManager *files = [NSFileManager defaultManager];
    [files createDirectoryAtPath:[path stringByDeletingLastPathComponent]
        withIntermediateDirectories:YES
                         attributes:nil
                              error:NULL];
    if (![files fileExistsAtPath:path]) [files createFileAtPath:path contents:nil attributes:NULL];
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
    if ([environment[@"HOME"] length] == 0) environment[@"HOME"] = NSHomeDirectory();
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

#pragma mark - Drawing views

@interface PanelView : NSView
@property(nonatomic, strong) NSColor *fillColor;
@property(nonatomic, strong) NSColor *lineColor;
@property(nonatomic) CGFloat radius;
@end

@implementation PanelView
- (instancetype)initWithFrame:(NSRect)frame {
    if ((self = [super initWithFrame:frame])) {
        _fillColor = PanelColor();
        _lineColor = LineColor();
        _radius = 10;
    }
    return self;
}
- (BOOL)isOpaque {
    return NO;
}
- (void)drawRect:(NSRect)__unused dirtyRect {
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 0.5, 0.5)
                                                         xRadius:self.radius
                                                         yRadius:self.radius];
    [self.fillColor setFill];
    [path fill];
    if (self.lineColor) {
        [path setLineWidth:1];
        [self.lineColor setStroke];
        [path stroke];
    }
}
@end

@interface PageView : NSView
@end

@implementation PageView
- (BOOL)isOpaque {
    return YES;
}
- (void)drawRect:(NSRect)__unused dirtyRect {
    [PageColor() setFill];
    NSRectFill(self.bounds);
}
@end

@interface PrimaryButton : NSButton
@end

@implementation PrimaryButton
- (void)drawRect:(NSRect)__unused dirtyRect {
    NSRect box = NSInsetRect(self.bounds, 0.5, 0.5);
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:box xRadius:8 yRadius:8];
    NSColor *fill = self.enabled ? TealColor() : [NSColor disabledControlTextColor];
    if (self.cell.isHighlighted) fill = [fill blendedColorWithFraction:0.18 ofColor:[NSColor blackColor]];
    [fill setFill];
    [path fill];
    NSColor *text = self.enabled ? [NSColor whiteColor] : [NSColor controlTextColor];
    NSDictionary *attrs = @{
        NSFontAttributeName : [NSFont systemFontOfSize:13 weight:NSFontWeightSemibold],
        NSForegroundColorAttributeName : text
    };
    NSSize size = [self.title sizeWithAttributes:attrs];
    NSPoint point = NSMakePoint(NSMidX(self.bounds) - size.width / 2, NSMidY(self.bounds) - size.height / 2);
    [self.title drawAtPoint:point withAttributes:attrs];
}
@end

@interface KeycapView : NSView
@property(nonatomic, copy) NSString *text;
@end

@implementation KeycapView
- (instancetype)initWithFrame:(NSRect)frame text:(NSString *)text {
    if ((self = [super initWithFrame:frame])) _text = [text copy];
    return self;
}
- (void)drawRect:(NSRect)__unused dirtyRect {
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 1, 1) xRadius:5 yRadius:5];
    [ChipColor() setFill];
    [path fill];
    [LineColor() setStroke];
    [path setLineWidth:1];
    [path stroke];
    NSDictionary *attrs = @{
        NSFontAttributeName : [NSFont systemFontOfSize:11 weight:NSFontWeightSemibold],
        NSForegroundColorAttributeName : [NSColor labelColor]
    };
    NSSize size = [self.text sizeWithAttributes:attrs];
    [self.text drawAtPoint:NSMakePoint(NSMidX(self.bounds) - size.width / 2, NSMidY(self.bounds) - size.height / 2)
            withAttributes:attrs];
}
@end

@interface StagePillView : NSView
@property(nonatomic, copy) NSString *stageName;
@property(nonatomic) NSInteger stageState; /* 0 pending, 1 done, 2 active */
@end

@implementation StagePillView
- (instancetype)initWithFrame:(NSRect)frame name:(NSString *)name {
    if ((self = [super initWithFrame:frame])) {
        _stageName = [name copy];
        _stageState = 0;
    }
    return self;
}
- (void)setStageState:(NSInteger)stageState {
    if (_stageState == stageState) return;
    _stageState = stageState;
    self.needsDisplay = YES;
}
- (void)drawRect:(NSRect)__unused dirtyRect {
    BOOL done = self.stageState == 1;
    BOOL active = self.stageState == 2;
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:NSInsetRect(self.bounds, 0.5, 0.5)
                                                         xRadius:8
                                                         yRadius:8];
    if (done || active) {
        [StatusColor() setFill];
        [path fill];
    } else {
        [PageColor() setFill];
        [path fill];
        [LineColor() setStroke];
        [path setLineWidth:1];
        [path stroke];
    }
    if (active) {
        [TealColor() setStroke];
        [path setLineWidth:1.5];
        [path stroke];
    }
    NSString *symbol = done ? @"✓" : (active ? @"◉" : @"○");
    NSColor *symbolColor = done ? GreenDotColor() : (active ? TealColor() : [NSColor tertiaryLabelColor]);
    NSDictionary *symbolAttrs = @{
        NSFontAttributeName : [NSFont systemFontOfSize:12 weight:NSFontWeightSemibold],
        NSForegroundColorAttributeName : symbolColor
    };
    [symbol drawAtPoint:NSMakePoint(14, NSMidY(self.bounds) - 8) withAttributes:symbolAttrs];
    NSDictionary *labelAttrs = @{
        NSFontAttributeName : [NSFont systemFontOfSize:12.5],
        NSForegroundColorAttributeName : done ? GreenDotColor() : [NSColor labelColor]
    };
    [self.stageName drawAtPoint:NSMakePoint(34, NSMidY(self.bounds) - 8) withAttributes:labelAttrs];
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

- (void)drawRect:(NSRect)__unused dirtyRect {
    NSRect box = NSInsetRect(self.bounds, 2, 2);
    NSBezierPath *path = [NSBezierPath bezierPathWithRoundedRect:box xRadius:14 yRadius:14];
    path.lineWidth = 2;
    CGFloat dashes[2] = {7, 5};
    [path setLineDash:dashes count:2 phase:0];
    NSColor *accent = TealColor();
    NSColor *fill = StatusColor();
    [[fill blendedColorWithFraction:self.highlighted ? 0.35 : 0.0 ofColor:accent] setFill];
    [path fill];
    [(self.highlighted ? accent : [accent colorWithAlphaComponent:0.55]) setStroke];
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
@property(nonatomic, strong) NSTextField *stageCountLabel;
@property(nonatomic, strong) NSTextField *stageLeadLabel;
@property(nonatomic, strong) NSProgressIndicator *progress;
@property(nonatomic, strong) NSTextView *logView;
@property(nonatomic, strong) NSScrollView *logScroll;
@property(nonatomic, strong) NSButton *logToggle;
@property(nonatomic, strong) NSButton *cancelButton;
@property(nonatomic, strong) NSMutableArray<StagePillView *> *pills;

@property(nonatomic, strong) NSButton *moveButton;
@property(nonatomic, strong) NSTextField *errorBodyLabel;

- (NSView *)welcomePageMissing:(BOOL)missing;
- (NSView *)dropPageWithName:(NSString *)name size:(NSString *)size status:(NSString *)status enabled:(BOOL)enabled;
- (NSView *)buildPageAtStage:(NSInteger)stage log:(NSArray<NSString *> *)lines;
- (NSView *)donePageWithAppPath:(NSString *)appPath installed:(BOOL)installed;
- (NSView *)errorPageTitle:(NSString *)title body:(NSString *)body;
@end

@implementation InstallerController

#pragma mark Window and pages

- (void)applicationDidFinishLaunching:(NSNotification *)__unused notification {
    [self buildMenu];
    [self buildWindow];
    AppendInstallerLog(
        [NSString stringWithFormat:@"launch: %@ (bundle %@)", self.window.title, [[NSBundle mainBundle] bundlePath]]);
    AppendInstallerLog(@"window: 740x630 content, title 'Te Tāone 3000 Installer'");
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
    NSRect frame = NSMakeRect(0, 0, kPageW, kPageH);
    self.window = [[NSWindow alloc]
        initWithContentRect:frame
                  styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.window.title = @"Te Tāone 3000 Installer";
    self.window.delegate = self;
    self.window.minSize = NSMakeSize(kPageW, kPageH);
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

- (NSTextField *)addHeroTo:(NSView *)page title:(NSString *)title lead:(NSString *)lead iconSize:(CGFloat)iconSize {
    NSImageView *icon =
        [[NSImageView alloc] initWithFrame:NSMakeRect(kMargin, kPageH - 36 - iconSize, iconSize, iconSize)];
    icon.image = InstallerIcon();
    icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    icon.autoresizingMask = NSViewMinYMargin;
    [page addSubview:icon];

    CGFloat textX = kMargin + iconSize + 22;
    NSTextField *titleLabel =
        MakeLabel(NSMakeRect(textX, kPageH - 36 - 34, kPageW - textX - kMargin, 36), title, 26, YES, nil);
    titleLabel.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [page addSubview:titleLabel];

    NSTextField *leadLabel = MakeLabel(NSMakeRect(textX, kPageH - 36 - 63, kPageW - textX - kMargin, 24), lead, 15, NO,
                                       [NSColor secondaryLabelColor]);
    leadLabel.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [page addSubview:leadLabel];
    return leadLabel;
}

- (PrimaryButton *)addPrimaryButtonTo:(NSView *)page
                                title:(NSString *)title
                               action:(SEL)action
                                    x:(CGFloat)x
                                    y:(CGFloat)y
                                width:(CGFloat)width {
    PrimaryButton *button = [PrimaryButton buttonWithTitle:title target:self action:action];
    button.frame = NSMakeRect(x, y, width, kButtonH);
    button.bordered = NO;
    button.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [page addSubview:button];
    return button;
}

- (NSButton *)addSecondaryButtonTo:(NSView *)page
                             title:(NSString *)title
                            action:(SEL)action
                                 x:(CGFloat)x
                                 y:(CGFloat)y
                             width:(CGFloat)width {
    NSButton *button = [NSButton buttonWithTitle:title target:self action:action];
    button.frame = NSMakeRect(x, y, width, kButtonH);
    button.bezelStyle = NSBezelStyleRounded;
    button.autoresizingMask = NSViewMinXMargin | NSViewMaxYMargin;
    [page addSubview:button];
    return button;
}

- (NSTextField *)addStatusRowTo:(NSView *)panel
                              x:(CGFloat)x
                              y:(CGFloat)y
                          label:(NSString *)label
                          value:(NSString *)value
                             ok:(BOOL)ok {
    NSTextField *dot = MakeLabel(NSMakeRect(x, y, 18, 18), @"●", 12, NO, ok ? GreenDotColor() : AmberDotColor());
    [panel addSubview:dot];
    NSMutableAttributedString *row = RichText(label, NSFontWeightSemibold, 13, [NSColor labelColor]);
    AppendRich(row, [@"  " stringByAppendingString:value], NSFontWeightRegular, 13, [NSColor secondaryLabelColor]);
    NSTextField *field = MakeRichLabel(NSMakeRect(x + 20, y - 1, panel.bounds.size.width - 42, 20), row);
    [panel addSubview:field];
    return field;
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
        [self showWelcomePageMissing:NO];
        return;
    }
    [self showWelcomePageMissing:YES];
}

- (void)showWelcomePageMissing:(BOOL)missing {
    NSView *page = [self welcomePageMissing:missing];
    if (missing) {
        [self updatePrereqHint];
    }
    [self showPage:page];
}

- (void)updatePrereqHint {
    if (self.prereqHint == nil) return;
    self.prereqHint.stringValue = @"After Apple's installer finishes, choose Check again.";
}

- (NSView *)welcomePageMissing:(BOOL)missing {
    PageView *page = [[PageView alloc] initWithFrame:NSMakeRect(0, 0, kPageW, kPageH)];
    NSString *title = missing ? @"One thing to install first" : @"One quick check first";
    NSString *lead =
        missing ? @"It's a one-time download from Apple." : @"Then we'll build your Mac version from your GOG copy.";
    [self addHeroTo:page title:title lead:lead iconSize:68];

    BOOL python =
        RunCapturing(@"/usr/bin/python3", @[ @"-c", @"import sys; sys.exit(sys.version_info < (3, 9))" ], NULL) == 0;

    if (!missing) {
        PanelView *status = [[PanelView alloc] initWithFrame:NSMakeRect(kMargin, 470, kPageW - 2 * kMargin, 32)];
        status.fillColor = StatusColor();
        status.lineColor = nil;
        status.radius = 8;
        [page addSubview:status];
        NSTextField *ready = MakeLabel(NSMakeRect(14, 8, 300, 18), @"✓  Ready to build", 13, YES, GreenDotColor());
        [status addSubview:ready];

        PanelView *panel = [[PanelView alloc] initWithFrame:NSMakeRect(kMargin, 268, kPageW - 2 * kMargin, 184)];
        panel.fillColor = ChipColor();
        [page addSubview:panel];
        [self addStatusRowTo:panel x:22 y:130 label:@"Xcode Command Line Tools" value:@"Installed" ok:YES];
        [self addStatusRowTo:panel x:22 y:92 label:@"Python 3" value:@"Ready" ok:python];
        [self addStatusRowTo:panel x:22 y:54 label:@"Apple Silicon · macOS 15+" value:@"Supported" ok:YES];

        NSTextField *privacy =
            MakeLabel(NSMakeRect(kMargin, 240, kPageW - 2 * kMargin, 22),
                      @"Everything happens on this Mac. Nothing is uploaded.", 14, NO, [NSColor secondaryLabelColor]);
        [page addSubview:privacy];
        NSTextField *footnote = MakeLabel(NSMakeRect(kMargin, 198, 360, 22), @"About 3 minutes · 5 GB free space", 12,
                                          NO, [NSColor tertiaryLabelColor]);
        [page addSubview:footnote];
        PrimaryButton *cont = [self addPrimaryButtonTo:page
                                                 title:@"Continue"
                                                action:@selector(continueToDrop:)
                                                     x:kPageW - kMargin - 120
                                                     y:190
                                                 width:120];
        cont.keyEquivalent = @"\r";
        return page;
    }

    NSTextField *body =
        MakeLabel(NSMakeRect(kMargin, 452, kPageW - 2 * kMargin, 56),
                  @"Te Tāone 3000 builds the game on your Mac, so it needs Apple's free Xcode Command Line Tools. "
                  @"You don't need the full Xcode app.",
                  14, NO, [NSColor secondaryLabelColor]);
    [page addSubview:body];

    PanelView *panel = [[PanelView alloc] initWithFrame:NSMakeRect(kMargin, 254, kPageW - 2 * kMargin, 186)];
    panel.fillColor = ChipColor();
    [page addSubview:panel];
    [self addStatusRowTo:panel x:22 y:132 label:@"Xcode Command Line Tools" value:@"Missing" ok:NO];
    [self addStatusRowTo:panel x:22 y:94 label:@"Python 3" value:python ? @"Ready" : @"Missing" ok:python];
    [self addStatusRowTo:panel x:22 y:56 label:@"Apple Silicon · macOS 15+" value:@"Supported" ok:YES];

    NSBox *rule = [[NSBox alloc] initWithFrame:NSMakeRect(22, 40, panel.bounds.size.width - 44, 1)];
    rule.boxType = NSBoxSeparator;
    [panel addSubview:rule];

    NSTextField *hint =
        MakeLabel(NSMakeRect(22, 12, panel.bounds.size.width - 44, 20),
                  @"After Apple's installer finishes, choose Check again.", 12, NO, [NSColor secondaryLabelColor]);
    [panel addSubview:hint];
    self.prereqHint = hint;

    PrimaryButton *install = [self addPrimaryButtonTo:page
                                                title:@"Install Command Line Tools"
                                               action:@selector(installCommandLineTools:)
                                                    x:kMargin
                                                    y:198
                                                width:246];
    install.keyEquivalent = @"\r";
    NSButton *recheck = [self addSecondaryButtonTo:page
                                             title:@"Check again"
                                            action:@selector(checkPrerequisites:)
                                                 x:kMargin + 262
                                                 y:198
                                             width:140];
    (void)recheck;
    NSTextField *reassure = MakeLabel(NSMakeRect(kPageW - kMargin - 280, 206, 280, 20),
                                      @"No Homebrew or Terminal setup", 12, NO, [NSColor secondaryLabelColor]);
    reassure.alignment = NSTextAlignmentRight;
    [page addSubview:reassure];
    return page;
}

- (void)continueToDrop:(id)__unused sender {
    [self showDropPage];
}

- (void)installCommandLineTools:(id)__unused sender {
    NSTask *task = [[NSTask alloc] init];
    task.executableURL = [NSURL fileURLWithPath:@"/usr/bin/xcode-select"];
    task.arguments = @[ @"--install" ];
    NSError *error = nil;
    if (![task launchAndReturnError:&error]) {
        if (self.prereqHint != nil)
            self.prereqHint.stringValue =
                @"macOS could not open the installation. Run xcode-select --install in Terminal.";
        return;
    }
    [task waitUntilExit];
    if (self.prereqHint != nil) {
        self.prereqHint.stringValue = task.terminationStatus == 0
                                          ? @"Follow Apple's prompt, then choose Check again when it finishes."
                                          : @"Apple says the tools may already be installed or being installed. "
                                            @"Choose Check again.";
    }
}

#pragma mark Drop page

- (void)showDropPage {
    NSString *name = self.installerURL.path.lastPathComponent;
    NSString *size = @"";
    if (self.installerURL != nil) {
        NSDictionary *attributes = [[NSFileManager defaultManager] attributesOfItemAtPath:self.installerURL.path
                                                                                    error:NULL];
        if (attributes != nil) size = HumanSize([attributes fileSize]);
    }
    NSString *status = self.validationLabel.stringValue ?: @"";
    BOOL enabled = self.buildButton != nil && self.buildButton.enabled;
    if (self.installerURL == nil) {
        status = @"";
        enabled = NO;
    }
    [self showPage:[self dropPageWithName:name size:size status:status enabled:enabled]];
}

- (NSView *)dropPageWithName:(NSString *)name size:(NSString *)size status:(NSString *)status enabled:(BOOL)enabled {
    PageView *page = [[PageView alloc] initWithFrame:NSMakeRect(0, 0, kPageW, kPageH)];
    [self addHeroTo:page
              title:@"Bring your GOG installer"
               lead:@"We'll turn your copy into a native Mac app."
           iconSize:68];

    DropZoneView *zone = [[DropZoneView alloc] initWithFrame:NSMakeRect(kMargin, 244, kPageW - 2 * kMargin, 244)];
    zone.autoresizingMask = NSViewWidthSizable | NSViewMinYMargin;
    [page addSubview:zone];
    __weak InstallerController *weakSelf = self;
    zone.onDrop = ^(NSURL *url) {
      [weakSelf useInstallerAtURL:url];
    };

    NSTextField *arrow = MakeLabel(NSMakeRect(24, 178, zone.bounds.size.width - 48, 30), @"↓", 26, NO, TealColor());
    arrow.alignment = NSTextAlignmentCenter;
    [zone addSubview:arrow];

    NSTextField *dropTitle = MakeLabel(NSMakeRect(24, 138, zone.bounds.size.width - 48, 28),
                                       @"Drop your GOG SimCity 3000 Unlimited installer here", 17, YES, nil);
    dropTitle.alignment = NSTextAlignmentCenter;
    [zone addSubview:dropTitle];

    NSTextField *detail =
        MakeLabel(NSMakeRect(24, 110, zone.bounds.size.width - 48, 20), @"Choose the offline installer ending in .exe",
                  13, NO, [NSColor secondaryLabelColor]);
    detail.alignment = NSTextAlignmentCenter;
    [zone addSubview:detail];

    PanelView *chip = [[PanelView alloc] initWithFrame:NSMakeRect((zone.bounds.size.width - 380) / 2, 62, 380, 34)];
    chip.fillColor = ChipColor();
    chip.lineColor = LineColor();
    chip.radius = 8;
    [zone addSubview:chip];
    NSString *chipText = name.length ? [NSString stringWithFormat:@"%@ · %@", name, size] : @"No file chosen yet";
    NSTextField *chosen = MakeLabel(NSMakeRect(10, 7, 360, 20), chipText, 12, NO,
                                    name.length ? [NSColor labelColor] : [NSColor tertiaryLabelColor]);
    chosen.alignment = NSTextAlignmentCenter;
    chosen.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [chip addSubview:chosen];
    self.fileNameLabel = chosen;

    NSTextField *validation =
        MakeLabel(NSMakeRect(24, 22, zone.bounds.size.width - 48, 34), status, 12, NO, [NSColor secondaryLabelColor]);
    validation.autoresizingMask = NSViewWidthSizable;
    [zone addSubview:validation];
    self.validationLabel = validation;

    NSButton *choose = [self addSecondaryButtonTo:page
                                            title:@"Choose…"
                                           action:@selector(chooseInstaller:)
                                                x:kMargin
                                                y:190
                                            width:120];
    (void)choose;
    PrimaryButton *build = [self addPrimaryButtonTo:page
                                              title:@"Build"
                                             action:@selector(beginBuild:)
                                                  x:kPageW - kMargin - 120
                                                  y:190
                                              width:120];
    build.enabled = enabled;
    build.keyEquivalent = @"\r";
    self.buildButton = build;

    NSTextField *privacy = MakeLabel(NSMakeRect(kMargin + 140, 198, 400, 20), @"Your file stays on this Mac", 12, NO,
                                     [NSColor secondaryLabelColor]);
    [page addSubview:privacy];

    NSTextField *footnote =
        MakeLabel(NSMakeRect(kMargin, 150, kPageW - 2 * kMargin, 40),
                  @"First build: about 3 minutes and 5 GB of free space. The finished app contains your game files; "
                  @"keep it on this Mac.",
                  12, NO, [NSColor tertiaryLabelColor]);
    [page addSubview:footnote];
    return page;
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
    NSString *name = self.installerURL.path.lastPathComponent ?: @"";
    NSDictionary *attributes = [[NSFileManager defaultManager] attributesOfItemAtPath:self.installerURL.path
                                                                                error:NULL];
    NSString *size = attributes != nil ? HumanSize([attributes fileSize]) : @"";
    if (self.fileNameLabel != nil) {
        self.fileNameLabel.stringValue = name.length ? [NSString stringWithFormat:@"%@ · %@", name, size] : @"";
        self.fileNameLabel.textColor = [NSColor labelColor];
    }
    if (self.validationLabel != nil) self.validationLabel.stringValue = @"";
    if (self.buildButton != nil) self.buildButton.enabled = NO;
}

- (void)useInstallerAtURL:(NSURL *)url {
    self.installerURL = url;
    self.builtAppPath = nil;
    self.installedAppPath = nil;
    AppendInstallerLog([NSString stringWithFormat:@"installer chosen: %@", url.path]);
    [self refreshInstallerLabels];
    if (self.validationLabel != nil)
        self.validationLabel.stringValue = [NSString stringWithFormat:@"Checking %@…", url.path.lastPathComponent];

    __weak InstallerController *weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      NSString *summary = nil;
      BOOL usable = [weakSelf validateInstaller:url summary:&summary known:NULL];
      dispatch_async(dispatch_get_main_queue(), ^{
        InstallerController *strongSelf = weakSelf;
        if (strongSelf == nil || strongSelf.installerURL != url) return;
        if (strongSelf.validationLabel != nil) {
            strongSelf.validationLabel.stringValue = summary ?: @"";
            strongSelf.validationLabel.textColor = usable ? [NSColor secondaryLabelColor] : [NSColor systemRedColor];
        }
        if (strongSelf.buildButton != nil) strongSelf.buildButton.enabled = usable;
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

/* package_app.sh reports nine stages; the window tells that story as six pills. */
static NSInteger PillForStage(NSInteger step, NSInteger total) {
    if (total == 9) {
        if (step <= 3) return 0;
        if (step == 4) return 1;
        if (step == 5) return 2;
        if (step == 6) return 3;
        if (step == 7) return 4;
        return 5;
    }
    if (total <= 0) return 0;
    NSInteger pill = (step - 1) * 6 / total;
    return pill < 0 ? 0 : (pill > 5 ? 5 : pill);
}

static NSString *StageLead(NSInteger pill) {
    switch (pill) {
    case 0:
        return @"Checking your game installer and the build tools.";
    case 1:
        return @"Unpacking the game files from your GOG installer.";
    case 2:
        return @"Preparing the native libraries and lifted code.";
    case 3:
        return @"Compiling the native Mac app. This usually takes about 3 minutes.";
    case 4:
        return @"Packaging the app and its resources.";
    default:
        return @"Signing the app for this Mac.";
    }
}

static NSArray<NSString *> *StageNames(void) {
    return @[
        @"Check game installer", @"Unpack game files", @"Prepare native libraries", @"Compile the game",
        @"Package the app", @"Sign for this Mac"
    ];
}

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
    [self showPage:[self buildPageAtStage:0 log:@[]]];
    self.stageCountLabel.stringValue = @"Stage 1 of 6";
    self.stageLeadLabel.stringValue = StageLead(0);
    self.progress.doubleValue = 0;
    self.logPath = HomePath(@"Library/Logs/Te Taone 3000/installer.log");

    __weak InstallerController *weakSelf = self;
    pipeline.onLine = ^(NSString *line) {
      dispatch_async(dispatch_get_main_queue(), ^{
        [weakSelf appendLogLine:line];
      });
    };
    pipeline.onStage = ^(NSInteger step, NSInteger total, NSString *name) {
      (void)name;
      dispatch_async(dispatch_get_main_queue(), ^{
        InstallerController *strongSelf = weakSelf;
        if (strongSelf == nil) return;
        NSInteger pill = PillForStage(step, total);
        [strongSelf setBuildStage:pill];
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

- (NSView *)buildPageAtStage:(NSInteger)stage log:(NSArray<NSString *> *)lines {
    PageView *page = [[PageView alloc] initWithFrame:NSMakeRect(0, 0, kPageW, kPageH)];

    NSTextField *title = MakeLabel(NSMakeRect(kMargin, kPageH - 66, 480, 34), @"Building Te Tāone 3000…", 26, YES, nil);
    [page addSubview:title];
    NSTextField *count = MakeLabel(NSMakeRect(kPageW - kMargin - 160, kPageH - 58, 160, 20),
                                   [NSString stringWithFormat:@"Stage %ld of 6", (long)(stage + 1)], 13, NO,
                                   [NSColor secondaryLabelColor]);
    count.alignment = NSTextAlignmentRight;
    [page addSubview:count];
    self.stageCountLabel = count;

    NSTextField *lead = MakeLabel(NSMakeRect(kMargin, kPageH - 96, kPageW - 2 * kMargin, 22), StageLead(stage), 14, NO,
                                  [NSColor secondaryLabelColor]);
    [page addSubview:lead];
    self.stageLeadLabel = lead;

    NSProgressIndicator *bar =
        [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(kMargin, kPageH - 124, kPageW - 2 * kMargin, 10)];
    bar.style = NSProgressIndicatorStyleBar;
    bar.indeterminate = NO;
    bar.minValue = 0;
    bar.maxValue = 1;
    bar.doubleValue = (stage + 0.5) / 6.0;
    bar.controlSize = NSControlSizeSmall;
    [page addSubview:bar];
    self.progress = bar;

    NSArray<NSString *> *names = StageNames();
    NSMutableArray<StagePillView *> *pills = [NSMutableArray array];
    CGFloat pillW = (kPageW - 2 * kMargin - 12) / 2;
    for (NSInteger i = 0; i < 6; i++) {
        CGFloat x = kMargin + (i % 2) * (pillW + 12);
        CGFloat y = 460 - (i / 2) * 42;
        StagePillView *pill = [[StagePillView alloc] initWithFrame:NSMakeRect(x, y, pillW, 34) name:names[i]];
        if (i < stage)
            pill.stageState = 1;
        else if (i == stage)
            pill.stageState = 2;
        [page addSubview:pill];
        [pills addObject:pill];
    }
    self.pills = pills;

    PanelView *details = [[PanelView alloc] initWithFrame:NSMakeRect(kMargin, 152, kPageW - 2 * kMargin, 216)];
    details.fillColor = ChipColor();
    details.lineColor = LineColor();
    [page addSubview:details];

    NSTextField *detailsTitle = MakeLabel(NSMakeRect(14, 194, 200, 20), @"Build details", 12.5, YES, nil);
    [details addSubview:detailsTitle];

    NSScrollView *scroll = [[NSScrollView alloc] initWithFrame:NSMakeRect(1, 1, details.bounds.size.width - 2, 180)];
    scroll.hasVerticalScroller = YES;
    scroll.drawsBackground = NO;
    scroll.borderType = NSNoBorder;
    NSTextView *log = [[NSTextView alloc] initWithFrame:scroll.bounds];
    log.editable = NO;
    log.selectable = YES;
    log.drawsBackground = NO;
    log.font = [NSFont monospacedSystemFontOfSize:11 weight:NSFontWeightRegular];
    log.textColor = [NSColor labelColor];
    log.verticallyResizable = YES;
    log.horizontallyResizable = NO;
    log.autoresizingMask = NSViewWidthSizable;
    log.textContainer.widthTracksTextView = YES;
    log.textContainer.containerSize = NSMakeSize(scroll.bounds.size.width, CGFLOAT_MAX);
    log.textContainerInset = NSMakeSize(12, 4);
    log.string = [lines componentsJoinedByString:@"\n"];
    scroll.documentView = log;
    [details addSubview:scroll];
    self.logScroll = scroll;
    self.logView = log;

    NSBox *rule =
        [[NSBox alloc] initWithFrame:NSMakeRect(0, details.bounds.size.height - 1, details.bounds.size.width, 1)];
    rule.boxType = NSBoxSeparator;
    [details addSubview:rule];

    NSButton *toggle = [NSButton buttonWithTitle:@"Hide" target:self action:@selector(toggleBuildLog:)];
    toggle.frame = NSMakeRect(details.bounds.size.width - 80, 191, 66, 24);
    toggle.bezelStyle = NSBezelStyleInline;
    toggle.font = [NSFont systemFontOfSize:12.5 weight:NSFontWeightSemibold];
    toggle.contentTintColor = [NSColor labelColor];
    [details addSubview:toggle];
    self.logToggle = toggle;

    NSTextField *footer = MakeLabel(NSMakeRect(kMargin, 100, 420, 20), @"You can keep this window open.", 12, NO,
                                    [NSColor secondaryLabelColor]);
    [page addSubview:footer];

    NSButton *cancel = [NSButton buttonWithTitle:@"Cancel" target:self action:@selector(cancelBuild:)];
    cancel.frame = NSMakeRect(kPageW - kMargin - 110, 92, 110, 36);
    cancel.bezelStyle = NSBezelStyleRounded;
    cancel.autoresizingMask = NSViewMinXMargin;
    [page addSubview:cancel];
    self.cancelButton = cancel;
    return page;
}

- (void)toggleBuildLog:(id)__unused sender {
    if (self.logScroll == nil) return;
    BOOL hide = !self.logScroll.hidden;
    self.logScroll.hidden = hide;
    self.logToggle.title = hide ? @"Show" : @"Hide";
}

- (void)setBuildStage:(NSInteger)stage {
    if (stage < 0 || stage > 5) return;
    for (NSInteger i = 0; i < (NSInteger)self.pills.count; i++) {
        self.pills[(NSUInteger)i].stageState = i < stage ? 1 : (i == stage ? 2 : 0);
    }
    self.stageCountLabel.stringValue = [NSString stringWithFormat:@"Stage %ld of 6", (long)(stage + 1)];
    self.stageLeadLabel.stringValue = StageLead(stage);
    self.progress.doubleValue = (stage + 0.5) / 6.0;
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
    self.stageLeadLabel.stringValue = @"Cancelling…";
    [self.pipeline cancel];
}

- (void)buildFinished:(int)status {
    Pipeline *pipeline = self.pipeline;
    self.pipeline = nil;
    if (status == 0 && pipeline.appPath.length > 0 && IsDirectory(pipeline.appPath)) {
        self.builtAppPath = pipeline.appPath;
        self.progress.doubleValue = 1;
        [self setBuildStage:5];
        [self showPage:[self donePageWithAppPath:pipeline.appPath installed:NO]];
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
    [self showPage:[self errorPageTitle:friendly body:@"Your original game installer hasn't been changed."]];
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

- (void)copyLog:(id)__unused sender {
    [self copyLogToPasteboard];
}

- (void)revealLog:(id)__unused sender {
    NSString *path = self.logPath ?: HomePath(@"Library/Logs/Te Taone 3000/installer.log");
    if (IsFile(path)) [[NSWorkspace sharedWorkspace] activateFileViewerSelectingURLs:@[ [NSURL fileURLWithPath:path] ]];
}

- (void)chooseAnotherInstaller:(id)__unused sender {
    [self showDropPage];
    [self chooseInstaller:sender];
}

#pragma mark Done page

- (NSView *)donePageWithAppPath:(NSString *)appPath installed:(BOOL)installed {
    PageView *page = [[PageView alloc] initWithFrame:NSMakeRect(0, 0, kPageW, kPageH)];

    PanelView *card = [[PanelView alloc] initWithFrame:NSMakeRect(kMargin, kPageH - 36 - 100, 100, 100)];
    card.fillColor = ChipColor();
    card.lineColor = LineColor();
    card.radius = 14;
    [page addSubview:card];
    NSImageView *icon = [[NSImageView alloc] initWithFrame:NSMakeRect(8, 8, 84, 84)];
    icon.image = InstallerIcon();
    icon.imageScaling = NSImageScaleProportionallyUpOrDown;
    [card addSubview:icon];

    NSTextField *title = MakeLabel(NSMakeRect(160, kPageH - 36 - 36, 520, 38), @"Te Tāone 3000 is ready", 26, YES, nil);
    [page addSubview:title];
    NSTextField *lead = MakeLabel(NSMakeRect(160, kPageH - 36 - 66, 520, 24),
                                  @"Your city is built. Open it now, or keep it with your other apps.", 15, NO,
                                  [NSColor secondaryLabelColor]);
    [page addSubview:lead];

    PrimaryButton *move = [self addPrimaryButtonTo:page
                                             title:installed ? @"Moved ✓" : @"Move to Applications"
                                            action:@selector(moveToApplications:)
                                                 x:kMargin
                                                 y:440
                                             width:200];
    move.keyEquivalent = @"\r";
    move.enabled = !installed;
    self.moveButton = move;
    [self addSecondaryButtonTo:page
                         title:@"Show in Finder"
                        action:@selector(revealInFinder:)
                             x:kMargin + 212
                             y:440
                         width:160];
    [self addSecondaryButtonTo:page title:@"Open" action:@selector(openApp:) x:kMargin + 384 y:440 width:120];

    PanelView *panel = [[PanelView alloc] initWithFrame:NSMakeRect(kMargin, 196, kPageW - 2 * kMargin, 224)];
    [page addSubview:panel];
    NSTextField *panelTitle = MakeLabel(NSMakeRect(22, 188, 300, 22), @"Before you play", 15, YES, nil);
    [panel addSubview:panelTitle];

    [self addShortcutRowTo:panel x:22 y:152 keys:@"⌘ Return" description:@"Fullscreen" width:260];
    [self addShortcutRowTo:panel x:22 y:114 keys:@"P" description:@"Pause or resume" width:260];
    [self addShortcutRowTo:panel x:22 y:78 keys:@"W A S D" description:@"Move the camera" width:260];
    [self addShortcutRowTo:panel
                         x:344
                         y:158
                      keys:@"⌘ ,"
               description:@"Settings: resolution, scaling, text, camera, autosave, speed keys and simulation options"
                     width:290];
    [self addShortcutRowTo:panel x:344 y:114 keys:@"1–4" description:@"Set game speed" width:290];
    [self addShortcutRowTo:panel x:344 y:78 keys:@"Q E" description:@"Turn the camera" width:290];

    NSMutableAttributedString *gate =
        RichText(@"If macOS blocks the game:", NSFontWeightSemibold, 12, [NSColor labelColor]);
    AppendRich(gate,
               @" right-click it and choose Open, or go to System Settings → Privacy & Security → Open Anyway. "
               @"You only need to do this once.",
               NSFontWeightRegular, 12, [NSColor secondaryLabelColor]);
    NSTextField *gatekeeper = MakeRichLabel(NSMakeRect(22, 20, panel.bounds.size.width - 44, 50), gate);
    [panel addSubview:gatekeeper];

    NSView *bar = [[NSView alloc] initWithFrame:NSMakeRect(kMargin + 1, 130, 3, 48)];
    bar.wantsLayer = YES;
    bar.layer.backgroundColor = TealColor().CGColor;
    [page addSubview:bar];
    NSTextField *keep = MakeLabel(NSMakeRect(kMargin + 18, 132, kPageW - 2 * kMargin - 20, 48),
                                  @"This app contains your copy of the game. Please keep it on this Mac and "
                                  @"don't share or upload it. Your saves and settings stay in your user folder.",
                                  12, NO, [NSColor secondaryLabelColor]);
    [page addSubview:keep];

    self.installedAppPath = installed ? appPath : nil;
    self.builtAppPath = installed ? nil : appPath;
    return page;
}

- (void)addShortcutRowTo:(NSView *)panel
                       x:(CGFloat)x
                       y:(CGFloat)y
                    keys:(NSString *)keys
             description:(NSString *)description
                   width:(CGFloat)width {
    NSDictionary *attrs = @{NSFontAttributeName : [NSFont systemFontOfSize:11 weight:NSFontWeightSemibold]};
    CGFloat keyW = MAX(24, [keys sizeWithAttributes:attrs].width + 12);
    KeycapView *cap = [[KeycapView alloc] initWithFrame:NSMakeRect(x, y, keyW, 20) text:keys];
    [panel addSubview:cap];
    CGFloat labelH = description.length > 60 ? 40 : 18;
    NSTextField *label = MakeLabel(NSMakeRect(x + keyW + 8, y + 2, width - keyW - 8, labelH), description, 12, NO,
                                   [NSColor secondaryLabelColor]);
    [panel addSubview:label];
}

- (void)showDonePage {
    [self showPage:[self donePageWithAppPath:(self.installedAppPath.length > 0 ? self.installedAppPath
                                                                               : self.builtAppPath)
                                   installed:self.installedAppPath.length > 0]];
}

- (void)moveToApplications:(id)__unused sender {
    if (self.builtAppPath.length == 0) return;
    NSString *root = @"/Applications";
    if (access(root.fileSystemRepresentation, W_OK) != 0) root = HomePath(@"Applications");
    NSString *destination = [root stringByAppendingPathComponent:[kAppName stringByAppendingString:@".app"]];
    self.moveButton.enabled = NO;
    self.moveButton.title = @"Moving…";
    [self.moveButton setNeedsDisplay:YES];

    __weak InstallerController *weakSelf = self;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
      NSString *problem = [weakSelf installBuiltAppFrom:weakSelf.builtAppPath to:destination];
      dispatch_async(dispatch_get_main_queue(), ^{
        InstallerController *strongSelf = weakSelf;
        if (strongSelf == nil) return;
        if (problem != nil) {
            strongSelf.moveButton.enabled = YES;
            strongSelf.moveButton.title = @"Move to Applications";
            NSAlert *alert = [[NSAlert alloc] init];
            alert.messageText = @"Couldn't move the app";
            alert.informativeText = problem;
            [alert runModal];
            return;
        }
        strongSelf.installedAppPath = destination;
        strongSelf.builtAppPath = nil;
        strongSelf.moveButton.title = @"Moved ✓";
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
                                   @"  set b to make alias file at box to (POSIX file \"/Applications\")\n"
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

#pragma mark Error page

- (NSView *)errorPageTitle:(NSString *)title body:(NSString *)body {
    PageView *page = [[PageView alloc] initWithFrame:NSMakeRect(0, 0, kPageW, kPageH)];
    [self addHeroTo:page
              title:@"The build didn't finish"
               lead:@"Your original game installer hasn't been changed."
           iconSize:68];

    PanelView *message = [[PanelView alloc] initWithFrame:NSMakeRect(kMargin, 404, kPageW - 2 * kMargin, 112)];
    message.fillColor = WarnPanelColor();
    message.lineColor = WarnLineColor();
    [page addSubview:message];
    NSTextField *what = MakeLabel(NSMakeRect(18, 74, message.bounds.size.width - 36, 22), title, 14, YES, nil);
    [message addSubview:what];
    NSString *detail = body.length > 0 ? body
                                       : @"Choose SimCity 3000 Unlimited version 2.0.949(a), then try again. Your "
                                         @"build log can help if the problem continues.";
    NSTextField *why = MakeLabel(NSMakeRect(18, 16, message.bounds.size.width - 36, 52), detail, 12, NO,
                                 [NSColor secondaryLabelColor]);
    [message addSubview:why];

    NSString *path = self.logPath ?: HomePath(@"Library/Logs/Te Taone 3000/installer.log");
    NSString *shown = [path stringByReplacingOccurrencesOfString:NSHomeDirectory() withString:@"~"];
    NSTextField *log = MakeLabel(NSMakeRect(kMargin, 368, kPageW - 2 * kMargin, 20),
                                 [NSString stringWithFormat:@"Log: %@", shown], 11, NO, [NSColor secondaryLabelColor]);
    log.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [page addSubview:log];

    [self addSecondaryButtonTo:page title:@"Copy log" action:@selector(copyLog:) x:kMargin y:304 width:104];
    NSButton *show = [NSButton buttonWithTitle:@"Show log in Finder" target:self action:@selector(revealLog:)];
    show.frame = NSMakeRect(kMargin + 120, 304, 190, kButtonH);
    show.bordered = NO;
    show.contentTintColor = TealColor();
    [page addSubview:show];
    [self addPrimaryButtonTo:page
                       title:@"Choose another installer"
                      action:@selector(chooseAnotherInstaller:)
                           x:kPageW - kMargin - 208
                           y:304
                       width:208];
    return page;
}

@end

#pragma mark - Snapshot mode

static NSBitmapImageRep *CaptureView(NSView *view) {
    view.frame = NSMakeRect(0, 0, kPageW, kPageH);
    [view layoutSubtreeIfNeeded];
    NSBitmapImageRep *captured = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
    [view cacheDisplayInRect:view.bounds toBitmapImageRep:captured];
    NSBitmapImageRep *target = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                                       pixelsWide:(NSInteger)kPageW
                                                                       pixelsHigh:(NSInteger)kPageH
                                                                    bitsPerSample:8
                                                                  samplesPerPixel:4
                                                                         hasAlpha:YES
                                                                         isPlanar:NO
                                                                   colorSpaceName:NSCalibratedRGBColorSpace
                                                                      bytesPerRow:0
                                                                     bitsPerPixel:0];
    NSGraphicsContext *context = [NSGraphicsContext graphicsContextWithBitmapImageRep:target];
    [NSGraphicsContext saveGraphicsState];
    [NSGraphicsContext setCurrentContext:context];
    [captured drawInRect:NSMakeRect(0, 0, kPageW, kPageH)];
    [NSGraphicsContext restoreGraphicsState];
    return target;
}

static BOOL WritePNG(NSView *view, NSString *path) {
    NSBitmapImageRep *rep = CaptureView(view);
    NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{NSImageCompressionFactor : @1.0}];
    return png != nil && [png writeToFile:path atomically:YES];
}

static int RunSnapshot(NSArray<NSString *> *argv) {
    NSString *dir = ValueForOption(argv, @"--snapshot");
    if (dir.length == 0) {
        fprintf(stderr, "usage: TeTaoneInstaller --snapshot <dir>\n");
        return 2;
    }
    NSString *out = ExpandPath(dir);
    [[NSFileManager defaultManager] createDirectoryAtPath:out
                              withIntermediateDirectories:YES
                                               attributes:nil
                                                    error:NULL];

    [NSApplication sharedApplication];
    InstallerController *controller = [[InstallerController alloc] init];
    controller.logPath = HomePath(@"Library/Logs/Te Taone 3000/installer.log");

    NSArray<NSString *> *samples = @[
        @"Checking GOG release 2.0.949(a)…", @"Game files verified.", @"Configuring native arm64 build…",
        @"Compiling Te Tāone 3000 · 63%"
    ];

    int failures = 0;
    for (NSString *appearanceName in @[ NSAppearanceNameAqua, NSAppearanceNameDarkAqua ]) {
        NSAppearance *appearance = [NSAppearance appearanceNamed:appearanceName];
        NSApp.appearance = appearance;
        NSString *suffix = [appearanceName isEqualToString:NSAppearanceNameDarkAqua] ? @"dark" : @"light";

        NSArray<NSDictionary<NSString *, id> *> *states = @[
            @{@"name" : @"welcome", @"view" : [controller welcomePageMissing:NO]},
            @{@"name" : @"missing", @"view" : [controller welcomePageMissing:YES]},
            @{
                @"name" : @"drop",
                @"view" : [controller dropPageWithName:@"setup_simcity_3000_unlimited_2.0.949(a).exe"
                                                  size:@"650 MB"
                                                status:@"GOG 2.0.949(a) installer · 650 MB · ready to build"
                                               enabled:YES]
            },
            @{@"name" : @"building", @"view" : [controller buildPageAtStage:3 log:samples]},
            @{
                @"name" : @"done",
                @"view" : [controller donePageWithAppPath:@"/Applications/Te Tāone 3000.app" installed:NO]
            },
            @{
                @"name" : @"error",
                @"view" :
                    [controller errorPageTitle:@"That doesn't look like the GOG offline installer."
                                          body:@"Choose SimCity 3000 Unlimited version 2.0.949(a), then try again. "
                                               @"Your build log can help if the problem continues."]
            },
        ];
        for (NSDictionary<NSString *, id> *state in states) {
            NSView *view = state[@"view"];
            view.appearance = appearance;
            NSString *file = [NSString stringWithFormat:@"%@-%@.png", state[@"name"], suffix];
            NSString *path = [out stringByAppendingPathComponent:file];
            if (!WritePNG(view, path)) {
                fprintf(stderr, "snapshot failed: %s\n", path.UTF8String);
                failures++;
            } else {
                printf("snapshot %s\n", path.UTF8String);
            }
        }
    }
    return failures == 0 ? 0 : 1;
}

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
        if ([arguments containsObject:@"--snapshot"]) return RunSnapshot(arguments);

        NSApplication *application = [NSApplication sharedApplication];
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];
        InstallerController *controller = [[InstallerController alloc] init];
        application.delegate = controller;
        [application run];
    }
    return 0;
}
