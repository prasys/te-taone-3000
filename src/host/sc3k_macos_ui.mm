#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>

#include "sc3k_config.h"
#include "sc3k_autosave.h"
#include "sc3k_cloud.h"
#include "sc3k_runtime.h"

namespace {

constexpr NSInteger kSettingsTag = 0x5C3001;
constexpr NSInteger kFullscreenTag = 0x5C3002;
constexpr NSInteger kScaleTagBase = 0x5C3100;
constexpr NSInteger kPresetTagBase = 0x5C3200;

struct Choice {
    const char *title;
    int value;
};

constexpr Choice kScaleChoices[] = {{"Sharp (Recommended)", SC3K_SCALE_SHARP},
                                    {"Integer", SC3K_SCALE_INTEGER},
                                    {"Nearest", SC3K_SCALE_NEAREST},
                                    {"Linear", SC3K_SCALE_LINEAR},
                                    {"MetalFX", SC3K_SCALE_METALFX}};
constexpr Choice kPresetChoices[] = {
    {"Potato", SC3K_PRESET_POTATO}, {"Balanced", SC3K_PRESET_BALANCED}, {"Quality", SC3K_PRESET_QUALITY}};
constexpr Choice kRetinaChoices[] = {{"Auto", SC3K_RETINA_AUTO}, {"1x", SC3K_RETINA_1X}, {"2x", SC3K_RETINA_2X}};
constexpr Choice kFpsChoices[] = {{"Auto (match display)", SC3K_FPS_AUTO},
                                  {"Display refresh", SC3K_FPS_DISPLAY},
                                  {"30", 30},
                                  {"45", 45},
                                  {"50", 50},
                                  {"60", 60},
                                  {"75", 75},
                                  {"90", 90},
                                  {"120", 120},
                                  {"144", 144},
                                  {"240", 240}};
constexpr Choice kAutosaveChoices[] = {{"Off", 0},
                                       {"Every 5 minutes", 5},
                                       {"Every 10 minutes", 10},
                                       {"Every 15 minutes", 15},
                                       {"Every 30 minutes", 30},
                                       {"Every 60 minutes", 60}};
constexpr Choice kAutosaveSlotChoices[] = {{"1", 1}, {"2", 2}, {"3", 3}, {"4", 4}, {"5", 5}, {"9", 9}};
constexpr Choice kMapChoices[] = {{"256 (stock)", 256}, {"512", 512}, {"640", 640},
                                  {"768", 768},         {"896", 896}, {"1024", 1024}};
constexpr Choice kResolutionChoices[] = {
    {"800 × 600", 0},    {"1024 × 768", 1},   {"1280 × 720", 2},  {"1280 × 800", 3},  {"1280 × 1024", 4},
    {"1366 × 768", 5},   {"1440 × 900", 6},   {"1600 × 900", 7},  {"1680 × 1050", 8}, {"1920 × 1080", 9},
    {"1920 × 1200", 10}, {"2560 × 1440", 11}, {"2560 × 1600", 12}};
constexpr int kResolutionSizes[][2] = {{800, 600},   {1024, 768},  {1280, 720}, {1280, 800},  {1280, 1024},
                                       {1366, 768},  {1440, 900},  {1600, 900}, {1680, 1050}, {1920, 1080},
                                       {1920, 1200}, {2560, 1440}, {2560, 1600}};

NSString *ns(const char *s) {
    return [NSString stringWithUTF8String:s];
}

} // namespace

@interface SC3KUI : NSObject <NSWindowDelegate, NSMenuItemValidation>
@end

@implementation SC3KUI {
    NSPanel *_panel;
    NSPopUpButton *_preset, *_scale, *_retina, *_fps, *_mapSize, *_resolution;
    NSTextField *_customWidth, *_customHeight, *_resolutionNote;
    NSSlider *_sharpness, *_volume, *_scrollSpeed, *_dragDivisor, *_deadzone, *_overscroll, *_clock, *_sprBudget,
        *_sprSleep, *_hwySpeed, *_gentleShare;
    NSTextField *_sharpnessLbl, *_volumeLbl, *_scrollSpeedLbl, *_dragDivisorLbl, *_deadzoneLbl, *_overscrollLbl,
        *_clockLbl, *_sprBudgetLbl, *_sprSleepLbl, *_hwySpeedLbl, *_gentleShareLbl;
    NSButton *_fullscreen, *_gpuGlyphs, *_vectorGlyphs, *_gpuThread, *_perfHud, *_audio, *_modernCamera, *_edgeSlide,
        *_arrowsKeep, *_bigCity, *_runWhileScrolling, *_sirenFix, *_lvWrapFix, *_noChurn, *_tickerSmooth, *_noPause,
        *_simSandbox, *_simGentle;
    NSPopUpButton *_autosaveMinutes, *_autosaveSlots;
    NSButton *_speedKeys, *_cloudSync;
    NSTextField *_autosaveStatus, *_cloudStatus;
}

- (NSPopUpButton *)popup:(const Choice *)choices count:(size_t)n action:(SEL)action {
    NSPopUpButton *b = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    for (size_t i = 0; i < n; i++) {
        [b addItemWithTitle:ns(choices[i].title)];
        b.lastItem.tag = choices[i].value;
    }
    b.target = self;
    b.action = action;
    return b;
}

- (NSButton *)check:(const char *)title {
    return [NSButton checkboxWithTitle:ns(title) target:self action:@selector(changed:)];
}

- (NSSlider *)slider:(double)lo max:(double)hi label:(NSTextField *__strong *)lbl {
    NSSlider *s = [NSSlider sliderWithValue:lo minValue:lo maxValue:hi target:self action:@selector(changed:)];
    s.continuous = YES;
    [s.widthAnchor constraintGreaterThanOrEqualToConstant:200].active = YES;
    *lbl = [NSTextField labelWithString:@""];
    (*lbl).font = [NSFont monospacedDigitSystemFontOfSize:NSFont.smallSystemFontSize weight:NSFontWeightRegular];
    [(*lbl).widthAnchor constraintEqualToConstant:64].active = YES;
    return s;
}

- (NSView *)row:(NSSlider *)s label:(NSTextField *)lbl {
    NSStackView *st = [NSStackView stackViewWithViews:@[ s, lbl ]];
    st.orientation = NSUserInterfaceLayoutOrientationHorizontal;
    return st;
}

- (NSView *)grid:(NSArray<NSArray<NSView *> *> *)rows {
    NSGridView *g = [NSGridView gridViewWithViews:rows];
    g.rowSpacing = 8;
    g.columnSpacing = 12;
    [g columnAtIndex:0].xPlacement = NSGridCellPlacementTrailing;
    g.rowAlignment = NSGridRowAlignmentFirstBaseline;
    g.translatesAutoresizingMaskIntoConstraints = NO;
    NSView *v = [NSView new];
    [v addSubview:g];
    [NSLayoutConstraint activateConstraints:@[
        [g.topAnchor constraintEqualToAnchor:v.topAnchor constant:16],
        [g.leadingAnchor constraintEqualToAnchor:v.leadingAnchor constant:20],
        [g.trailingAnchor constraintLessThanOrEqualToAnchor:v.trailingAnchor constant:-20],
        [g.bottomAnchor constraintLessThanOrEqualToAnchor:v.bottomAnchor constant:-16],
    ]];
    return v;
}

static NSTextField *label(const char *s) {
    return [NSTextField labelWithString:ns(s)];
}

static NSTextField *note(const char *s) {
    NSTextField *t = [NSTextField wrappingLabelWithString:ns(s)];
    t.font = [NSFont systemFontOfSize:NSFont.smallSystemFontSize];
    t.textColor = NSColor.secondaryLabelColor;
    return t;
}

static NSTabViewItem *tab(NSString *title, NSView *view) {
    NSTabViewItem *t = [[NSTabViewItem alloc] initWithIdentifier:title];
    t.label = title;
    t.view = view;
    return t;
}

- (void)buildPanel {
    _preset = [self popup:kPresetChoices count:std::size(kPresetChoices) action:@selector(presetChosen:)];
    [_preset addItemWithTitle:@"Custom"];
    _preset.lastItem.tag = SC3K_PRESET_CUSTOM;
    _preset.lastItem.enabled = NO;
    _preset.autoenablesItems = NO;
    _scale = [self popup:kScaleChoices count:std::size(kScaleChoices) action:@selector(changed:)];
    _retina = [self popup:kRetinaChoices count:std::size(kRetinaChoices) action:@selector(changed:)];
    _fps = [self popup:kFpsChoices count:std::size(kFpsChoices) action:@selector(changed:)];
    _fps.toolTip = @"Display refresh can increase camera speed: SC3U moves 32 pixels per frame.";
    _mapSize = [self popup:kMapChoices count:std::size(kMapChoices) action:@selector(changed:)];
    _resolution = [self popup:kResolutionChoices
                        count:std::size(kResolutionChoices)
                       action:@selector(resolutionChosen:)];
    [_resolution addItemWithTitle:@"Match display"];
    _resolution.lastItem.tag = -1;
    [_resolution addItemWithTitle:@"Custom"];
    _resolution.lastItem.tag = -2;
    _customWidth = [NSTextField textFieldWithString:@"1024"];
    _customHeight = [NSTextField textFieldWithString:@"768"];
    _customWidth.placeholderString = @"W";
    _customHeight.placeholderString = @"H";
    _customWidth.target = self;
    _customWidth.action = @selector(changed:);
    _customHeight.target = self;
    _customHeight.action = @selector(changed:);
    _sharpness = [self slider:0 max:1 label:&_sharpnessLbl];
    _volume = [self slider:0 max:1 label:&_volumeLbl];
    _scrollSpeed = [self slider:4 max:128 label:&_scrollSpeedLbl];
    _dragDivisor = [self slider:1 max:16 label:&_dragDivisorLbl];
    _dragDivisor.numberOfTickMarks = 16;
    _dragDivisor.allowsTickMarkValuesOnly = YES;
    _deadzone = [self slider:0 max:40 label:&_deadzoneLbl];
    _overscroll = [self slider:50 max:95 label:&_overscrollLbl];
    _clock = [self slider:0 max:1000 label:&_clockLbl];
    _sprBudget = [self slider:0 max:200 label:&_sprBudgetLbl];
    _sprSleep = [self slider:0 max:20000 label:&_sprSleepLbl];
    _hwySpeed = [self slider:0.25 max:4 label:&_hwySpeedLbl];
    _gentleShare = [self slider:0 max:100 label:&_gentleShareLbl];
    _fullscreen = [self check:"Fullscreen (⌘↩)"];
    _gpuGlyphs = [self check:"GPU HiDPI text"];
    _vectorGlyphs = [self check:"Vector text (redrawn at display resolution)"];
    _gpuThread = [self check:"Dedicated GPU presentation thread"];
    _perfHud = [self check:"[PERF] frame statistics on stderr"];
    _audio = [self check:"Sound enabled"];
    _modernCamera = [self check:"Modern camera"];
    _edgeSlide = [self check:"Edge slide"];
    _arrowsKeep = [self check:"Arrow keys keep scrolling while dragging"];
    _bigCity = [self check:"Big Cities"];
    _runWhileScrolling = [self check:"Keep simulating while scrolling"];
    _sirenFix = [self check:"Siren threshold fix"];
    _lvWrapFix = [self check:"Land value wrap fix"];
    _noChurn = [self check:"No building churn"];
    _noPause = [self check:"Keep simulation running under Budget and Preferences"];
    _simSandbox = [self check:"Sandbox: prevent occupied buildings from abandoning"];
    _simGentle = [self check:"Gentle demand abandonment"];
    _tickerSmooth = [self check:"Smooth ticker"];
    _speedKeys = [self check:"P pauses; 1–4 set speed (Turtle, Llama, Cheetah, African Swallow)"];
    _autosaveMinutes = [self popup:kAutosaveChoices count:std::size(kAutosaveChoices) action:@selector(changed:)];
    _autosaveSlots = [self popup:kAutosaveSlotChoices count:std::size(kAutosaveSlotChoices) action:@selector(changed:)];
    _autosaveStatus = note("No autosave yet.");
    _cloudSync = [self check:"Sync cities with iCloud Drive"];
    _cloudStatus = note("Sync is off.");

    NSView *display = [self grid:@[
        @[ label("Preset:"), _preset ],
        @[ label("Scaling:"), _scale ],
        @[ label("Sharpness:"), [self row:_sharpness label:_sharpnessLbl] ],
        @[ label("Retina:"), _retina ],
        @[ label("Frame cap (fps):"), _fps ],
        @[ label("Game resolution:"), _resolution ],
        @[ label("Custom W × H:"), [NSStackView stackViewWithViews:@[ _customWidth, label("×"), _customHeight ]] ],
        @[ NSGridCell.emptyContentView, _resolutionNote = note("Resolution applies after restart.") ],
        @[ NSGridCell.emptyContentView, _tickerSmooth ],
        @[ NSGridCell.emptyContentView, _fullscreen ],
        @[ NSGridCell.emptyContentView, _gpuGlyphs ],
        @[ NSGridCell.emptyContentView, _vectorGlyphs ],
        @[ NSGridCell.emptyContentView, _gpuThread ],
        @[ NSGridCell.emptyContentView, _perfHud ],
        @[ NSGridCell.emptyContentView, note("Retina, GPU thread and GPU text changes apply on next launch.") ],
    ]];
    NSView *camera = [self grid:@[
        @[ NSGridCell.emptyContentView, _modernCamera ],
        @[ label("Scroll speed:"), [self row:_scrollSpeed label:_scrollSpeedLbl] ],
        @[ label("Drag divisor:"), [self row:_dragDivisor label:_dragDivisorLbl] ],
        @[ label("Drag dead zone:"), [self row:_deadzone label:_deadzoneLbl] ],
        @[ label("Overscroll:"), [self row:_overscroll label:_overscrollLbl] ],
        @[ NSGridCell.emptyContentView, _edgeSlide ],
        @[ NSGridCell.emptyContentView, _arrowsKeep ],
    ]];
    NSView *city = [self grid:@[
        @[ NSGridCell.emptyContentView, _bigCity ],
        @[ label("Map size:"), _mapSize ],
        @[ NSGridCell.emptyContentView, note("Map size applies to newly created cities.") ],
        @[ NSGridCell.emptyContentView, _runWhileScrolling ],
        @[ label("Sim clock:"), [self row:_clock label:_clockLbl] ],
        @[ NSGridCell.emptyContentView, _sirenFix ],
        @[ NSGridCell.emptyContentView, _lvWrapFix ],
        @[ NSGridCell.emptyContentView, _noChurn ],
        @[ NSGridCell.emptyContentView, _noPause ],
    ]];
    NSView *performance = [self grid:@[
        @[ label("Sprite loader budget:"), [self row:_sprBudget label:_sprBudgetLbl] ],
        @[ label("Sprite loader sleep (µs):"), [self row:_sprSleep label:_sprSleepLbl] ],
        @[ label("Highway car speed:"), [self row:_hwySpeed label:_hwySpeedLbl] ],
    ]];
    NSView *simulation = [self grid:@[
        @[ NSGridCell.emptyContentView, _simSandbox ],
        @[ NSGridCell.emptyContentView, note("Sandbox can leave industrial demand stuck negative; off by default.") ],
        @[ NSGridCell.emptyContentView, _simGentle ],
        @[ label("Gentle demand share (%):"), [self row:_gentleShare label:_gentleShareLbl] ],
    ]];
    NSView *game = [self grid:@[
        @[ NSGridCell.emptyContentView, _speedKeys ],
        @[ NSGridCell.emptyContentView, note("The keys are left alone while you type in a text field.") ],
        @[ label("Autosave:"), _autosaveMinutes ],
        @[ label("Autosave files kept:"), _autosaveSlots ],
        @[
            NSGridCell.emptyContentView,
            note("Saved next to the city as \"<city> (auto 1).sc3\" (newest) and up. Your own city file is never "
                 "overwritten. Waits while a dialog is open, a mouse button is held or you are typing.")
        ],
        @[ label("Last autosave:"), _autosaveStatus ],
        @[ NSGridCell.emptyContentView, _cloudSync ],
        @[
            NSGridCell.emptyContentView,
            note("Copies your cities to iCloud Drive/Te Taone 3000/Cities and brings in cities saved on your other "
                 "Macs. Autosave copies stay on this Mac. If two Macs change the same city, both versions are kept.")
        ],
        @[ label("City sync:"), _cloudStatus ],
    ]];
    NSView *audio = [self grid:@[
        @[ NSGridCell.emptyContentView, _audio ],
        @[ label("Volume:"), [self row:_volume label:_volumeLbl] ],
    ]];

    NSTabView *tabs = [NSTabView new];
    [tabs addTabViewItem:tab(@"Display", display)];
    [tabs addTabViewItem:tab(@"Camera", camera)];
    [tabs addTabViewItem:tab(@"City & Sim", city)];
    [tabs addTabViewItem:tab(@"Simulation", simulation)];
    [tabs addTabViewItem:tab(@"Performance", performance)];
    [tabs addTabViewItem:tab(@"Game", game)];
    [tabs addTabViewItem:tab(@"Audio", audio)];
    tabs.translatesAutoresizingMaskIntoConstraints = NO;

    NSButton *defaults = [NSButton buttonWithTitle:@"Restore Defaults" target:self action:@selector(restoreDefaults:)];
    NSButton *done = [NSButton buttonWithTitle:@"Done" target:self action:@selector(done:)];
    done.keyEquivalent = @"\r";
    NSStackView *buttons = [NSStackView stackViewWithViews:@[ defaults, [NSView new], done ]];
    buttons.translatesAutoresizingMaskIntoConstraints = NO;

    _panel = [[NSPanel alloc] initWithContentRect:NSMakeRect(0, 0, 560, 440)
                                        styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                          backing:NSBackingStoreBuffered
                                            defer:YES];
    _panel.title = @"Te Tāone 3000 Settings";
    _panel.releasedWhenClosed = NO;
    _panel.hidesOnDeactivate = NO;
    _panel.delegate = self;
    _panel.collectionBehavior =
        NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorMoveToActiveSpace;
    NSView *root = _panel.contentView;
    [root addSubview:tabs];
    [root addSubview:buttons];
    [NSLayoutConstraint activateConstraints:@[
        [tabs.topAnchor constraintEqualToAnchor:root.topAnchor constant:12],
        [tabs.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:12],
        [tabs.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-12],
        [buttons.topAnchor constraintEqualToAnchor:tabs.bottomAnchor constant:12],
        [buttons.leadingAnchor constraintEqualToAnchor:root.leadingAnchor constant:20],
        [buttons.trailingAnchor constraintEqualToAnchor:root.trailingAnchor constant:-20],
        [buttons.bottomAnchor constraintEqualToAnchor:root.bottomAnchor constant:-16],
    ]];
    [_panel center];
    __weak SC3KUI *weak = self;
    [NSTimer scheduledTimerWithTimeInterval:2.0
                                    repeats:YES
                                      block:^(NSTimer *t) {
                                        (void)t;
                                        SC3KUI *ui = weak;
                                        if (ui && ui->_panel.visible) [ui refreshAutosaveStatus];
                                      }];
}

static void select_tag(NSPopUpButton *b, int value) {
    if (![b selectItemWithTag:value]) {
        [b addItemWithTitle:[NSString stringWithFormat:@"%d", value]];
        b.lastItem.tag = value;
        [b selectItem:b.lastItem];
    }
}

static void set_check(NSButton *b, int on) {
    b.state = on ? NSControlStateValueOn : NSControlStateValueOff;
}

static int is_on(NSButton *b) {
    return b.state == NSControlStateValueOn;
}

- (void)refreshLabels {
    _sharpnessLbl.stringValue = [NSString stringWithFormat:@"%.2f", _sharpness.doubleValue];
    _volumeLbl.stringValue = [NSString stringWithFormat:@"%d%%", (int)std::lround(_volume.doubleValue * 100)];
    _scrollSpeedLbl.stringValue = [NSString stringWithFormat:@"%.0f px", _scrollSpeed.doubleValue];
    _dragDivisorLbl.stringValue = [NSString stringWithFormat:@"1/%d", (int)std::lround(_dragDivisor.doubleValue)];
    _deadzoneLbl.stringValue = [NSString stringWithFormat:@"%.0f px", _deadzone.doubleValue];
    _overscrollLbl.stringValue = [NSString stringWithFormat:@"%d%%", (int)std::lround(_overscroll.doubleValue)];
    int ms = (int)std::lround(_clock.doubleValue);
    _clockLbl.stringValue = ms ? [NSString stringWithFormat:@"%d ms", ms] : @"stock";
    _sprBudgetLbl.stringValue = [NSString stringWithFormat:@"%.1f", _sprBudget.doubleValue];
    _sprSleepLbl.stringValue = [NSString stringWithFormat:@"%d µs", (int)std::lround(_sprSleep.doubleValue)];
    _hwySpeedLbl.stringValue = [NSString stringWithFormat:@"%.2f×", _hwySpeed.doubleValue];
    _gentleShareLbl.stringValue = [NSString stringWithFormat:@"%d%%", (int)std::lround(_gentleShare.doubleValue)];
}

- (void)refreshAutosaveStatus {
    char line[384];
    sc3k_autosave_status(line, sizeof line);
    _autosaveStatus.stringValue = ns(line);
    sc3k_cloud_status(line, sizeof line);
    _cloudStatus.stringValue = ns(line);
}

- (void)syncFromConfig {
    if (!_panel) return;
    const sc3k_config_t *c = sc3k_config_global();
    select_tag(_preset, sc3k_config_detect_preset(c));
    select_tag(_scale, c->scale_mode);
    select_tag(_retina, c->retina_scale);
    select_tag(_fps, c->fps_cap);
    int tag = c->start_w > 0 && c->start_h > 0 ? -2 : -1;
    for (size_t i = 0; i < std::size(kResolutionSizes); ++i)
        if (kResolutionSizes[i][0] == c->start_w && kResolutionSizes[i][1] == c->start_h) tag = (int)i;
    select_tag(_resolution, tag);
    [self showResolution];
    select_tag(_mapSize, sc3k_config_snap_map_size(c->big_city_size));
    _sharpness.doubleValue = c->sharpness;
    _volume.doubleValue = c->audio_volume;
    _scrollSpeed.doubleValue = c->camera_scroll_speed;
    _dragDivisor.doubleValue = c->camera_drag_divisor;
    _deadzone.doubleValue = c->camera_drag_deadzone;
    _overscroll.doubleValue = c->camera_overscroll;
    _clock.doubleValue = c->sim_clock_ms;
    _sprBudget.doubleValue = c->spr_budget;
    _sprSleep.doubleValue = c->spr_sleep_us;
    _hwySpeed.doubleValue = c->hwy_speed;
    _gentleShare.integerValue = c->sim_gentle_share;
    set_check(_fullscreen, sc3k_host_is_fullscreen());
    set_check(_tickerSmooth, c->ticker_smooth);
    set_check(_gpuGlyphs, c->gpu_glyphs);
    set_check(_vectorGlyphs, c->vector_glyphs);
    set_check(_gpuThread, c->gpu_thread);
    set_check(_perfHud, c->perf_hud);
    set_check(_audio, c->audio_enabled);
    set_check(_modernCamera, c->modern_camera);
    set_check(_edgeSlide, c->camera_edge_slide);
    set_check(_arrowsKeep, c->camera_arrows_keep);
    set_check(_bigCity, c->big_city_enabled);
    set_check(_runWhileScrolling, c->sim_run_while_scrolling);
    set_check(_sirenFix, c->sim_siren_fix);
    set_check(_lvWrapFix, c->sim_lv_wrap_fix);
    set_check(_noChurn, c->sim_no_churn);
    set_check(_noPause, c->sim_nopause);
    set_check(_simSandbox, c->sim_sandbox);
    set_check(_simGentle, c->sim_gentle);
    set_check(_speedKeys, c->speed_keys);
    set_check(_cloudSync, c->cloud_sync);
    select_tag(_autosaveMinutes, c->autosave_minutes);
    select_tag(_autosaveSlots, c->autosave_slots);
    [self refreshAutosaveStatus];
    _gentleShare.enabled = c->sim_gentle != 0;
    BOOL cam = c->modern_camera != 0;
    for (NSControl *v in @[ _scrollSpeed, _dragDivisor, _deadzone, _overscroll, _edgeSlide, _arrowsKeep ])
        v.enabled = cam;
    _mapSize.enabled = c->big_city_enabled != 0;
    _sharpness.enabled = c->scale_mode == SC3K_SCALE_SHARP || c->scale_mode == SC3K_SCALE_METALFX;
    _vectorGlyphs.enabled = c->gpu_glyphs != 0;
    [self refreshLabels];
}

/* The fields and note show the size SC3U will be given, so a snapped request is visible before restart. */
- (void)showResolution {
    int w = 0, h = 0;
    sc3k_config_start_size(sc3k_config_global(), &w, &h);
    _customWidth.integerValue = w;
    _customHeight.integerValue = h;
    _resolutionNote.stringValue = [NSString stringWithFormat:@"Starts at %d × %d. Applies after restart.", w, h];
}

- (void)readIntoConfig {
    sc3k_config_t *c = sc3k_config_global();
    c->scale_mode = (sc3k_scale_mode_t)_scale.selectedTag;
    c->retina_scale = (sc3k_retina_scale_t)_retina.selectedTag;
    c->fps_cap = (int)_fps.selectedTag;
    c->ticker_smooth = is_on(_tickerSmooth);
    c->big_city_size = sc3k_config_snap_map_size((int)_mapSize.selectedTag);
    c->sharpness = (float)_sharpness.doubleValue;
    c->audio_volume = (float)_volume.doubleValue;
    c->camera_scroll_speed = (float)_scrollSpeed.doubleValue;
    c->camera_drag_divisor = (int)std::lround(_dragDivisor.doubleValue);
    c->camera_drag_deadzone = (float)_deadzone.doubleValue;
    c->camera_overscroll = (int)std::lround(_overscroll.doubleValue);
    c->sim_clock_ms = (int)std::lround(_clock.doubleValue / 10.0) * 10;
    c->spr_budget = (float)_sprBudget.doubleValue;
    c->spr_sleep_us = (int)std::lround(_sprSleep.doubleValue);
    c->hwy_speed = (float)_hwySpeed.doubleValue;
    c->fullscreen = is_on(_fullscreen);
    c->gpu_glyphs = is_on(_gpuGlyphs);
    c->vector_glyphs = is_on(_vectorGlyphs);
    c->gpu_thread = is_on(_gpuThread);
    c->perf_hud = is_on(_perfHud);
    c->audio_enabled = is_on(_audio);
    c->modern_camera = is_on(_modernCamera);
    c->camera_edge_slide = is_on(_edgeSlide);
    c->camera_arrows_keep = is_on(_arrowsKeep);
    c->big_city_enabled = is_on(_bigCity);
    c->sim_run_while_scrolling = is_on(_runWhileScrolling);
    c->sim_siren_fix = is_on(_sirenFix);
    c->sim_lv_wrap_fix = is_on(_lvWrapFix);
    c->sim_no_churn = is_on(_noChurn);
    c->sim_nopause = is_on(_noPause);
    c->sim_sandbox = is_on(_simSandbox);
    c->sim_gentle = is_on(_simGentle);
    c->sim_gentle_share = (int)std::lround(_gentleShare.doubleValue);
    c->speed_keys = is_on(_speedKeys);
    c->cloud_sync = is_on(_cloudSync);
    c->autosave_minutes = (int)_autosaveMinutes.selectedTag;
    c->autosave_slots = (int)_autosaveSlots.selectedTag;
}

/* Every change is written through and applied live, so there is no unsaved state to lose. */
- (void)commit {
    if (sc3k_config_save(sc3k_config_global(), sc3k_user_dir()) != 0)
        fprintf(stderr, "[ui] could not save %s/%s\n", sc3k_user_dir(), SC3K_CONFIG_FILE);
    sc3k_cloud_set_enabled(sc3k_config_global()->cloud_sync);
    sc3k_host_apply_live_settings();
}

- (void)changed:(id)sender {
    if (sender == _customWidth || sender == _customHeight) {
        int w = (int)_customWidth.integerValue, h = (int)_customHeight.integerValue;
        if (w < 320 || w > 8192 || h < 240 || h > 8192) return;
        sc3k_config_snap_resolution(w, h, 0, 0, &w, &h);
        sc3k_config_global()->start_w = w;
        sc3k_config_global()->start_h = h;
        select_tag(_resolution, -2);
        [self showResolution];
    }
    [self readIntoConfig];
    _gentleShare.enabled = sc3k_config_global()->sim_gentle != 0;
    [self commit];
}

- (void)resolutionChosen:(NSPopUpButton *)sender {
    int tag = (int)sender.selectedTag;
    sc3k_config_t *c = sc3k_config_global();
    if (tag >= 0 && tag < (int)std::size(kResolutionSizes)) {
        c->start_w = kResolutionSizes[tag][0];
        c->start_h = kResolutionSizes[tag][1];
    } else if (tag == -1) {
        c->start_w = 0;
        c->start_h = 0;
    }
    [self showResolution];
    [self commit];
}

- (void)presetChosen:(NSPopUpButton *)sender {
    sc3k_config_apply_preset(sc3k_config_global(), (sc3k_preset_t)sender.selectedTag);
    [self commit];
}

- (void)restoreDefaults:(id)sender {
    (void)sender;
    sc3k_config_t *c = sc3k_config_global();
    sc3k_config_t keep = *c;
    sc3k_config_defaults(c);
    c->headless = keep.headless;
    c->permissive = keep.permissive;
    memcpy(c->dump_frames, keep.dump_frames, sizeof c->dump_frames);
    memcpy(c->dump_dir, keep.dump_dir, sizeof c->dump_dir);
    memcpy(c->cloud_dir, keep.cloud_dir, sizeof c->cloud_dir);
    [self commit];
}

- (void)done:(id)sender {
    (void)sender;
    [_panel performClose:nil];
}

- (void)openSettings:(id)sender {
    (void)sender;
    if (!_panel) [self buildPanel];
    [self syncFromConfig];
    [NSApp activate];
    [_panel makeKeyAndOrderFront:nil];
}

- (void)toggleFullscreen:(id)sender {
    (void)sender;
    sc3k_host_toggle_fullscreen();
}

- (void)scaleChosen:(NSMenuItem *)sender {
    sc3k_config_global()->scale_mode = (sc3k_scale_mode_t)(sender.tag - kScaleTagBase);
    [self commit];
}

- (void)presetMenuChosen:(NSMenuItem *)sender {
    sc3k_config_apply_preset(sc3k_config_global(), (sc3k_preset_t)(sender.tag - kPresetTagBase));
    [self commit];
}

- (BOOL)validateMenuItem:(NSMenuItem *)item {
    const sc3k_config_t *c = sc3k_config_global();
    NSInteger t = item.tag;
    BOOL on = NO;
    if (t == kFullscreenTag)
        on = sc3k_host_is_fullscreen() != 0;
    else if (t >= kScaleTagBase && t < kScaleTagBase + 16)
        on = t - kScaleTagBase == c->scale_mode;
    else if (t >= kPresetTagBase && t < kPresetTagBase + 16)
        on = t - kPresetTagBase == sc3k_config_detect_preset(c);
    item.state = on ? NSControlStateValueOn : NSControlStateValueOff;
    return YES;
}

- (NSMenuItem *)item:(NSString *)title action:(SEL)action key:(NSString *)key tag:(NSInteger)tag {
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:title action:action keyEquivalent:key];
    it.target = self;
    it.tag = tag;
    return it;
}

static NSMenu *top_menu(NSMenu *bar, NSString *title, NSInteger index) {
    NSInteger at = [bar indexOfItemWithTitle:title];
    if (at >= 0) return [bar itemAtIndex:at].submenu;
    NSMenuItem *it = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
    it.submenu = [[NSMenu alloc] initWithTitle:title];
    [bar insertItem:it atIndex:std::min(index, bar.numberOfItems)];
    return it.submenu;
}

- (void)installMenus {
    NSMenu *bar = NSApp.mainMenu;
    if (!bar) {
        bar = [NSMenu new];
        NSMenuItem *app = [NSMenuItem new];
        app.submenu = [[NSMenu alloc] initWithTitle:@"Te Tāone 3000"];
        [bar addItem:app];
        NSApp.mainMenu = bar;
    }
    NSMenu *app = [bar itemAtIndex:0].submenu;
    if (app && ![app itemWithTag:kSettingsTag]) {
        NSInteger at = std::min<NSInteger>(1, app.numberOfItems);
        [app insertItem:[NSMenuItem separatorItem] atIndex:at];
        [app insertItem:[self item:@"Settings…" action:@selector(openSettings:) key:@"," tag:kSettingsTag]
                atIndex:at + 1];
    }

    NSInteger window_at = [bar indexOfItemWithTitle:@"Window"];
    NSInteger insert_at = window_at >= 0 ? window_at : bar.numberOfItems;
    NSMenu *view = top_menu(bar, @"View", insert_at);
    for (NSMenuItem *it in [view.itemArray copy])
        if (it.action == @selector(toggleFullScreen:)) [view removeItem:it];
    if (![view itemWithTag:kFullscreenTag]) {
        NSMenuItem *fs = [self item:@"Toggle Fullscreen"
                             action:@selector(toggleFullscreen:)
                                key:@"f"
                                tag:kFullscreenTag];
        fs.keyEquivalentModifierMask = NSEventModifierFlagControl | NSEventModifierFlagCommand;
        [view addItem:fs];
    }

    insert_at = [bar indexOfItemWithSubmenu:view] + 1;
    NSMenu *scaling = top_menu(bar, @"Scaling", insert_at);
    if (scaling.numberOfItems == 0)
        for (const Choice &c : kScaleChoices)
            [scaling addItem:[self item:ns(c.title)
                                 action:@selector(scaleChosen:)
                                    key:@""
                                    tag:kScaleTagBase + c.value]];
    NSMenu *preset = top_menu(bar, @"Preset", insert_at + 1);
    if (preset.numberOfItems == 0)
        for (const Choice &c : kPresetChoices)
            [preset addItem:[self item:ns(c.title)
                                action:@selector(presetMenuChosen:)
                                   key:@""
                                   tag:kPresetTagBase + c.value]];
}

- (void)windowWillClose:(NSNotification *)n {
    (void)n;
    if (sc3k_config_save(sc3k_config_global(), sc3k_user_dir()) != 0)
        fprintf(stderr, "[ui] could not save %s/%s\n", sc3k_user_dir(), SC3K_CONFIG_FILE);
}

@end

static SC3KUI *g_ui;

static void on_main(void (^block)(void)) {
    if ([NSThread isMainThread])
        block();
    else
        dispatch_async(dispatch_get_main_queue(), block);
}

static bool ui_available() {
    return NSApp != nil && !sc3k_host_is_headless();
}

/* mainBundle covers both bundle and raw-binary launches; the ../Resources hop covers a bare executable. */
static NSImage *bundle_app_icon(NSString *__strong *source) {
    NSBundle *bundle = [NSBundle mainBundle];
    NSArray<NSString *> *candidates = @[
        [bundle pathForResource:@"TeTaone3000" ofType:@"icns"] ?: @"",
        [bundle.bundlePath stringByAppendingPathComponent:@"Contents/Resources/TeTaone3000.icns"],
        [bundle.bundlePath stringByAppendingPathComponent:@"../Resources/TeTaone3000.icns"],
    ];
    for (NSString *path in candidates) {
        if (path.length == 0) continue;
        NSImage *icon = [[NSImage alloc] initWithContentsOfFile:path];
        if (icon) {
            *source = path;
            return icon;
        }
    }
    return nil;
}

/* Main thread only, after the game window is on screen. Headless and frame-dump runs never call it. */
void sc3k_macos_ui_show_first_run_hint(void) {
    if (!ui_available()) return;
    sc3k_config_t *cfg = sc3k_config_global();
    if (cfg == nullptr || cfg->first_run_hint_shown || cfg->dump_frames[0] != '\0') return;
    static bool scheduled = false;
    if (scheduled) return;
    scheduled = true;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(1.5 * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
      @autoreleasepool {
          if (cfg->first_run_hint_shown) return;
          /* Persist as it appears: quitting with the sheet still open must not nag again next launch. */
          cfg->first_run_hint_shown = 1;
          if (sc3k_config_save(cfg, sc3k_user_dir()) != 0)
              fprintf(stderr, "[ui] could not save %s/%s\n", sc3k_user_dir(), SC3K_CONFIG_FILE);
          fprintf(stderr, "[ui] first-run hint shown\n");
          NSAlert *alert = [[NSAlert alloc] init];
          alert.alertStyle = NSAlertStyleInformational;
          alert.messageText = @"Quick keys: ⌘ Return for fullscreen · ⌘ , for Settings";
          [alert addButtonWithTitle:@"Got it"];
          void (^done)(NSModalResponse) = ^(NSModalResponse response) {
            (void)response;
          };
          NSWindow *host = nil;
          for (NSWindow *window in NSApp.windows) {
              if (window.isVisible && ![window isKindOfClass:[NSPanel class]]) {
                  host = window;
                  break;
              }
          }
          if (host != nil) {
              [alert beginSheetModalForWindow:host completionHandler:done];
          } else {
              [alert runModal];
              done(NSAlertFirstButtonReturn);
          }
      }
    });
}

void sc3k_macos_ui_set_app_icon(void) {
    if (!ui_available()) return;
    on_main(^{
      @autoreleasepool {
          NSString *path = nil;
          NSImage *icon = bundle_app_icon(&path);
          if (!icon) {
              fprintf(stderr, "[ui] no TeTaone3000.icns in the bundle; the Dock keeps the generic icon\n");
              return;
          }
          NSApp.applicationIconImage = icon;
          NSSize size = icon.size;
          fprintf(stderr, "[ui] app icon %.0fx%.0f (%ld representations) from %s\n", size.width, size.height,
                  (long)icon.representations.count, path.UTF8String);
      }
    });
}

/* Main thread only. Points, as start_w/start_h are, for the screen the window opens on. */
void sc3k_macos_display_area(int *w, int *h) {
    *w = 0, *h = 0;
    NSScreen *screen = NSScreen.mainScreen;
    if (!screen) return;
    int notch = 0;
    if (@available(macOS 12.0, *)) notch = (int)std::lround(screen.safeAreaInsets.top);
    sc3k_config_fullscreen_area((int)std::lround(screen.frame.size.width), (int)std::lround(screen.frame.size.height),
                                notch, w, h);
}

void sc3k_macos_ui_install(void) {
    if (!ui_available()) return;
    on_main(^{
      @autoreleasepool {
          if (!g_ui) g_ui = [SC3KUI new];
          [g_ui installMenus];
      }
    });
}

void sc3k_macos_ui_open_settings(void) {
    if (!ui_available()) return;
    on_main(^{
      @autoreleasepool {
          if (!g_ui) {
              g_ui = [SC3KUI new];
              [g_ui installMenus];
          }
          [g_ui openSettings:nil];
      }
    });
}

void sc3k_macos_ui_sync(void) {
    if (!g_ui) return;
    on_main(^{
      [g_ui syncFromConfig];
    });
}
