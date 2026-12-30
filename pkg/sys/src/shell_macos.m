// The AppKit side of the shell: the menu bar item, notices of macOS, signals, drops from the
// Finder, the hotkey recorder, file panels, and the pasteboard.
//
// Each callback puts one line into a queue and wakes the event loop. The Blood loop takes the
// lines with `oc_sys_shell_poll`, so no callback changes the state of the application.

#import <AppKit/AppKit.h>
#import <ImageIO/ImageIO.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <fcntl.h>
#include <objc/runtime.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

extern int32_t oc_sys_system_is_dark(void);

static NSString *text_of(const uint8_t *ptr, size_t len) {
    NSString *s = [[NSString alloc] initWithBytes:ptr length:len encoding:NSUTF8StringEncoding];
    return s ?: @"";
}

// Returns the number of bytes, 0 for no text, or -1 if the buffer is too small.
static int64_t write_text(NSString *s, uint8_t *buf, size_t cap) {
    NSData *d = [s dataUsingEncoding:NSUTF8StringEncoding];
    if (d.length == 0) return 0;
    if (d.length > cap) return -1;
    memcpy(buf, d.bytes, d.length);
    return (int64_t)d.length;
}

// --- The queue ---------------------------------------------------------------

static NSMutableArray<NSString *> *g_lines;

// Ends the wait of the event loop.
static void wake_loop(void) {
    if (!NSApp) return;
    NSEvent *wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
                                       location:NSZeroPoint
                                  modifierFlags:0
                                      timestamp:0
                                   windowNumber:0
                                        context:nil
                                        subtype:0
                                          data1:0
                                          data2:0];
    [NSApp postEvent:wake atStart:NO];
}

static void push_line(NSString *line) {
    if (!g_lines) g_lines = [NSMutableArray array];
    [g_lines addObject:line];
    wake_loop();
}

int64_t oc_sys_shell_poll(uint8_t *buf, size_t cap) {
    @autoreleasepool {
        while (g_lines.count > 0) {
            NSString *line = g_lines[0];
            [g_lines removeObjectAtIndex:0];
            int64_t n = write_text(line, buf, cap);
            if (n > 0) return n;
        }
        return 0;
    }
}

// --- Work while macOS tracks the pointer ---------------------------------------

static const NSTimeInterval LIVE_INTERVAL = 0.01;

typedef void (*LiveTick)(uint64_t ctx);
static LiveTick g_live_tick;
static uint64_t g_live_ctx;

// A menu and a move of the window run a loop of their own inside `sendEvent:`. The timer has only
// the mode of that loop, so it costs nothing at other times.
void oc_sys_live_begin(LiveTick tick, uint64_t ctx) {
    static NSTimer *timer;
    g_live_tick = tick;
    g_live_ctx = ctx;
    if (timer) return;
    timer = [NSTimer timerWithTimeInterval:LIVE_INTERVAL
                                   repeats:YES
                                     block:^(NSTimer *t) {
                                         if (g_live_ctx) g_live_tick(g_live_ctx);
                                     }];
    [NSRunLoop.mainRunLoop addTimer:timer forMode:NSEventTrackingRunLoopMode];
}

void oc_sys_live_end(void) { g_live_ctx = 0; }

// --- The menu bar item -------------------------------------------------------

static const CGFloat ROW_WIDTH = 270, ROW_TOP = 4, ROW_SIDE = 14, ROW_BOTTOM = 8;
static const CGFloat TITLE_HEIGHT = 17, SLIDER_HEIGHT = 20, ROW_GAP = 2, SUN_WIDTH = 16, SUN_GAP = 6;

@interface OCMenuBar : NSObject <NSMenuDelegate>
@property(nonatomic, strong) NSStatusItem *item;
@property(nonatomic, strong) NSMenu *menu;
@property(nonatomic, strong) NSTextField *value;
@property(nonatomic, copy) NSString *shown;
@property(nonatomic, copy) NSString *waiting;
@property(nonatomic) BOOL open;
@property(nonatomic) int moved_to;
@end

static OCMenuBar *g_bar;

static NSTextField *row_label(NSString *text, NSFont *font, NSColor *color, NSRect frame) {
    NSTextField *l = [NSTextField labelWithString:text];
    l.font = font;
    l.textColor = color;
    l.frame = frame;
    return l;
}

static NSString *queue_line(NSString *field) {
    return field.length > 0 ? [field stringByReplacingOccurrencesOfString:@" " withString:@"\t"] : nil;
}

static void add_sun(NSView *row, NSString *name, CGFloat x, NSAutoresizingMaskOptions mask) {
    NSImage *image = [NSImage imageWithSystemSymbolName:name accessibilityDescription:nil];
    if (!image) return;
    NSImageView *v = [NSImageView imageViewWithImage:image];
    v.frame = NSMakeRect(x, ROW_BOTTOM, SUN_WIDTH, SLIDER_HEIGHT);
    v.contentTintColor = NSColor.secondaryLabelColor;
    v.autoresizingMask = mask;
    [row addSubview:v];
}

@implementation OCMenuBar

- (void)menuWillOpen:(NSMenu *)menu {
    if (menu == self.menu) self.open = YES;
}

// A change of the items while the menu is open would move them under the pointer.
- (void)menuDidClose:(NSMenu *)menu {
    if (menu != self.menu) return;
    self.open = NO;
    if (!self.waiting) return;
    NSString *next = self.waiting;
    self.waiting = nil;
    // The action of the selected item runs after this notice, so its item must stay until then.
    dispatch_async(dispatch_get_main_queue(), ^{
        if (g_bar == self) [self show:next];
    });
}

- (void)select:(NSMenuItem *)sender {
    push_line(sender.representedObject);
}

- (void)brightness:(NSSlider *)sender {
    int percent = (int)lround(sender.doubleValue);
    if (percent == self.moved_to) return;
    self.moved_to = percent;
    self.value.stringValue = [NSString stringWithFormat:@"%d\u00a0%%", percent];
    push_line([NSString stringWithFormat:@"brightness\t%d", percent]);
}

- (NSMenuItem *)itemWithTitle:(NSString *)title line:(NSString *)line key:(NSString *)key {
    NSEventModifierFlags mods = NSEventModifierFlagCommand;
    while (key.length > 1) {
        unichar c = [key characterAtIndex:0];
        mods |= c == '^' ? NSEventModifierFlagControl : c == '~' ? NSEventModifierFlagOption : NSEventModifierFlagShift;
        key = [key substringFromIndex:1];
    }
    NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:title
                                                  action:line ? @selector(select:) : nil
                                           keyEquivalent:key];
    item.keyEquivalentModifierMask = mods;
    item.target = line ? self : nil;
    item.representedObject = line;
    item.enabled = line != nil;
    return item;
}

- (NSMenuItem *)deviceItem:(NSString *)title connected:(BOOL)connected {
    NSMenuItem *item = [self itemWithTitle:title line:nil key:@""];
    NSString *text = [@"●\u2002" stringByAppendingString:title];
    NSMutableAttributedString *a = [[NSMutableAttributedString alloc]
        initWithString:text
            attributes:@{
                NSFontAttributeName : [NSFont menuFontOfSize:0],
                NSForegroundColorAttributeName : NSColor.secondaryLabelColor,
            }];
    [a addAttribute:NSForegroundColorAttributeName
              value:connected ? NSColor.systemGreenColor : NSColor.tertiaryLabelColor
              range:NSMakeRange(0, 1)];
    item.attributedTitle = a;
    return item;
}

- (NSMenuItem *)brightnessItem:(int)value lowest:(int)lowest {
    CGFloat height = ROW_TOP + TITLE_HEIGHT + ROW_GAP + SLIDER_HEIGHT + ROW_BOTTOM;
    CGFloat inner = ROW_WIDTH - 2 * ROW_SIDE;
    CGFloat title_y = ROW_BOTTOM + SLIDER_HEIGHT + ROW_GAP;
    NSView *row = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, ROW_WIDTH, height)];
    row.autoresizingMask = NSViewWidthSizable;
    NSFont *font = [NSFont menuFontOfSize:0];
    [row addSubview:row_label(@"Brightness", font, NSColor.labelColor,
                              NSMakeRect(ROW_SIDE, title_y, inner / 2, TITLE_HEIGHT))];
    NSTextField *number = row_label(
        [NSString stringWithFormat:@"%d\u00a0%%", value],
        [NSFont monospacedDigitSystemFontOfSize:font.pointSize weight:NSFontWeightRegular],
        NSColor.secondaryLabelColor,
        NSMakeRect(ROW_SIDE + inner / 2, title_y, inner / 2, TITLE_HEIGHT));
    number.alignment = NSTextAlignmentRight;
    number.autoresizingMask = NSViewMinXMargin;
    [row addSubview:number];
    self.value = number;
    self.moved_to = value;
    NSSlider *slider = [NSSlider sliderWithValue:value
                                        minValue:lowest
                                        maxValue:100
                                          target:self
                                          action:@selector(brightness:)];
    slider.continuous = YES;
    slider.accessibilityLabel = @"Brightness";
    slider.frame = NSMakeRect(ROW_SIDE + SUN_WIDTH + SUN_GAP, ROW_BOTTOM,
                              inner - 2 * (SUN_WIDTH + SUN_GAP), SLIDER_HEIGHT);
    slider.autoresizingMask = NSViewWidthSizable;
    [row addSubview:slider];
    add_sun(row, @"sun.min", ROW_SIDE, NSViewMaxXMargin);
    add_sun(row, @"sun.max", ROW_WIDTH - ROW_SIDE - SUN_WIDTH, NSViewMinXMargin);
    NSMenuItem *item = [self itemWithTitle:@"Brightness" line:nil key:@""];
    item.view = row;
    return item;
}

- (void)show:(NSString *)rows {
    if (self.open) {
        self.waiting = rows;
        return;
    }
    if ([rows isEqualToString:self.shown]) return;
    self.shown = rows;
    [self.menu removeAllItems];
    [self add:rows to:self.menu];
}

// One row for each line. The first field is the type of the row:
//   device <title> <0|1>            separator
//   submenu <title>                 choice <title> <0|1> <line>   (in the last submenu)
//   check <title> <0|1> <line>      item <title> <key> <line>
//   brightness <value> <lowest>
// The line of a row is what the queue gets. It holds spaces in place of tabs. A row with no line
// is not available. A key is a letter for Command, with "^", "~" and "$" before it for Control,
// Option and Shift.
- (void)add:(NSString *)rows to:(NSMenu *)menu {
    NSMenu *submenu = nil;
    for (NSString *row in [rows componentsSeparatedByString:@"\n"]) {
        NSArray<NSString *> *f = [row componentsSeparatedByString:@"\t"];
        NSString *kind = f[0];
        if ([kind isEqualToString:@"separator"]) {
            [menu addItem:NSMenuItem.separatorItem];
        } else if ([kind isEqualToString:@"device"] && f.count == 3) {
            [menu addItem:[self deviceItem:f[1] connected:f[2].boolValue]];
        } else if ([kind isEqualToString:@"brightness"] && f.count == 3) {
            [menu addItem:[self brightnessItem:f[1].intValue lowest:f[2].intValue]];
        } else if ([kind isEqualToString:@"submenu"] && f.count == 2) {
            NSMenuItem *item = [self itemWithTitle:f[1] line:nil key:@""];
            submenu = [[NSMenu alloc] initWithTitle:f[1]];
            submenu.autoenablesItems = NO;
            item.submenu = submenu;
            item.enabled = YES;
            [menu addItem:item];
        } else if (([kind isEqualToString:@"choice"] || [kind isEqualToString:@"check"]) && f.count == 4) {
            NSMenuItem *item = [self itemWithTitle:f[1] line:queue_line(f[3]) key:@""];
            item.state = f[2].boolValue ? NSControlStateValueOn : NSControlStateValueOff;
            [[kind isEqualToString:@"choice"] ? submenu : menu addItem:item];
        } else if ([kind isEqualToString:@"item"] && f.count == 4) {
            [menu addItem:[self itemWithTitle:f[1] line:queue_line(f[3]) key:f[2]]];
        }
    }
}

@end

static OCMenuBar *new_menu_bar(void) {
    OCMenuBar *bar = [OCMenuBar new];
    bar.menu = [[NSMenu alloc] initWithTitle:@"OpenCraft"];
    bar.menu.autoenablesItems = NO;
    bar.menu.delegate = bar;
    return bar;
}

static void install_menu_bar(void) {
    OCMenuBar *bar = new_menu_bar();
    bar.item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
    NSImage *image = [NSImage imageWithSystemSymbolName:@"square.grid.3x2" accessibilityDescription:@"OpenCraft"];
    if (image) {
        image.template = YES;
        bar.item.button.image = image;
    } else {
        bar.item.button.title = @"OpenCraft";
    }
    bar.item.menu = bar.menu;
    g_bar = bar;
}

void oc_sys_menu_show(const uint8_t *rows, size_t len) {
    @autoreleasepool {
        [g_bar show:text_of(rows, len)];
    }
}

// The menu that `rows` gives, as text, with no status item. For the tests.
int64_t oc_sys_menu_outline(const uint8_t *rows, size_t len, uint8_t *buf, size_t cap) {
    @autoreleasepool {
        OCMenuBar *bar = new_menu_bar();
        [bar show:text_of(rows, len)];
        NSMutableString *out = [NSMutableString string];
        for (NSMenuItem *item in bar.menu.itemArray) {
            [out appendFormat:@"%@%@%@\n", item.state == NSControlStateValueOn ? @"*" : @"",
                              item.separatorItem ? @"-" : item.title, item.enabled || item.separatorItem ? @"" : @" (off)"];
            for (NSMenuItem *child in item.submenu.itemArray) {
                [out appendFormat:@"  %@%@ > %@\n", child.state == NSControlStateValueOn ? @"*" : @"", child.title,
                                  [child.representedObject stringByReplacingOccurrencesOfString:@"\t" withString:@" "]];
            }
        }
        return write_text(out, buf, cap);
    }
}

// --- Menus at the pointer and of the application -------------------------------

// The menu of the last request. Its items need their target until the user chose one.
static OCMenuBar *g_popup;

// Shows `rows` at the pointer. The loop of the application runs the menu, not this call, so that
// the device has its turns while the menu is open. No choice sends nothing.
void oc_sys_popup_menu(const uint8_t *rows, size_t len) {
    @autoreleasepool {
        g_popup = [OCMenuBar new];
        NSMenu *menu = [[NSMenu alloc] initWithTitle:@""];
        menu.autoenablesItems = NO;
        [g_popup add:text_of(rows, len) to:menu];
        NSPoint at = NSEvent.mouseLocation;
        [NSTimer scheduledTimerWithTimeInterval:0
                                        repeats:NO
                                          block:^(NSTimer *t) {
                                              [menu popUpMenuPositioningItem:nil atLocation:at inView:nil];
                                          }];
        wake_loop();
    }
}

static NSMenu *main_submenu(NSString *title) {
    for (NSMenuItem *top in NSApp.mainMenu.itemArray) {
        if ([top.submenu.title isEqualToString:title]) return top.submenu;
    }
    return nil;
}

// Brings the menus Edit and View to the state of the window. An empty name leaves only the verb,
// and the item is not available. `edit` and `view` are rows that follow the items of the toolkit.
void oc_sys_app_menu(const uint8_t *undo, size_t undo_len, const uint8_t *redo, size_t redo_len, int32_t has_control,
                     const uint8_t *edit, size_t edit_len, const uint8_t *view, size_t view_len) {
    @autoreleasepool {
        static OCMenuBar *rows;
        if (!rows) rows = [OCMenuBar new];
        NSMenu *edit_menu = main_submenu(@"Edit"), *view_menu = main_submenu(@"View");
        edit_menu.autoenablesItems = NO;
        for (NSMenu *menu in @[ edit_menu ?: [NSMenu new], view_menu ?: [NSMenu new] ]) {
            for (NSMenuItem *item in [menu.itemArray copy]) {
                if (item.target == rows || (item.separatorItem && item.tag)) [menu removeItem:item];
            }
        }
        // The toolkit sends the key of these items to the control that has the keyboard focus.
        for (NSMenuItem *item in edit_menu.itemArray) {
            BOOL is_undo = item.action == @selector(undo:), is_redo = item.action == @selector(redo:);
            if (is_undo || is_redo) {
                NSString *name = is_undo ? text_of(undo, undo_len) : text_of(redo, redo_len);
                item.title = [is_undo ? @"Undo " : @"Redo " stringByAppendingString:name];
                item.enabled = name.length > 0;
            } else if (item.action == @selector(copy:) || item.action == @selector(paste:)) {
                item.enabled = has_control != 0;
            }
        }
        NSMenuItem *line = NSMenuItem.separatorItem;
        line.tag = 1;
        [rows add:text_of(view, view_len) to:view_menu];
        [view_menu addItem:line];
        for (NSMenuItem *item in [view_menu.itemArray copy]) {
            if (item.target == rows || item == line) continue;
            // Full screen goes to the end, below the rows of this application.
            [view_menu removeItem:item];
            [view_menu addItem:item];
        }
        [rows add:text_of(edit, edit_len) to:edit_menu];
    }
}

// --- Notices of macOS and signals ---------------------------------------------

// "front <bundle identifier>". "." is this application: a development build has no identifier. The
// identifier is empty for an application that has none.
static void push_front(NSRunningApplication *app) {
    if (!app) return;
    NSString *name = app.processIdentifier == getpid() ? @"." : app.bundleIdentifier ?: @"";
    push_line([@"front\t" stringByAppendingString:name]);
}

@interface OCNotices : NSObject
@end

@implementation OCNotices
- (void)willSleep:(NSNotification *)n { push_line(@"power\twill-sleep"); }
- (void)didWake:(NSNotification *)n { push_line(@"power\tdid-wake"); }
- (void)displaysSleep:(NSNotification *)n { push_line(@"power\tdisplays-sleep"); }
- (void)displaysWake:(NSNotification *)n { push_line(@"power\tdisplays-wake"); }
- (void)locked:(NSNotification *)n { push_line(@"power\tlocked"); }
- (void)unlocked:(NSNotification *)n { push_line(@"power\tunlocked"); }
// The defaults of this process can be older than the notice.
- (void)appearance:(NSNotification *)n {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 200 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        push_line(oc_sys_system_is_dark() ? @"appearance\tdark" : @"appearance\tlight");
    });
}
- (void)didActivate:(NSNotification *)n { push_front(n.userInfo[NSWorkspaceApplicationKey]); }
- (void)appMenu:(NSMenuItem *)sender { push_line(sender.representedObject); }
@end

static OCNotices *g_notices;
static NSMutableArray<dispatch_source_t> *g_signals;

static void observe_notices(void) {
    g_notices = [OCNotices new];
    NSNotificationCenter *ws = NSWorkspace.sharedWorkspace.notificationCenter;
    [ws addObserver:g_notices selector:@selector(willSleep:) name:NSWorkspaceWillSleepNotification object:nil];
    [ws addObserver:g_notices selector:@selector(didWake:) name:NSWorkspaceDidWakeNotification object:nil];
    [ws addObserver:g_notices selector:@selector(displaysSleep:) name:NSWorkspaceScreensDidSleepNotification object:nil];
    [ws addObserver:g_notices selector:@selector(displaysWake:) name:NSWorkspaceScreensDidWakeNotification object:nil];
    [ws addObserver:g_notices selector:@selector(didActivate:) name:NSWorkspaceDidActivateApplicationNotification object:nil];
    push_front(NSWorkspace.sharedWorkspace.frontmostApplication);
    NSDistributedNotificationCenter *dc = NSDistributedNotificationCenter.defaultCenter;
    NSDictionary<NSString *, NSString *> *names = @{
        @"com.apple.screenIsLocked" : @"locked:",
        @"com.apple.screenIsUnlocked" : @"unlocked:",
        @"AppleInterfaceThemeChangedNotification" : @"appearance:",
    };
    for (NSString *name in names) {
        [dc addObserver:g_notices
                  selector:NSSelectorFromString(names[name])
                      name:name
                    object:nil
        suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
    }
}

static void keep_process(int sig) { (void)sig; }

// Call before the lock file gets the number of this process: a second start then sends SIGUSR1, and
// that signal stops a process with no handler.
void oc_sys_forward_signals(void) {
    g_signals = [NSMutableArray array];
    struct { int sig; NSString *line; } map[] = {
        { SIGTERM, @"quit" }, { SIGINT, @"quit" }, { SIGHUP, @"quit" }, { SIGUSR1, @"second-start" },
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        NSString *line = [NSString stringWithFormat:@"%@\t%d", map[i].line, map[i].sig];
        // A handler, not SIG_IGN: a child process would inherit an ignored signal.
        signal(map[i].sig, keep_process);
        dispatch_source_t src = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, (uintptr_t)map[i].sig, 0,
                                                       dispatch_get_main_queue());
        dispatch_source_set_event_handler(src, ^{ push_line(line); });
        dispatch_resume(src);
        [g_signals addObject:src];
    }
}

// The toolkit makes the application menu with no About and no Settings item.
static void add_app_menu_items(void) {
    NSMenu *app = NSApp.mainMenu.itemArray.firstObject.submenu;
    if (!app) return;
    NSMenuItem *about = [[NSMenuItem alloc] initWithTitle:@"About OpenCraft" action:@selector(appMenu:) keyEquivalent:@""];
    about.representedObject = @"about";
    NSMenuItem *settings = [[NSMenuItem alloc] initWithTitle:@"Settings…" action:@selector(appMenu:) keyEquivalent:@","];
    settings.representedObject = @"settings";
    about.target = settings.target = g_notices;
    [app insertItem:about atIndex:0];
    [app insertItem:NSMenuItem.separatorItem atIndex:1];
    [app insertItem:settings atIndex:2];
    [app insertItem:NSMenuItem.separatorItem atIndex:3];
}

int32_t oc_sys_signal_open(int32_t pid) {
    // 0 and a negative number are groups of processes.
    return pid > 0 && kill(pid, SIGUSR1) == 0 ? 1 : 0;
}

// --- The hotkey recorder -------------------------------------------------------

// Bits of the modifiers in the order of `hotkey_mod_mask` in sys.blood.
static uint32_t modifier_bits(NSEventModifierFlags flags) {
    struct { NSEventModifierFlags any; NSUInteger left, right; uint32_t bit; } map[] = {
        { NSEventModifierFlagControl, 0x01, 0x2000, 0 },
        { NSEventModifierFlagOption, 0x20, 0x40, 2 },
        { NSEventModifierFlagShift, 0x02, 0x04, 4 },
        { NSEventModifierFlagCommand, 0x08, 0x10, 6 },
    };
    uint32_t bits = 0;
    for (int i = 0; i < 4; i++) {
        if (!(flags & map[i].any)) continue;
        bool right = (flags & map[i].right) != 0;
        if (!right || (flags & map[i].left)) bits |= 1u << map[i].bit;
        if (right) bits |= 1u << (map[i].bit + 1);
    }
    if (flags & NSEventModifierFlagFunction) bits |= 1u << 8;
    return bits;
}

static BOOL g_recording;
static uint32_t g_held, g_candidate;
// The key codes that OpenCraft can send. A push of a different key records nothing.
static uint8_t g_hotkey_keys[128];

static BOOL is_hotkey_key(unsigned short code) {
    return code < sizeof(g_hotkey_keys) && g_hotkey_keys[code] != 0;
}

// Takes one event while the recorder is on. A press of modifiers alone counts at the release.
static BOOL record_event(NSEvent *e) {
    if (e.type == NSEventTypeFlagsChanged) {
        uint32_t bits = modifier_bits(e.modifierFlags);
        if (bits == 0) {
            if (g_candidate) {
                push_line([NSString stringWithFormat:@"hotkey\t%u\t-1", g_candidate]);
                g_recording = NO;
            }
            g_held = g_candidate = 0;
        } else {
            if (bits & ~g_held) g_candidate = bits;
            g_held = bits;
        }
        return YES;
    }
    if (e.type == NSEventTypeKeyUp) return YES;
    if (e.type != NSEventTypeKeyDown) return NO;
    if (e.isARepeat || !is_hotkey_key(e.keyCode)) return YES;
    uint32_t bits = modifier_bits(e.modifierFlags);
    // macOS sets the Fn flag for each arrow and function key.
    NSString *chars = e.charactersIgnoringModifiers;
    if (chars.length > 0 && [chars characterAtIndex:0] >= 0xF700 && [chars characterAtIndex:0] <= 0xF8FF) bits &= ~(1u << 8);
    g_recording = NO;
    g_held = g_candidate = 0;
    push_line(e.keyCode == 53 && bits == 0 ? @"hotkey-cancel"
                                           : [NSString stringWithFormat:@"hotkey\t%u\t%d", bits, (int)e.keyCode]);
    return YES;
}

typedef NSEvent *(*NextEventFn)(id, SEL, NSEventMask, NSDate *, NSRunLoopMode, BOOL);
static NextEventFn g_next_event;

// The toolkit reads the key events of its window before `sendEvent:`, and its key events have no
// side of a modifier. The recorder must thus take the events where the toolkit gets them.
static NSEvent *next_event_or_record(id self, SEL cmd, NSEventMask mask, NSDate *until, NSRunLoopMode mode, BOOL dequeue) {
    NSEvent *e = g_next_event(self, cmd, mask, until, mode, dequeue);
    while (e && g_recording && dequeue && record_event(e)) e = g_next_event(self, cmd, mask, until, mode, dequeue);
    return e;
}

// `keys` has one byte for each key code, 1 for a key that a hotkey can have. No keys stop the recorder.
void oc_sys_hotkey_record(const uint8_t *keys, size_t len) {
    BOOL on = len > 0;
    memset(g_hotkey_keys, 0, sizeof(g_hotkey_keys));
    if (on) memcpy(g_hotkey_keys, keys, MIN(len, sizeof(g_hotkey_keys)));
    if (on && !g_next_event) {
        Method m = class_getInstanceMethod([NSApp class], @selector(nextEventMatchingMask:untilDate:inMode:dequeue:));
        g_next_event = (NextEventFn)method_setImplementation(m, (IMP)next_event_or_record);
    }
    g_recording = on;
    g_held = g_candidate = 0;
}

// --- Drops from the Finder -----------------------------------------------------

static NSString *drop_point(NSView *view, id<NSDraggingInfo> info) {
    NSPoint p = [view convertPoint:info.draggingLocation fromView:nil];
    return [NSString stringWithFormat:@"%d\t%d", (int)lround(p.x), (int)lround(p.y)];
}

static NSURL *drop_url(id<NSDraggingInfo> info) {
    NSArray<NSURL *> *urls = [info.draggingPasteboard readObjectsForClasses:@[ NSURL.class ]
                                                                    options:@{ NSPasteboardURLReadingFileURLsOnlyKey : @YES }];
    return urls.count == 1 ? urls[0] : nil;
}

static NSDragOperation drag_moved(id self, SEL cmd, id<NSDraggingInfo> info) {
    if (!drop_url(info)) return NSDragOperationNone;
    push_line([@"drag\t" stringByAppendingString:drop_point(self, info)]);
    return NSDragOperationCopy;
}

static void drag_left(id self, SEL cmd, id<NSDraggingInfo> info) { push_line(@"drag-left"); }

static BOOL drag_dropped(id self, SEL cmd, id<NSDraggingInfo> info) {
    NSURL *url = drop_url(info);
    if (!url) return NO;
    push_line([NSString stringWithFormat:@"drop\t%@\t%@", drop_point(self, info), url.path]);
    return YES;
}

static void accept_drops(void) {
    Class cls = NSClassFromString(@"UiMetalView");
    NSString *moved = [NSString stringWithFormat:@"%s@:@", @encode(NSDragOperation)];
    class_addMethod(cls, @selector(draggingEntered:), (IMP)drag_moved, moved.UTF8String);
    class_addMethod(cls, @selector(draggingUpdated:), (IMP)drag_moved, moved.UTF8String);
    class_addMethod(cls, @selector(draggingExited:), (IMP)drag_left, "v@:@");
    class_addMethod(cls, @selector(performDragOperation:), (IMP)drag_dropped, "c@:@");
    for (NSWindow *w in NSApp.windows) {
        NSMutableArray<NSView *> *todo = [NSMutableArray array];
        if (w.contentView) [todo addObject:w.contentView];
        while (todo.count > 0) {
            NSView *v = todo.lastObject;
            [todo removeLastObject];
            if (cls && [v isKindOfClass:cls]) [v registerForDraggedTypes:@[ NSPasteboardTypeFileURL ]];
            [todo addObjectsFromArray:v.subviews];
        }
    }
}

// --- Start and stop ------------------------------------------------------------

// Call after the window exists: the toolkit makes the application object and its menu.
void oc_sys_shell_start(void) {
    @autoreleasepool {
        observe_notices();
        install_menu_bar();
        add_app_menu_items();
        accept_drops();
    }
}

void oc_sys_shell_stop(void) {
    @autoreleasepool {
        for (dispatch_source_t s in g_signals) dispatch_source_cancel(s);
        g_signals = nil;
        if (g_notices) {
            [NSWorkspace.sharedWorkspace.notificationCenter removeObserver:g_notices];
            [NSDistributedNotificationCenter.defaultCenter removeObserver:g_notices];
            g_notices = nil;
        }
        if (g_bar) {
            [NSStatusBar.systemStatusBar removeStatusItem:g_bar.item];
            g_bar = nil;
        }
    }
}

// --- File panels ---------------------------------------------------------------

// A panel does not stop the loop: the device must operate while the panel is open. The answer is
// the line "file <request> <path>", with no path after a cancel.
static void show_panel(NSSavePanel *panel, NSString *request, NSString *title, NSString *button) {
    panel.message = title;
    if (button.length > 0) panel.prompt = button;
    void (^done)(NSModalResponse) = ^(NSModalResponse r) {
        NSString *path = r == NSModalResponseOK ? panel.URL.path : @"";
        push_line([NSString stringWithFormat:@"file\t%@\t%@", request, path]);
    };
    NSWindow *host = NSApp.keyWindow;
    if (host) {
        [panel beginSheetModalForWindow:host completionHandler:done];
    } else {
        [panel beginWithCompletionHandler:done];
    }
}

void oc_sys_open_panel(const uint8_t *req, size_t req_len, const uint8_t *title, size_t title_len,
                       const uint8_t *exts, size_t exts_len) {
    @autoreleasepool {
        NSOpenPanel *panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        NSMutableArray<UTType *> *types = [NSMutableArray array];
        for (NSString *ext in [text_of(exts, exts_len) componentsSeparatedByString:@","]) {
            if (ext.length == 0) continue;
            UTType *t = [ext isEqualToString:@"app"] ? UTTypeApplicationBundle : [UTType typeWithFilenameExtension:ext];
            if (t) [types addObject:t];
            if ([ext isEqualToString:@"app"]) panel.directoryURL = [NSURL fileURLWithPath:@"/Applications"];
        }
        // With no type, the user can also choose a folder.
        if (types.count > 0) panel.allowedContentTypes = types;
        else panel.canChooseDirectories = YES;
        show_panel(panel, text_of(req, req_len), text_of(title, title_len), @"Choose");
    }
}

void oc_sys_save_panel(const uint8_t *req, size_t req_len, const uint8_t *title, size_t title_len,
                       const uint8_t *name, size_t name_len) {
    @autoreleasepool {
        NSSavePanel *panel = [NSSavePanel savePanel];
        panel.nameFieldStringValue = text_of(name, name_len);
        show_panel(panel, text_of(req, req_len), text_of(title, title_len), @"");
    }
}

// --- The pasteboard ------------------------------------------------------------

void oc_sys_pasteboard_set_text(const uint8_t *text, size_t len) {
    @autoreleasepool {
        NSString *s = [[NSString alloc] initWithBytes:text length:len encoding:NSUTF8StringEncoding];
        if (s == nil) return;
        [NSPasteboard.generalPasteboard clearContents];
        [NSPasteboard.generalPasteboard setString:s forType:NSPasteboardTypeString];
    }
}

int64_t oc_sys_pasteboard_change(void) {
    @autoreleasepool {
        return (int64_t)NSPasteboard.generalPasteboard.changeCount;
    }
}

static NSURL *copied_file(NSPasteboard *pb) {
    return [pb readObjectsForClasses:@[ NSURL.class ]
                             options:@{ NSPasteboardURLReadingFileURLsOnlyKey : @YES }].firstObject;
}

static BOOL is_application(NSString *path) {
    BOOL dir = NO;
    return [path.pathExtension.lowercaseString isEqualToString:@"app"] &&
           [NSFileManager.defaultManager fileExistsAtPath:path isDirectory:&dir] && dir;
}

// Gives the path of a copied file, or writes copied image data to `temp` and gives `temp`.
int64_t oc_sys_pasteboard_file(const uint8_t *temp, size_t temp_len, uint8_t *buf, size_t cap) {
    @autoreleasepool {
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        NSURL *file = copied_file(pb);
        if (file) return write_text(file.path, buf, cap);
        NSData *png = [pb dataForType:NSPasteboardTypePNG];
        if (!png) {
            NSData *tiff = [pb dataForType:NSPasteboardTypeTIFF];
            NSBitmapImageRep *rep = tiff ? [NSBitmapImageRep imageRepWithData:tiff] : nil;
            png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        }
        if (!png) return 0;
        NSString *path = text_of(temp, temp_len);
        if (![png writeToFile:path atomically:YES]) return -1;
        return write_text(path, buf, cap);
    }
}

// The kinds of image file. OpenCraft reads each kind itself, but not TIFF.
enum { IMAGE_NONE = 0, IMAGE_READABLE = 1, IMAGE_TIFF = 2 };

// The content gives the kind, not the name of the file.
static int32_t image_kind(NSString *path) {
    BOOL dir = NO;
    if (![NSFileManager.defaultManager fileExistsAtPath:path isDirectory:&dir] || dir) return IMAGE_NONE;
    CGImageSourceRef src = CGImageSourceCreateWithURL((__bridge CFURLRef)[NSURL fileURLWithPath:path], NULL);
    if (!src) return IMAGE_NONE;
    NSString *type = (__bridge NSString *)CGImageSourceGetType(src);
    int32_t kind = IMAGE_NONE;
    if ([type isEqualToString:UTTypeTIFF.identifier]) kind = IMAGE_TIFF;
    for (UTType *t in @[ UTTypePNG, UTTypeJPEG, UTTypeGIF, UTTypeBMP, UTTypeWebP ]) {
        if ([type isEqualToString:t.identifier]) kind = IMAGE_READABLE;
    }
    CFRelease(src);
    return kind;
}

int32_t oc_sys_image_kind(const uint8_t *path, size_t path_len) {
    @autoreleasepool {
        return image_kind(text_of(path, path_len));
    }
}

int32_t oc_sys_image_to_png(const uint8_t *path, size_t path_len, const uint8_t *out, size_t out_len) {
    @autoreleasepool {
        NSData *data = [NSData dataWithContentsOfFile:text_of(path, path_len)];
        NSBitmapImageRep *rep = data ? [NSBitmapImageRep imageRepWithData:data] : nil;
        NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        return [png writeToFile:text_of(out, out_len) atomically:YES] ? 1 : 0;
    }
}

int32_t oc_sys_pasteboard_has_file(void) {
    @autoreleasepool {
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        // The Finder puts the icon of a copied file beside its path, thus the file decides.
        NSURL *file = copied_file(pb);
        if (file) return is_application(file.path) || image_kind(file.path) != IMAGE_NONE;
        return [pb availableTypeFromArray:@[ NSPasteboardTypePNG, NSPasteboardTypeTIFF ]] != nil;
    }
}

// --- The Dock icon and the front application -------------------------------------

// Shows or hides the Dock icon. `keep_front` is for a change while the window is in front: macOS
// then moves the application to the back, and it shows the menu bar of the application only after
// a different application was active.
void oc_sys_set_dock_icon(int32_t visible, int32_t keep_front) {
    @autoreleasepool {
        BOOL again = keep_front && NSApp.active;
        if (again && visible) {
            NSRunningApplication *dock =
                [NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.apple.dock"].firstObject;
            [dock activateWithOptions:0];
        }
        [NSApp setActivationPolicy:visible ? NSApplicationActivationPolicyRegular : NSApplicationActivationPolicyAccessory];
        if (!again) return;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 150 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            [NSApp activateIgnoringOtherApps:YES];
        });
    }
}

// Gives the focus to the application that was in front before.
void oc_sys_leave_front(void) {
    [NSApp hide:nil];
}

// --- Applications and the Finder -------------------------------------------------

int64_t oc_sys_application_copies(const uint8_t *bundle, size_t bundle_len, uint8_t *buf, size_t cap) {
    @autoreleasepool {
        NSArray<NSURL *> *urls = [NSWorkspace.sharedWorkspace
            URLsForApplicationsWithBundleIdentifier:text_of(bundle, bundle_len)];
        NSMutableArray<NSString *> *paths = [NSMutableArray array];
        for (NSURL *u in urls) [paths addObject:u.path];
        return write_text([paths componentsJoinedByString:@"\n"], buf, cap);
    }
}

// "<name>\t<bundle identifier>" of the application at `path`.
int64_t oc_sys_application_info(const uint8_t *path, size_t path_len, uint8_t *buf, size_t cap) {
    @autoreleasepool {
        NSString *p = text_of(path, path_len);
        NSBundle *b = [NSBundle bundleWithPath:p];
        if (!b || !is_application(p)) return 0;
        NSString *name = nil;
        for (NSString *key in @[ @"CFBundleDisplayName", @"CFBundleName" ]) {
            NSString *value = b.infoDictionary[key];
            if (name.length == 0 && [value isKindOfClass:NSString.class]) name = value;
        }
        if (name.length == 0) name = p.lastPathComponent.stringByDeletingPathExtension;
        return write_text([NSString stringWithFormat:@"%@\t%@", name, b.bundleIdentifier ?: @""], buf, cap);
    }
}

// Writes the icon of the file at `path` as a PNG with `side` pixels.
// The icon that the Finder shows for a path, with premultiplied texels.
static NSBitmapImageRep *file_icon(NSString *path, uint32_t side) {
    NSImage *icon = [NSWorkspace.sharedWorkspace iconForFile:path];
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL
                                                                    pixelsWide:side
                                                                    pixelsHigh:side
                                                                 bitsPerSample:8
                                                               samplesPerPixel:4
                                                                      hasAlpha:YES
                                                                      isPlanar:NO
                                                                colorSpaceName:NSDeviceRGBColorSpace
                                                                   bytesPerRow:side * 4
                                                                  bitsPerPixel:32];
    NSGraphicsContext *ctx = [NSGraphicsContext graphicsContextWithBitmapImageRep:rep];
    if (!icon || !ctx) return nil;
    [NSGraphicsContext saveGraphicsState];
    NSGraphicsContext.currentContext = ctx;
    ctx.imageInterpolation = NSImageInterpolationHigh;
    [icon drawInRect:NSMakeRect(0, 0, side, side)];
    [NSGraphicsContext restoreGraphicsState];
    return rep;
}

int32_t oc_sys_file_icon_png(const uint8_t *path, size_t path_len, const uint8_t *out, size_t out_len, uint32_t side) {
    @autoreleasepool {
        NSBitmapImageRep *rep = file_icon(text_of(path, path_len), side);
        NSData *png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        return [png writeToFile:text_of(out, out_len) atomically:YES] ? 1 : 0;
    }
}

// Writes straight-alpha RGBA texels.
int32_t oc_sys_file_icon_rgba(const uint8_t *path, size_t path_len, uint32_t side, uint8_t *buf, size_t cap) {
    @autoreleasepool {
        size_t size = (size_t)side * side * 4;
        NSBitmapImageRep *rep = cap < size ? nil : file_icon(text_of(path, path_len), side);
        if (!rep) return 0;
        const uint8_t *src = rep.bitmapData;
        for (size_t i = 0; i < size; i += 4) {
            uint8_t a = src[i + 3];
            for (size_t c = 0; c < 3; c++) buf[i + c] = a ? (uint8_t)MIN(255, src[i + c] * 255 / a) : 0;
            buf[i + 3] = a;
        }
        return 1;
    }
}

int32_t oc_sys_show_in_finder(const uint8_t *path, size_t path_len) {
    @autoreleasepool {
        NSString *p = text_of(path, path_len);
        BOOL dir = NO;
        if (![NSFileManager.defaultManager fileExistsAtPath:p isDirectory:&dir]) return 0;
        NSURL *url = [NSURL fileURLWithPath:p];
        if (dir) return [NSWorkspace.sharedWorkspace openURL:url] ? 1 : 0;
        [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[ url ]];
        return 1;
    }
}

// "<version of macOS>\t<processor>", for example "27.2\tarm64".
int64_t oc_sys_system_version(uint8_t *buf, size_t cap) {
    @autoreleasepool {
        NSOperatingSystemVersion v = NSProcessInfo.processInfo.operatingSystemVersion;
        struct utsname u;
        const char *machine = uname(&u) == 0 ? u.machine : "unknown";
        NSString *patch = v.patchVersion > 0 ? [NSString stringWithFormat:@".%ld", (long)v.patchVersion] : @"";
        return write_text([NSString stringWithFormat:@"%ld.%ld%@\t%s", (long)v.majorVersion, (long)v.minorVersion,
                                                     patch, machine], buf, cap);
    }
}

// --- The log file ----------------------------------------------------------------

// Sends stderr to `path` if macOS gave the null device, as it does for a start from the Finder. A
// start from the Terminal keeps its output there. Returns 1 if the file is in use, or -1.
int32_t oc_sys_log_to_file(const uint8_t *path, size_t path_len, const uint8_t *old, size_t old_len, uint64_t max_size) {
    @autoreleasepool {
        struct stat err_st, null_st, log_st;
        if (fstat(STDERR_FILENO, &err_st) != 0 || stat("/dev/null", &null_st) != 0) return -1;
        if (!S_ISCHR(err_st.st_mode) || err_st.st_rdev != null_st.st_rdev) return 0;
        const char *p = text_of(path, path_len).fileSystemRepresentation;
        if (stat(p, &log_st) == 0 && (uint64_t)log_st.st_size > max_size &&
            rename(p, text_of(old, old_len).fileSystemRepresentation) != 0) return -1;
        int fd = open(p, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        if (fd < 0) return -1;
        int ok = dup2(fd, STDERR_FILENO);
        close(fd);
        return ok < 0 ? -1 : 1;
    }
}
