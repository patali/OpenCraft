// Minimal macOS native system shim for OpenCraft (`oc.sys`).
// Uses pure C + explicit typed `objc_msgSend` casts (arm64 ABI safe) + public macOS frameworks.

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <spawn.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <sys/mman.h>
#include <sys/file.h>
#include <mach-o/dyld.h>
#include <limits.h>
#include <fcntl.h>
#include <libproc.h>
#include <pthread.h>
#include <errno.h>
#include <dispatch/dispatch.h>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ApplicationServices/ApplicationServices.h>
#include <CoreAudio/CoreAudio.h>
#include <IOKit/pwr_mgt/IOPMLib.h>
#include <objc/runtime.h>
#include <objc/message.h>

extern char **environ;
extern void NSBeep(void);
extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

typedef unsigned long NSUInteger;
typedef long NSInteger;

// Error codes mapped to oc.actions.SysError. Each other code, for example of Core Audio or the exit
// code of `open`, goes to the user as it is.
#define OC_SYS_OK                0
#define OC_SYS_ERR_NOT_SUPPORTED -1001
#define OC_SYS_ERR_NO_VOLUME     -1002
#define OC_SYS_ERR_NO_INPUT_MUTE -1003
#define OC_SYS_ERR_NOT_RUNNING   -1004
#define OC_SYS_ERR_SLEEP_DENIED  -1005
#define OC_SYS_ERR_NO_EVENT      -1006
#define OC_SYS_ERR_NO_PATH       -1007
#define OC_SYS_ERR_NOT_A_FILE    -1008
#define OC_SYS_ERR_NO_FILE_URL   -1009
#define OC_SYS_ERR_NOT_SOUND     -1010
#define OC_SYS_ERR_NO_PLAY       -1011
// An `errno` is this value minus the number.
#define OC_SYS_ERRNO_BASE        -2000

// Modifier bitmask passed from Blood (matches active_modifiers order).
#define MOD_CTRL        (1u << 0)
#define MOD_RIGHT_CTRL  (1u << 1)
#define MOD_ALT         (1u << 2)
#define MOD_RIGHT_ALT   (1u << 3)
#define MOD_SHIFT       (1u << 4)
#define MOD_RIGHT_SHIFT (1u << 5)
#define MOD_CMD         (1u << 6)
#define MOD_RIGHT_CMD   (1u << 7)
#define MOD_FN          (1u << 8)

typedef struct {
    uint32_t bit;
    uint16_t keycode;
    uint64_t mask;
} oc_mod_spec_t;

static const oc_mod_spec_t OC_MODS[9] = {
    { MOD_CTRL,        0x3B, (1ULL << 18) | 0x01ULL },
    { MOD_RIGHT_CTRL,  0x3E, (1ULL << 18) | 0x2000ULL },
    { MOD_ALT,         0x3A, (1ULL << 19) | 0x20ULL },
    { MOD_RIGHT_ALT,   0x3D, (1ULL << 19) | 0x40ULL },
    { MOD_SHIFT,       0x38, (1ULL << 17) | 0x02ULL },
    { MOD_RIGHT_SHIFT, 0x3C, (1ULL << 17) | 0x04ULL },
    { MOD_CMD,         0x37, (1ULL << 20) | 0x08ULL },
    { MOD_RIGHT_CMD,   0x36, (1ULL << 20) | 0x10ULL },
    { MOD_FN,          0x3F, (1ULL << 23) },
};

static char *dup_cstr(const uint8_t *ptr, size_t len) {
    char *s = (char *)malloc(len + 1);
    if (!s) return NULL;
    if (len > 0 && ptr) memcpy(s, ptr, len);
    s[len] = '\0';
    return s;
}

static size_t cfstr_to_utf8_buf(CFStringRef s, char *out, size_t cap) {
    if (!s || cap == 0) {
        if (cap > 0) out[0] = '\0';
        return 0;
    }
    if (!CFStringGetCString(s, out, (CFIndex)cap, kCFStringEncodingUTF8)) {
        out[0] = '\0';
        return 0;
    }
    return strlen(out);
}

// Returns the process number, or an error below 0.
static pid_t start_cmd(const char *path, char *const argv[]) {
    pid_t pid = 0;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    int rc = posix_spawn(&pid, path, &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    return rc != 0 ? OC_SYS_ERRNO_BASE - rc : pid;
}

// Returns the exit code of `open`, or -1 if a signal stopped it.
static int32_t run_open(char *const argv[]) {
    pid_t pid = start_cmd("/usr/bin/open", argv);
    if (pid < 0) return pid;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return OC_SYS_ERRNO_BASE - errno;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

int64_t oc_sys_errno_text(int32_t number, uint8_t *buf, size_t cap) {
    int n = snprintf((char *)buf, cap, "%s (os error %d)", strerror(number), number);
    return n > 0 && (size_t)n < cap ? n : -1;
}

// --- Work that waits ---------------------------------------------------------

// The loop of the device must not wait for `open`, for the clipboard of a paste, or for the steps of
// a drag. Two serial queues keep the order of the actions: one for the input, and one for the
// applications, files, URLs and shell commands. A failure waits here until the loop asks for it.
enum { WORK_INPUT, WORK_MAC_FUNCTION, WORK_OPEN_APPLICATION, WORK_OPEN_FILE, WORK_OPEN_URL, WORK_QUIT };

typedef struct oc_failure {
    int32_t work, code;
    struct oc_failure *next;
} oc_failure_t;

static pthread_mutex_t g_failure_mu = PTHREAD_MUTEX_INITIALIZER;
static oc_failure_t *g_failures;

static void push_failure(int32_t work, int32_t code) {
    oc_failure_t *f = (oc_failure_t *)malloc(sizeof(*f));
    if (!f) return;
    *f = (oc_failure_t){ work, code, NULL };
    pthread_mutex_lock(&g_failure_mu);
    oc_failure_t **end = &g_failures;
    while (*end) end = &(*end)->next;
    *end = f;
    pthread_mutex_unlock(&g_failure_mu);
}

// Writes the work and the code of the oldest failure, and returns 1. Returns 0 for no failure.
int32_t oc_sys_next_failure(int32_t *out_pair) {
    pthread_mutex_lock(&g_failure_mu);
    oc_failure_t *f = g_failures;
    if (f) g_failures = f->next;
    pthread_mutex_unlock(&g_failure_mu);
    if (!f) return 0;
    out_pair[0] = f->work;
    out_pair[1] = f->code;
    free(f);
    return 1;
}

static dispatch_queue_t g_input_queue, g_open_queue;

static void make_queues(void *unused) {
    (void)unused;
    dispatch_queue_attr_t attr = dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0);
    g_input_queue = dispatch_queue_create("opencraft.input", attr);
    g_open_queue = dispatch_queue_create("opencraft.open", attr);
}

static dispatch_queue_t queue_of(int32_t work) {
    static dispatch_once_t once;
    dispatch_once_f(&once, NULL, make_queues);
    return work == WORK_INPUT || work == WORK_MAC_FUNCTION ? g_input_queue : g_open_queue;
}

static int32_t run_later(int32_t work, int32_t (^job)(void)) {
    dispatch_async(queue_of(work), ^{
        int32_t rc = job();
        if (rc != OC_SYS_OK) push_failure(work, rc);
    });
    return OC_SYS_OK;
}

// Wait for the keys and mouse events that did not go out yet.
void oc_sys_finish_input(void) {
    dispatch_sync(queue_of(WORK_INPUT), ^{});
}

static int str_eq_ci(const char *a, const char *b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

// --- WallClock ---------------------------------------------------------------

void oc_sys_local_time(int32_t *out7) {
    if (!out7) return;
    // `localtime_r` alone keeps the time zone from before a change of it.
    tzset();
    time_t now = time(NULL);
    struct tm tm_buf;
    localtime_r(&now, &tm_buf);
    out7[0] = tm_buf.tm_year + 1900;
    out7[1] = tm_buf.tm_mon + 1;
    out7[2] = tm_buf.tm_mday;
    out7[3] = tm_buf.tm_wday;
    out7[4] = tm_buf.tm_hour;
    out7[5] = tm_buf.tm_min;
    out7[6] = tm_buf.tm_sec;
}

// --- Accessibility -----------------------------------------------------------

int32_t oc_sys_can_send_keys(void) {
    return AXIsProcessTrusted() ? 1 : 0;
}

void oc_sys_ask_to_send_keys(void) {
    CFStringRef keys[1] = { CFSTR("AXTrustedCheckOptionPrompt") };
    CFTypeRef vals[1] = { kCFBooleanTrue };
    CFDictionaryRef opts = CFDictionaryCreate(
        kCFAllocatorDefault, (const void **)keys, (const void **)vals, 1,
        &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
    );
    if (opts) {
        AXIsProcessTrustedWithOptions(opts);
        CFRelease(opts);
    }
}

// --- Hotkeys (CGEvent) -------------------------------------------------------

enum { EDGE_DOWN = 1, EDGE_UP = 2 };
#define MAX_HOTKEY_EVENTS 20

// Collects one key event. An allocation failure must stop the work before the first event goes out,
// so that no modifier or button stays down.
static bool add_key_event(CGEventRef *events, size_t *n, CGEventSourceRef src, uint16_t code, bool down, bool modifier, uint64_t flags) {
    CGEventRef ev = CGEventCreateKeyboardEvent(src, code, down);
    if (!ev) return false;
    if (modifier) CGEventSetType(ev, kCGEventFlagsChanged);
    CGEventSetFlags(ev, (CGEventFlags)flags);
    events[(*n)++] = ev;
    return true;
}

static void release_events(CGEventRef *events, size_t n) {
    for (size_t i = 0; i < n; i++) CFRelease(events[i]);
}

static int32_t post_events(CGEventRef *events, size_t n) {
    for (size_t i = 0; i < n; i++) CGEventPost(kCGHIDEventTap, events[i]);
    release_events(events, n);
    return OC_SYS_OK;
}

static int32_t hotkey_events(uint32_t mod_mask, int32_t keycode, int edges, CGEventRef *events, size_t *n) {
    *n = 0;
    if (mod_mask == 0 && keycode < 0) return OC_SYS_ERR_NOT_SUPPORTED;
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) return OC_SYS_ERR_NO_EVENT;
    bool ok = true;
    uint32_t sided = MOD_RIGHT_CTRL | MOD_RIGHT_ALT | MOD_RIGHT_SHIFT | MOD_RIGHT_CMD | MOD_FN;
    if (edges == (EDGE_DOWN | EDGE_UP) && keycode >= 0 && !(mod_mask & sided)) {
        // Applications know the usual chord from the flags of the key. No modifier key moves.
        uint64_t flags = (mod_mask & MOD_CTRL ? kCGEventFlagMaskControl : 0) | (mod_mask & MOD_ALT ? kCGEventFlagMaskAlternate : 0)
            | (mod_mask & MOD_SHIFT ? kCGEventFlagMaskShift : 0) | (mod_mask & MOD_CMD ? kCGEventFlagMaskCommand : 0);
        ok = add_key_event(events, n, src, (uint16_t)keycode, true, false, flags)
            && add_key_event(events, n, src, (uint16_t)keycode, false, false, flags);
        edges = 0;
    }
    uint64_t flags = 0;
    if (edges & EDGE_DOWN) {
        for (size_t i = 0; ok && i < 9; i++) {
            if (!(mod_mask & OC_MODS[i].bit)) continue;
            flags |= OC_MODS[i].mask;
            ok = add_key_event(events, n, src, OC_MODS[i].keycode, true, true, flags);
        }
        if (ok && keycode >= 0) ok = add_key_event(events, n, src, (uint16_t)keycode, true, false, flags);
    }
    if (edges & EDGE_UP) {
        flags = 0;
        for (size_t i = 0; i < 9; i++) {
            if (mod_mask & OC_MODS[i].bit) flags |= OC_MODS[i].mask;
        }
        if (ok && keycode >= 0) ok = add_key_event(events, n, src, (uint16_t)keycode, false, false, flags);
        for (size_t i = 9; ok && i > 0; i--) {
            if (!(mod_mask & OC_MODS[i - 1].bit)) continue;
            // Both sides of a modifier share the bit of the modifier.
            flags = 0;
            for (size_t j = 0; j + 1 < i; j++) {
                if (mod_mask & OC_MODS[j].bit) flags |= OC_MODS[j].mask;
            }
            ok = add_key_event(events, n, src, OC_MODS[i - 1].keycode, false, true, flags);
        }
    }
    CFRelease(src);
    if (ok) return OC_SYS_OK;
    release_events(events, *n);
    *n = 0;
    return OC_SYS_ERR_NO_EVENT;
}

static int32_t post_hotkey(uint32_t mod_mask, int32_t keycode, int edges) {
    CGEventRef events[MAX_HOTKEY_EVENTS];
    size_t n = 0;
    int32_t rc = hotkey_events(mod_mask, keycode, edges, events, &n);
    return rc == OC_SYS_OK ? post_events(events, n) : rc;
}

int32_t oc_sys_hotkey(uint32_t mod_mask, int32_t keycode, int32_t edges) {
    if (mod_mask == 0 && keycode < 0) return OC_SYS_ERR_NOT_SUPPORTED;
    return run_later(WORK_INPUT, ^{ return post_hotkey(mod_mask, keycode, edges); });
}

static int64_t outline_events(CGEventRef *events, size_t n, uint8_t *buf, size_t cap) {
    size_t pos = 0;
    for (size_t i = 0; i < n; i++) {
        CGEventType type = CGEventGetType(events[i]);
        bool is_key = type == kCGEventKeyDown || type == kCGEventKeyUp || type == kCGEventFlagsChanged;
        CGPoint at = CGEventGetLocation(events[i]);
        long long a = is_key ? CGEventGetIntegerValueField(events[i], kCGKeyboardEventKeycode)
            : type == kCGEventScrollWheel ? CGEventGetIntegerValueField(events[i], kCGScrollWheelEventDeltaAxis1) : (long long)at.x;
        long long b = is_key ? 0
            : type == kCGEventScrollWheel ? CGEventGetIntegerValueField(events[i], kCGScrollWheelEventDeltaAxis2) : (long long)at.y;
        int len = snprintf((char *)buf + pos, cap - pos, "%d %lld %lld %llx\n", (int)type, a, b, (unsigned long long)CGEventGetFlags(events[i]));
        if (len < 0 || (size_t)len >= cap - pos) break;
        pos += (size_t)len;
    }
    release_events(events, n);
    return (int64_t)pos;
}

// The events of a hotkey as text, one "type key 0 flags" for each line. Nothing goes out.
int64_t oc_sys_hotkey_outline(uint32_t mod_mask, int32_t keycode, int32_t edges, uint8_t *buf, size_t cap) {
    CGEventRef events[MAX_HOTKEY_EVENTS];
    size_t n = 0;
    int32_t rc = hotkey_events(mod_mask, keycode, edges, events, &n);
    return rc == OC_SYS_OK ? outline_events(events, n, buf, cap) : rc;
}

// --- Text (CGEvent UTF-16 & NSPasteboard) ------------------------------------

static int32_t type_text(const uint8_t *utf8, size_t len) {
    CFStringRef s = CFStringCreateWithBytes(
        kCFAllocatorDefault, utf8, (CFIndex)len, kCFStringEncodingUTF8, false
    );
    if (!s) return OC_SYS_ERR_NO_EVENT;
    CFIndex total = CFStringGetLength(s);
    UniChar *units = (UniChar *)malloc((size_t)(total > 0 ? total : 1) * sizeof(UniChar));
    if (!units) {
        CFRelease(s);
        return OC_SYS_ERR_NO_EVENT;
    }
    CFStringGetCharacters(s, CFRangeMake(0, total), units);
    CFRelease(s);

    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) {
        free(units);
        return OC_SYS_ERR_NO_EVENT;
    }
    int32_t rc = OC_SYS_OK;
    CFIndex start = 0;
    while (rc == OC_SYS_OK && start < total) {
        CFIndex end = start + 20;
        if (end > total) end = total;
        if (end < total && units[end] >= 0xDC00 && units[end] < 0xE000) end--;
        UniCharCount count = (UniCharCount)(end - start);
        for (int down = 1; down >= 0; down--) {
            CGEventRef ev = CGEventCreateKeyboardEvent(src, 0, down ? true : false);
            if (!ev) {
                rc = OC_SYS_ERR_NO_EVENT;
                break;
            }
            // The text must not get the modifier keys that the user holds.
            CGEventSetFlags(ev, 0);
            CGEventKeyboardSetUnicodeString(ev, count, units + start);
            CGEventPost(kCGHIDEventTap, ev);
            CFRelease(ev);
        }
        start = end;
    }
    CFRelease(src);
    free(units);
    return rc;
}

static int32_t paste_text(const uint8_t *utf8, size_t len) {
    void *pool = objc_autoreleasePoolPush();

    typedef id (*msg0_t)(id, SEL);
    typedef id (*msg1_id_t)(id, SEL, id);
    typedef NSUInteger (*msg0_u_t)(id, SEL);
    typedef NSInteger (*msg0_i_t)(id, SEL);
    typedef id (*msg1_u_t)(id, SEL, NSUInteger);
    typedef id (*msg1_i_t)(id, SEL, NSInteger);
    typedef BOOL (*msg2_id_b_t)(id, SEL, id, id);
    typedef BOOL (*msg1_id_b_t)(id, SEL, id);
    typedef void (*msg1_id_v_t)(id, SEL, id);

    Class cls_pb = objc_getClass("NSPasteboard");
    Class cls_arr = objc_getClass("NSMutableArray");
    Class cls_item = objc_getClass("NSPasteboardItem");
    id board = ((msg0_t)objc_msgSend)((id)cls_pb, sel_registerName("generalPasteboard"));
    id saved = ((msg0_t)objc_msgSend)(((msg0_t)objc_msgSend)((id)cls_arr, sel_registerName("alloc")), sel_registerName("init"));
    id items = ((msg0_t)objc_msgSend)(board, sel_registerName("pasteboardItems"));
    NSUInteger item_count = items ? ((msg0_u_t)objc_msgSend)(items, sel_registerName("count")) : 0;

    BOOL ok = YES;
    for (NSUInteger i = 0; ok && i < item_count; i++) {
        id item = ((msg1_u_t)objc_msgSend)(items, sel_registerName("objectAtIndex:"), i);
        id copy = ((msg0_t)objc_msgSend)(((msg0_t)objc_msgSend)((id)cls_item, sel_registerName("alloc")), sel_registerName("init"));
        id types = ((msg0_t)objc_msgSend)(item, sel_registerName("types"));
        NSUInteger tcount = types ? ((msg0_u_t)objc_msgSend)(types, sel_registerName("count")) : 0;
        for (NSUInteger j = 0; ok && j < tcount; j++) {
            id kind = ((msg1_u_t)objc_msgSend)(types, sel_registerName("objectAtIndex:"), j);
            id data = ((msg1_id_t)objc_msgSend)(item, sel_registerName("dataForType:"), kind);
            // The owner of the clipboard can give a format later, or not at all.
            if (data) {
                ok = ((msg2_id_b_t)objc_msgSend)(copy, sel_registerName("setData:forType:"), data, kind);
            }
        }
        ((msg1_id_v_t)objc_msgSend)(saved, sel_registerName("addObject:"), copy);
        ((void (*)(id, SEL))objc_msgSend)(copy, sel_registerName("release"));
    }

    if (!ok) {
        ((void (*)(id, SEL))objc_msgSend)(saved, sel_registerName("release"));
        objc_autoreleasePoolPop(pool);
        return OC_SYS_ERR_NO_EVENT;
    }
    CFStringRef val = CFStringCreateWithBytes(
        kCFAllocatorDefault, utf8 ? utf8 : (const uint8_t *)"", (CFIndex)len, kCFStringEncodingUTF8, false
    );
    CFStringRef type = CFSTR("public.utf8-plain-text");
    ((msg0_i_t)objc_msgSend)(board, sel_registerName("clearContents"));
    ok = val ? ((msg2_id_b_t)objc_msgSend)(board, sel_registerName("setString:forType:"), (id)val, (id)type) : NO;
    if (val) CFRelease(val);
    NSInteger written = ((msg0_i_t)objc_msgSend)(board, sel_registerName("changeCount"));

    int32_t rc = ok ? post_hotkey(MOD_CMD, 9 /* 'v' */, EDGE_DOWN | EDGE_UP) : OC_SYS_ERR_NO_EVENT;
    // The target reads the clipboard after it gets the key.
    usleep(300000);
    NSInteger current = ((msg0_i_t)objc_msgSend)(board, sel_registerName("changeCount"));
    if (current == written) {
        ((msg0_i_t)objc_msgSend)(board, sel_registerName("clearContents"));
        if (item_count > 0 && !((msg1_id_b_t)objc_msgSend)(board, sel_registerName("writeObjects:"), saved)) {
            rc = OC_SYS_ERR_NO_EVENT;
        }
    }
    ((void (*)(id, SEL))objc_msgSend)(saved, sel_registerName("release"));
    objc_autoreleasePoolPop(pool);
    return rc;
}

// Type or paste the text, and then push Return if the text went out.
int32_t oc_sys_send_text(const uint8_t *utf8, size_t len, int32_t paste, int32_t return_after) {
    char *text = dup_cstr(utf8, len);
    if (!text) return OC_SYS_ERR_NO_EVENT;
    return run_later(WORK_INPUT, ^{
        int32_t rc = paste ? paste_text((const uint8_t *)text, len) : type_text((const uint8_t *)text, len);
        free(text);
        return rc == OC_SYS_OK && return_after ? post_hotkey(0, 36 /* return */, EDGE_DOWN | EDGE_UP) : rc;
    });
}

// --- Media keys --------------------------------------------------------------

static int32_t post_media_key(int32_t nx_key_type) {
    void *pool = objc_autoreleasePoolPush();
    Class cls_ev = objc_getClass("NSEvent");
    if (!cls_ev) {
        objc_autoreleasePoolPop(pool);
        return OC_SYS_ERR_NOT_SUPPORTED;
    }
    typedef id (*mk_fn_t)(id, SEL, NSUInteger, CGPoint, NSUInteger, double, NSInteger, id, short, NSInteger, NSInteger);
    mk_fn_t make_ev = (mk_fn_t)objc_msgSend;
    SEL sel_make = sel_registerName("otherEventWithType:location:modifierFlags:timestamp:windowNumber:context:subtype:data1:data2:");
    SEL sel_cg = sel_registerName("CGEvent");
    int32_t rc = OC_SYS_OK;

    NSInteger states[2] = { 0xA, 0xB };
    for (int i = 0; i < 2; i++) {
        NSInteger st = states[i];
        NSUInteger flags = (NSUInteger)(st << 8);
        NSInteger data1 = ((NSInteger)nx_key_type << 16) | (st << 8);
        id ev = make_ev((id)cls_ev, sel_make, 14, CGPointMake(0, 0), flags, 0.0, 0, NULL, 8, data1, -1);
        if (!ev) {
            rc = OC_SYS_ERR_NO_EVENT;
            break;
        }
        CGEventRef cg = ((CGEventRef (*)(id, SEL))objc_msgSend)(ev, sel_cg);
        if (!cg) {
            rc = OC_SYS_ERR_NO_EVENT;
            break;
        }
        CGEventPost(kCGHIDEventTap, cg);
    }
    objc_autoreleasePoolPop(pool);
    return rc;
}

int32_t oc_sys_media_key(int32_t nx_key_type) {
    return run_later(WORK_INPUT, ^{ return post_media_key(nx_key_type); });
}

// --- Mouse (CGEvent) ---------------------------------------------------------

static void mouse_btn_spec(int32_t btn, CGMouseButton *mb, CGEventType *down, CGEventType *up, CGEventType *drag) {
    if (btn == 1) {
        *mb = kCGMouseButtonRight;
        *down = kCGEventRightMouseDown;
        *up = kCGEventRightMouseUp;
        *drag = kCGEventRightMouseDragged;
    } else if (btn == 2) {
        *mb = kCGMouseButtonCenter;
        *down = kCGEventOtherMouseDown;
        *up = kCGEventOtherMouseUp;
        *drag = kCGEventOtherMouseDragged;
    } else {
        *mb = kCGMouseButtonLeft;
        *down = kCGEventLeftMouseDown;
        *up = kCGEventLeftMouseUp;
        *drag = kCGEventLeftMouseDragged;
    }
}

// Works of `oc_sys_mouse`, in the order of `mouse_event` in sys.blood.
enum { MOUSE_CLICK, MOUSE_MOVE, MOUSE_MOVE_BY, MOUSE_SCROLL, MOUSE_DRAG };
#define DRAG_STEPS 12
#define MAX_MOUSE_EVENTS (DRAG_STEPS + 2)

static bool add_mouse_event(CGEventRef *events, size_t *n, CGEventSourceRef src, CGEventType type, CGPoint at, CGMouseButton button) {
    CGEventRef ev = CGEventCreateMouseEvent(src, type, at, button);
    if (!ev) return false;
    // The event must not get the modifier keys that the user holds.
    CGEventSetFlags(ev, 0);
    events[(*n)++] = ev;
    return true;
}

static int32_t mouse_events(int32_t work, int32_t button, int32_t x, int32_t y, CGPoint here, CGEventRef *events, size_t *n) {
    *n = 0;
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) return OC_SYS_ERR_NO_EVENT;
    CGMouseButton mb;
    CGEventType down, up, drag;
    mouse_btn_spec(button, &mb, &down, &up, &drag);
    CGPoint target = CGPointMake((CGFloat)x, (CGFloat)y);
    bool ok = true;
    if (work == MOUSE_CLICK) {
        for (int32_t c = 1; ok && c <= x; c++) {
            ok = add_mouse_event(events, n, src, down, here, mb) && add_mouse_event(events, n, src, up, here, mb);
            for (size_t i = *n; ok && i > *n - 2; i--) CGEventSetIntegerValueField(events[i - 1], kCGMouseEventClickState, c);
        }
    } else if (work == MOUSE_MOVE || work == MOUSE_MOVE_BY) {
        if (work == MOUSE_MOVE_BY) target = CGPointMake(target.x + here.x, target.y + here.y);
        ok = add_mouse_event(events, n, src, kCGEventMouseMoved, target, kCGMouseButtonLeft);
    } else if (work == MOUSE_SCROLL) {
        CGEventRef ev = CGEventCreateScrollWheelEvent(src, kCGScrollEventUnitLine, 2, y, x);
        ok = ev != NULL;
        if (ok) {
            CGEventSetFlags(ev, 0);
            events[(*n)++] = ev;
        }
    } else {
        ok = add_mouse_event(events, n, src, down, here, mb);
        for (int step = 1; ok && step <= DRAG_STEPS; step++) {
            double f = (double)step / DRAG_STEPS;
            CGPoint at = CGPointMake(here.x + (target.x - here.x) * f, here.y + (target.y - here.y) * f);
            ok = add_mouse_event(events, n, src, drag, at, mb);
        }
        if (ok) ok = add_mouse_event(events, n, src, up, target, mb);
    }
    CFRelease(src);
    if (ok) return OC_SYS_OK;
    release_events(events, *n);
    *n = 0;
    return OC_SYS_ERR_NO_EVENT;
}

static int32_t post_mouse(int32_t work, int32_t button, int32_t x, int32_t y) {
    CGEventRef now = CGEventCreate(NULL);
    if (!now) return OC_SYS_ERR_NO_EVENT;
    CGPoint here = CGEventGetLocation(now);
    CFRelease(now);
    CGEventRef events[MAX_MOUSE_EVENTS];
    size_t n = 0;
    int32_t rc = mouse_events(work, button, x, y, here, events, &n);
    if (rc != OC_SYS_OK) return rc;
    if (work != MOUSE_DRAG) return post_events(events, n);
    // A short path lets an application see a drag, not a jump.
    for (size_t i = 0; i < n; i++) {
        if (i > 0 && i + 1 < n) usleep(8000);
        CGEventPost(kCGHIDEventTap, events[i]);
    }
    release_events(events, n);
    return OC_SYS_OK;
}

// `x` is the number of clicks for a click, and `x` and `y` are the lines for a scroll.
int32_t oc_sys_mouse(int32_t work, int32_t button, int32_t x, int32_t y) {
    if (work == MOUSE_CLICK && (x < 1 || x > 2)) return OC_SYS_ERR_NOT_SUPPORTED;
    return run_later(WORK_INPUT, ^{ return post_mouse(work, button, x, y); });
}

// The events of a mouse operation at the point 20, 30 as text, one "type x y flags" for each line.
// Nothing goes out.
int64_t oc_sys_mouse_outline(int32_t work, int32_t button, int32_t x, int32_t y, uint8_t *buf, size_t cap) {
    CGEventRef events[MAX_MOUSE_EVENTS];
    size_t n = 0;
    int32_t rc = mouse_events(work, button, x, y, CGPointMake(20, 30), events, &n);
    return rc == OC_SYS_OK ? outline_events(events, n, buf, cap) : rc;
}

// --- Mac system functions ----------------------------------------------------

static int32_t do_mac_function(int32_t fn_id) {
    switch (fn_id) {
        case 0: { // MissionControl
            char *argv[] = { "/usr/bin/open", "-b", "com.apple.exposelauncher", NULL };
            return run_open(argv);
        }
        case 1: return post_hotkey(MOD_SHIFT | MOD_FN, 0 /* a */, EDGE_DOWN | EDGE_UP);
        case 2: return post_hotkey(MOD_SHIFT | MOD_CMD, 23 /* 5 */, EDGE_DOWN | EDGE_UP);
        case 3: { // ScreenSaver
            char *argv[] = { "/usr/bin/open", "-b", "com.apple.ScreenSaver.Engine", NULL };
            return run_open(argv);
        }
        case 4: { // Sleep
            io_connect_t conn = IOPMFindPowerManagement(MACH_PORT_NULL);
            if (conn == 0) return OC_SYS_ERR_NOT_SUPPORTED;
            IOReturn r = IOPMSleepSystem(conn);
            IOServiceClose(conn);
            if (r == 0) return OC_SYS_OK;
            if ((uint32_t)r == 0xE00002E2u) return OC_SYS_ERR_SLEEP_DENIED;
            return (int32_t)r;
        }
        case 5: return post_hotkey(MOD_CTRL | MOD_CMD, 12 /* q */, EDGE_DOWN | EDGE_UP);
        case 6: return post_hotkey(MOD_FN, 103 /* f11 */, EDGE_DOWN | EDGE_UP);
        default: return OC_SYS_ERR_NOT_SUPPORTED;
    }
}

int32_t oc_sys_mac_function(int32_t fn_id) {
    return run_later(WORK_MAC_FUNCTION, ^{ return do_mac_function(fn_id); });
}

// --- CoreAudio Volume, Mic, and Output Devices -------------------------------

static AudioDeviceID get_default_audio_device(AudioObjectPropertySelector sel, int32_t *status) {
    AudioObjectPropertyAddress addr = { sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioDeviceID dev = 0;
    UInt32 sz = sizeof(dev);
    *status = AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, NULL, &sz, &dev);
    return *status == noErr ? dev : 0;
}

static int device_has_output_streams(AudioDeviceID dev) {
    AudioObjectPropertyAddress addr = {
        kAudioDevicePropertyStreamConfiguration,
        kAudioDevicePropertyScopeOutput,
        kAudioObjectPropertyElementMain,
    };
    UInt32 sz = 0;
    if (AudioObjectGetPropertyDataSize(dev, &addr, 0, NULL, &sz) != noErr || sz == 0) return 0;
    AudioBufferList *bl = (AudioBufferList *)malloc(sz);
    if (!bl) return 0;
    int has = 0;
    if (AudioObjectGetPropertyData(dev, &addr, 0, NULL, &sz, bl) == noErr) {
        for (UInt32 i = 0; i < bl->mNumberBuffers; i++) {
            if (bl->mBuffers[i].mNumberChannels > 0) { has = 1; break; }
        }
    }
    free(bl);
    return has;
}

static size_t audio_dev_str_prop(AudioDeviceID dev, AudioObjectPropertySelector sel, char *buf, size_t cap) {
    AudioObjectPropertyAddress addr = { sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    CFStringRef s = NULL;
    UInt32 sz = sizeof(s);
    if (AudioObjectGetPropertyData(dev, &addr, 0, NULL, &sz, &s) != noErr || !s) {
        if (cap > 0) buf[0] = '\0';
        return 0;
    }
    size_t n = cfstr_to_utf8_buf(s, buf, cap);
    CFRelease(s);
    return n;
}

int32_t oc_sys_volume_get(int32_t *out_pair) {
    int32_t status;
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultOutputDevice, &status);
    if (dev == 0) return OC_SYS_ERR_NO_VOLUME;
    AudioObjectPropertyAddress vol_addr = { 'vmvc', kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain };
    if (!AudioObjectHasProperty(dev, &vol_addr)) return OC_SYS_ERR_NO_VOLUME;
    Float32 vol = 0.0f;
    UInt32 sz = sizeof(vol);
    if (AudioObjectGetPropertyData(dev, &vol_addr, 0, NULL, &sz, &vol) != noErr) return OC_SYS_ERR_NO_VOLUME;
    int32_t lvl = (int32_t)(vol * 100.0f + 0.5f);
    if (lvl < 0) lvl = 0;
    if (lvl > 100) lvl = 100;
    UInt32 muted = 0;
    AudioObjectPropertyAddress mute_addr = { 'mute', kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain };
    if (AudioObjectHasProperty(dev, &mute_addr)) {
        sz = sizeof(muted);
        AudioObjectGetPropertyData(dev, &mute_addr, 0, NULL, &sz, &muted);
    }
    out_pair[0] = lvl;
    out_pair[1] = muted ? 1 : 0;
    return OC_SYS_OK;
}

int32_t oc_sys_volume_set(uint8_t level) {
    int32_t status;
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultOutputDevice, &status);
    if (dev == 0) return OC_SYS_ERR_NO_VOLUME;
    Float32 v = (Float32)(level > 100 ? 100 : level) / 100.0f;
    AudioObjectPropertyAddress vol_addr = { 'vmvc', kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain };
    if (!AudioObjectHasProperty(dev, &vol_addr)) return OC_SYS_ERR_NO_VOLUME;
    return AudioObjectSetPropertyData(dev, &vol_addr, 0, NULL, sizeof(v), &v) == noErr ? OC_SYS_OK : OC_SYS_ERR_NO_VOLUME;
}

int32_t oc_sys_volume_set_muted(int32_t muted) {
    int32_t status;
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultOutputDevice, &status);
    if (dev == 0) return OC_SYS_ERR_NO_VOLUME;
    UInt32 m = muted ? 1u : 0u;
    AudioObjectPropertyAddress mute_addr = { 'mute', kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain };
    return AudioObjectSetPropertyData(dev, &mute_addr, 0, NULL, sizeof(m), &m);
}

static int has_writable_input_mute(AudioDeviceID dev, AudioObjectPropertyAddress *addr) {
    Boolean settable = false;
    return AudioObjectHasProperty(dev, addr) && AudioObjectIsPropertySettable(dev, addr, &settable) == noErr && settable;
}

// Writes 1 or 0, or -1 for an input with no writable mute.
int32_t oc_sys_mic_muted_get(int32_t *out_state) {
    int32_t status;
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultInputDevice, &status);
    if (status != noErr) return status;
    AudioObjectPropertyAddress addr = { 'mute', kAudioDevicePropertyScopeInput, kAudioObjectPropertyElementMain };
    if (dev == 0 || !has_writable_input_mute(dev, &addr)) {
        *out_state = -1;
        return OC_SYS_OK;
    }
    UInt32 m = 0;
    UInt32 sz = sizeof(m);
    status = AudioObjectGetPropertyData(dev, &addr, 0, NULL, &sz, &m);
    *out_state = m ? 1 : 0;
    return status;
}

int32_t oc_sys_mic_muted_set(int32_t muted) {
    int32_t status;
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultInputDevice, &status);
    if (status != noErr) return status;
    AudioObjectPropertyAddress addr = { 'mute', kAudioDevicePropertyScopeInput, kAudioObjectPropertyElementMain };
    if (dev == 0 || !has_writable_input_mute(dev, &addr)) return OC_SYS_ERR_NO_INPUT_MUTE;
    UInt32 m = muted ? 1u : 0u;
    return AudioObjectSetPropertyData(dev, &addr, 0, NULL, sizeof(m), &m);
}

// The caller frees the list. NULL gives the status of Core Audio.
static AudioDeviceID *audio_devices(size_t *count, int32_t *status) {
    AudioObjectPropertyAddress addr = {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain,
    };
    UInt32 sz = 0;
    *status = AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, NULL, &sz);
    if (*status != noErr) return NULL;
    AudioDeviceID *devs = (AudioDeviceID *)malloc(sz ? sz : 1);
    if (!devs) {
        *status = OC_SYS_ERRNO_BASE - ENOMEM;
        return NULL;
    }
    if (sz) *status = AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, NULL, &sz, devs);
    if (*status != noErr) {
        free(devs);
        return NULL;
    }
    *count = sz / sizeof(AudioDeviceID);
    return devs;
}

int64_t oc_sys_output_devices_tsv(uint8_t *buf, size_t cap, int32_t *status) {
    size_t count = 0;
    AudioDeviceID *devs = audio_devices(&count, status);
    if (!devs) return -1;
    size_t pos = 0;
    char uid[512];
    char name[512];
    for (size_t i = 0; i < count; i++) {
        if (!device_has_output_streams(devs[i])) continue;
        size_t ul = audio_dev_str_prop(devs[i], kAudioDevicePropertyDeviceUID, uid, sizeof(uid));
        size_t nl = audio_dev_str_prop(devs[i], kAudioObjectPropertyName, name, sizeof(name));
        if (ul == 0) continue;
        if (nl == 0) { memcpy(name, uid, ul + 1); nl = ul; }
        if (pos + ul + 1 + nl + 1 <= cap) {
            memcpy(buf + pos, uid, ul); pos += ul;
            buf[pos++] = '\t';
            memcpy(buf + pos, name, nl); pos += nl;
            buf[pos++] = '\n';
        }
    }
    free(devs);
    return (int64_t)pos;
}

int64_t oc_sys_default_output_tsv(uint8_t *buf, size_t cap, int32_t *status) {
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultOutputDevice, status);
    if (dev == 0) {
        *status = OC_SYS_ERR_NO_VOLUME;
        return -1;
    }
    *status = -1;
    char uid[512];
    char name[512];
    size_t ul = audio_dev_str_prop(dev, kAudioDevicePropertyDeviceUID, uid, sizeof(uid));
    size_t nl = audio_dev_str_prop(dev, kAudioObjectPropertyName, name, sizeof(name));
    if (ul == 0) return -1;
    if (nl == 0) { memcpy(name, uid, ul + 1); nl = ul; }
    if (ul + 1 + nl > cap) return -1;
    memcpy(buf, uid, ul);
    buf[ul] = '\t';
    memcpy(buf + ul + 1, name, nl);
    return (int64_t)(ul + 1 + nl);
}

int32_t oc_sys_set_output(const uint8_t *uid_ptr, size_t uid_len) {
    char *want = dup_cstr(uid_ptr, uid_len);
    if (!want) return OC_SYS_ERRNO_BASE - ENOMEM;
    size_t count = 0;
    int32_t rc;
    AudioDeviceID *devs = audio_devices(&count, &rc);
    if (!devs) {
        free(want);
        return rc;
    }
    rc = OC_SYS_ERR_NOT_SUPPORTED;
    for (size_t i = 0; i < count; i++) {
        char uid[512];
        audio_dev_str_prop(devs[i], kAudioDevicePropertyDeviceUID, uid, sizeof(uid));
        if (strcmp(uid, want) != 0 || !device_has_output_streams(devs[i])) continue;
        AudioObjectPropertyAddress def_addr = {
            kAudioHardwarePropertyDefaultOutputDevice,
            kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMain,
        };
        rc = AudioObjectSetPropertyData(kAudioObjectSystemObject, &def_addr, 0, NULL, sizeof(devs[i]), &devs[i]);
        break;
    }
    free(devs);
    free(want);
    return rc;
}

// --- Sound playback (AVAudioPlayer) & bell -----------------------------------

static pthread_mutex_t g_sound_mu = PTHREAD_MUTEX_INITIALIZER;
static id g_players[16];
static size_t g_player_count = 0;

int32_t oc_sys_play_bell(void) {
    NSBeep();
    return OC_SYS_OK;
}

// For OC_SYS_ERR_NOT_SOUND, `read_code` gets the code of AVFoundation.
int32_t oc_sys_play_sound(const uint8_t *file_ptr, size_t file_len, uint8_t volume, const uint8_t *dev_ptr, size_t dev_len, int32_t *read_code) {
    char *path = dup_cstr(file_ptr, file_len);
    if (!path) return OC_SYS_ERRNO_BASE - ENOMEM;
    struct stat st;
    if (stat(path, &st) != 0) {
        int32_t rc = OC_SYS_ERRNO_BASE - errno;
        free(path);
        return rc;
    }
    if (!S_ISREG(st.st_mode)) {
        free(path);
        return OC_SYS_ERR_NOT_A_FILE;
    }
    void *pool = objc_autoreleasePoolPush();
    Class cls_url = objc_getClass("NSURL");
    Class cls_player = objc_getClass("AVAudioPlayer");
    if (!cls_url || !cls_player) {
        objc_autoreleasePoolPop(pool);
        free(path);
        return OC_SYS_ERR_NOT_SUPPORTED;
    }
    CFStringRef cfpath = CFStringCreateWithCString(kCFAllocatorDefault, path, kCFStringEncodingUTF8);
    free(path);
    id url = cfpath ? ((id (*)(id, SEL, id))objc_msgSend)((id)cls_url, sel_registerName("fileURLWithPath:"), (id)cfpath) : NULL;
    if (cfpath) CFRelease(cfpath);
    if (!url) {
        objc_autoreleasePoolPop(pool);
        return OC_SYS_ERR_NO_FILE_URL;
    }
    id alloc_p = ((id (*)(id, SEL))objc_msgSend)((id)cls_player, sel_registerName("alloc"));
    id err = NULL;
    id player = ((id (*)(id, SEL, id, id *))objc_msgSend)(alloc_p, sel_registerName("initWithContentsOfURL:error:"), url, &err);
    if (!player) {
        *read_code = err ? (int32_t)((NSInteger (*)(id, SEL))objc_msgSend)(err, sel_registerName("code")) : 0;
        objc_autoreleasePoolPop(pool);
        return OC_SYS_ERR_NOT_SOUND;
    }
    if (dev_ptr && dev_len > 0) {
        CFStringRef cfdev = CFStringCreateWithBytes(kCFAllocatorDefault, dev_ptr, (CFIndex)dev_len, kCFStringEncodingUTF8, false);
        if (cfdev) {
            ((void (*)(id, SEL, id))objc_msgSend)(player, sel_registerName("setCurrentDevice:"), (id)cfdev);
            CFRelease(cfdev);
        }
    }
    float vol = (float)(volume > 100 ? 100 : volume) / 100.0f;
    ((void (*)(id, SEL, float))objc_msgSend)(player, sel_registerName("setVolume:"), vol);
    ((BOOL (*)(id, SEL))objc_msgSend)(player, sel_registerName("prepareToPlay"));
    BOOL started = ((BOOL (*)(id, SEL))objc_msgSend)(player, sel_registerName("play"));
    if (!started) {
        ((void (*)(id, SEL))objc_msgSend)(player, sel_registerName("release"));
        objc_autoreleasePoolPop(pool);
        return OC_SYS_ERR_NO_PLAY;
    }
    pthread_mutex_lock(&g_sound_mu);
    size_t kept = 0;
    for (size_t i = 0; i < g_player_count; i++) {
        BOOL playing = ((BOOL (*)(id, SEL))objc_msgSend)(g_players[i], sel_registerName("isPlaying"));
        if (playing) {
            g_players[kept++] = g_players[i];
        } else {
            ((void (*)(id, SEL))objc_msgSend)(g_players[i], sel_registerName("release"));
        }
    }
    g_player_count = kept;
    if (g_player_count >= 16) {
        ((void (*)(id, SEL))objc_msgSend)(g_players[0], sel_registerName("stop"));
        ((void (*)(id, SEL))objc_msgSend)(g_players[0], sel_registerName("release"));
        memmove(g_players, g_players + 1, 15 * sizeof(id));
        g_player_count = 15;
    }
    g_players[g_player_count++] = player;
    pthread_mutex_unlock(&g_sound_mu);
    objc_autoreleasePoolPop(pool);
    return OC_SYS_OK;
}

int32_t oc_sys_stop_sounds(void) {
    pthread_mutex_lock(&g_sound_mu);
    void *pool = objc_autoreleasePoolPush();
    for (size_t i = 0; i < g_player_count; i++) {
        ((void (*)(id, SEL))objc_msgSend)(g_players[i], sel_registerName("stop"));
        ((void (*)(id, SEL))objc_msgSend)(g_players[i], sel_registerName("release"));
        g_players[i] = NULL;
    }
    g_player_count = 0;
    objc_autoreleasePoolPop(pool);
    pthread_mutex_unlock(&g_sound_mu);
    return OC_SYS_OK;
}

// --- Applications, Files, URLs, Shell  -------------------------

// `open` gives only the code 1 for a path that does not exist.
static bool nothing_at(const char *path) {
    struct stat st;
    return stat(path, &st) != 0;
}

// An application is a name or a path.
static bool no_such_application(const char *app) {
    return strchr(app, '/') && nothing_at(app);
}

static int32_t open_application(const char *app, const char *args, size_t args_len) {
    if (no_such_application(app)) return OC_SYS_ERR_NO_PATH;
    size_t count = 0;
    for (size_t i = 0; i < args_len; i++) count += args[i] == '\0';
    char **argv = (char **)calloc(count + 5, sizeof(char *));
    if (!argv) return OC_SYS_ERRNO_BASE - ENOMEM;
    size_t n = 0;
    argv[n++] = "/usr/bin/open";
    argv[n++] = "-a";
    argv[n++] = (char *)app;
    if (count > 0) argv[n++] = "--args";
    for (const char *arg = args; count > 0; count--) {
        argv[n++] = (char *)arg;
        arg += strlen(arg) + 1;
    }
    int32_t rc = run_open(argv);
    free(argv);
    return rc;
}

// `args` holds the arguments, each with a zero byte at its end.
int32_t oc_sys_open_application(const uint8_t *app_ptr, size_t app_len, const uint8_t *args_ptr, size_t args_len) {
    char *app = dup_cstr(app_ptr, app_len);
    char *args = dup_cstr(args_ptr, args_len);
    if (!app || !args) {
        free(app);
        free(args);
        return OC_SYS_ERRNO_BASE - ENOMEM;
    }
    return run_later(WORK_OPEN_APPLICATION, ^{
        int32_t rc = open_application(app, args, args_len);
        free(args);
        free(app);
        return rc;
    });
}

int32_t oc_sys_open_file(const uint8_t *path_ptr, size_t path_len) {
    char *path = dup_cstr(path_ptr, path_len);
    if (!path) return OC_SYS_ERRNO_BASE - ENOMEM;
    return run_later(WORK_OPEN_FILE, ^{
        char *argv[] = { "/usr/bin/open", "--", path, NULL };
        int32_t rc = nothing_at(path) ? OC_SYS_ERR_NO_PATH : run_open(argv);
        free(path);
        return rc;
    });
}

// An empty application is the default application for the URL.
int32_t oc_sys_open_url(const uint8_t *url_ptr, size_t url_len, const uint8_t *app_ptr, size_t app_len) {
    char *url = dup_cstr(url_ptr, url_len);
    char *app = dup_cstr(app_ptr, app_len);
    if (!url || !app) {
        free(url);
        free(app);
        return OC_SYS_ERRNO_BASE - ENOMEM;
    }
    return run_later(WORK_OPEN_URL, ^{
        char *with_app[] = { "/usr/bin/open", "-a", app, "--", url, NULL };
        char *plain[] = { "/usr/bin/open", "--", url, NULL };
        int32_t rc = no_such_application(app) ? OC_SYS_ERR_NO_PATH : run_open(app[0] ? with_app : plain);
        free(app);
        free(url);
        return rc;
    });
}

static int app_matches_query(const char *query, const char *name, const char *bid, const char *path) {
    if (!query || !query[0]) return 0;
    if (strchr(query, '/')) {
        char qbuf[1024], pbuf[1024];
        snprintf(qbuf, sizeof(qbuf), "%s", query);
        snprintf(pbuf, sizeof(pbuf), "%s", path ? path : "");
        size_t ql = strlen(qbuf), pl = strlen(pbuf);
        while (ql > 0 && qbuf[ql - 1] == '/') qbuf[--ql] = '\0';
        while (pl > 0 && pbuf[pl - 1] == '/') pbuf[--pl] = '\0';
        return str_eq_ci(qbuf, pbuf);
    }
    char short_q[512];
    snprintf(short_q, sizeof(short_q), "%s", query);
    size_t sl = strlen(short_q);
    if (sl > 4 && str_eq_ci(short_q + sl - 4, ".app")) short_q[sl - 4] = '\0';
    return (name && (str_eq_ci(name, query) || str_eq_ci(name, short_q)))
        || (bid && (str_eq_ci(bid, query) || str_eq_ci(bid, short_q)));
}

static int32_t quit_application(const char *query, int32_t force) {
    pid_t own = getpid();
    void *pool = objc_autoreleasePoolPush();
    Class cls_ws = objc_getClass("NSWorkspace");
    id ws = ((id (*)(id, SEL))objc_msgSend)((id)cls_ws, sel_registerName("sharedWorkspace"));
    id all = ((id (*)(id, SEL))objc_msgSend)(ws, sel_registerName("runningApplications"));
    NSUInteger count = all ? ((NSUInteger (*)(id, SEL))objc_msgSend)(all, sel_registerName("count")) : 0;

    int found = 0, sent = 0;
    for (NSUInteger i = 0; i < count; i++) {
        id app = ((id (*)(id, SEL, NSUInteger))objc_msgSend)(all, sel_registerName("objectAtIndex:"), i);
        NSInteger policy = ((NSInteger (*)(id, SEL))objc_msgSend)(app, sel_registerName("activationPolicy"));
        pid_t pid = ((pid_t (*)(id, SEL))objc_msgSend)(app, sel_registerName("processIdentifier"));
        if ((policy != 0 && policy != 1) || pid == own) continue;

        id ns_name = ((id (*)(id, SEL))objc_msgSend)(app, sel_registerName("localizedName"));
        id ns_bid = ((id (*)(id, SEL))objc_msgSend)(app, sel_registerName("bundleIdentifier"));
        id ns_url = ((id (*)(id, SEL))objc_msgSend)(app, sel_registerName("bundleURL"));
        id ns_path = ns_url ? ((id (*)(id, SEL))objc_msgSend)(ns_url, sel_registerName("path")) : NULL;
        const char *name = ns_name ? ((const char *(*)(id, SEL))objc_msgSend)(ns_name, sel_registerName("UTF8String")) : "";
        const char *bid = ns_bid ? ((const char *(*)(id, SEL))objc_msgSend)(ns_bid, sel_registerName("UTF8String")) : "";
        const char *path = ns_path ? ((const char *(*)(id, SEL))objc_msgSend)(ns_path, sel_registerName("UTF8String")) : "";

        if (!app_matches_query(query, name, bid, path)) continue;
        found = 1;
        BOOL ok = force
            ? ((BOOL (*)(id, SEL))objc_msgSend)(app, sel_registerName("forceTerminate"))
            : ((BOOL (*)(id, SEL))objc_msgSend)(app, sel_registerName("terminate"));
        if (ok) sent = 1;
    }
    objc_autoreleasePoolPop(pool);
    if (!found) return OC_SYS_ERR_NOT_RUNNING;
    return sent ? OC_SYS_OK : -1;
}

int32_t oc_sys_quit_application(const uint8_t *q_ptr, size_t q_len, int32_t force) {
    char *query = dup_cstr(q_ptr, q_len);
    if (!query) return OC_SYS_ERRNO_BASE - ENOMEM;
    return run_later(WORK_QUIT, ^{
        int32_t rc = quit_application(query, force);
        free(query);
        return rc;
    });
}

// A shell command from its request to the read of its end.
typedef struct oc_shell {
    int32_t id;
    pid_t pid; // 0 until the command starts, or an error below 0
    struct oc_shell *next;
} oc_shell_t;

static pthread_mutex_t g_shell_mu = PTHREAD_MUTEX_INITIALIZER;
static oc_shell_t *g_shells;
static int32_t g_last_shell;

// Returns the number of the command for `oc_sys_shell_command_end`, or an error below 0.
int32_t oc_sys_start_shell_command(const uint8_t *cmd_ptr, size_t cmd_len) {
    char *cmd = dup_cstr(cmd_ptr, cmd_len);
    oc_shell_t *shell = (oc_shell_t *)calloc(1, sizeof(*shell));
    if (!cmd || !shell) {
        free(cmd);
        free(shell);
        return OC_SYS_ERRNO_BASE - ENOMEM;
    }
    pthread_mutex_lock(&g_shell_mu);
    int32_t id = ++g_last_shell;
    shell->id = id;
    shell->next = g_shells;
    g_shells = shell;
    pthread_mutex_unlock(&g_shell_mu);
    dispatch_async(queue_of(WORK_OPEN_APPLICATION), ^{
        char *argv[] = { "/bin/sh", "-c", cmd, NULL };
        pid_t pid = start_cmd("/bin/sh", argv);
        free(cmd);
        pthread_mutex_lock(&g_shell_mu);
        shell->pid = pid;
        pthread_mutex_unlock(&g_shell_mu);
    });
    return id;
}

// Returns 0 while the command runs, 1 and its exit code, 2 for a signal, 3 and the error of the
// start, or 4 and the error of the wait. An end comes one time.
int32_t oc_sys_shell_command_end(int32_t id, int32_t *code_out) {
    int32_t result = 0;
    pthread_mutex_lock(&g_shell_mu);
    oc_shell_t **at = &g_shells;
    while (*at && (*at)->id != id) at = &(*at)->next;
    oc_shell_t *shell = *at;
    if (!shell) {
        *code_out = OC_SYS_ERRNO_BASE - ECHILD;
        result = 4;
    } else if (shell->pid < 0) {
        *code_out = shell->pid;
        result = 3;
    } else if (shell->pid > 0) {
        int status = 0;
        pid_t r = waitpid(shell->pid, &status, WNOHANG);
        if (r < 0 && errno != EINTR) {
            *code_out = OC_SYS_ERRNO_BASE - errno;
            result = 4;
        } else if (r > 0) {
            *code_out = WIFEXITED(status) ? WEXITSTATUS(status) : 0;
            result = WIFEXITED(status) ? 1 : 2;
        }
    }
    if (shell && result) {
        *at = shell->next;
        free(shell);
    }
    pthread_mutex_unlock(&g_shell_mu);
    return result;
}

// --- Single-instance process lock and system appearance ---------------------

int32_t oc_sys_getpid(void) {
    return (int32_t)getpid();
}

// Acquire an exclusive non-blocking flock on `path`, write our PID, and return the fd.
// Returns -2 if held by another process (EWOULDBLOCK), or -1 on other error.
// An error is -LOCK_ERROR_BASE - errno.
enum { LOCK_ERROR_BASE = 1000 };

int32_t oc_sys_lock_acquire(const uint8_t *path_ptr, size_t path_len) {
    char *path = dup_cstr(path_ptr, path_len);
    if (!path) return -LOCK_ERROR_BASE - ENOMEM;
    int fd = open(path, O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
    int open_err = errno;
    free(path);
    if (fd < 0) return -LOCK_ERROR_BASE - open_err;
    if (flock(fd, LOCK_EX | LOCK_NB) == 0) {
        if (ftruncate(fd, 0) == 0) {
            char buf[32];
            int n = snprintf(buf, sizeof(buf), "%d\n", (int)getpid());
            if (n > 0) {
                (void)write(fd, buf, (size_t)n);
            }
        }
        return (int32_t)fd;
    }
    int err = errno;
    close(fd);
    if (err == EWOULDBLOCK || err == EAGAIN) return -2;
    return -LOCK_ERROR_BASE - err;
}

void oc_sys_lock_release(int32_t fd) {
    if (fd >= 0) {
        close(fd);
    }
}

// Return the PID of a different process whose name matches `proc_name`, or 0.
int32_t oc_sys_lock_holder_pid(const uint8_t *path_ptr, size_t path_len, const uint8_t *name_ptr, size_t name_len) {
    char *path = dup_cstr(path_ptr, path_len);
    char *expected = dup_cstr(name_ptr, name_len);
    if (!path || !expected) {
        free(path);
        free(expected);
        return 0;
    }
    FILE *f = fopen(path, "r");
    free(path);
    if (!f) {
        free(expected);
        return 0;
    }
    char buf[64];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    int pid = atoi(buf);
    if (pid <= 0 || pid == (int)getpid()) {
        free(expected);
        return 0;
    }
    char pname[256];
    int plen = proc_name(pid, pname, (uint32_t)sizeof(pname));
    if (plen <= 0 || strcmp(pname, expected) != 0) {
        free(expected);
        return 0;
    }
    free(expected);
    return (int32_t)pid;
}

// Return 1 if macOS AppleInterfaceStyle is "Dark", else 0.
int32_t oc_sys_system_is_dark(void) {
    void *pool = objc_autoreleasePoolPush();
    Class cls_ud = objc_getClass("NSUserDefaults");
    id ud = cls_ud ? ((id (*)(id, SEL))objc_msgSend)((id)cls_ud, sel_registerName("standardUserDefaults")) : NULL;
    Class cls_ns = objc_getClass("NSString");
    id key = cls_ns ? ((id (*)(id, SEL, const char *))objc_msgSend)((id)cls_ns, sel_registerName("stringWithUTF8String:"), "AppleInterfaceStyle") : NULL;
    id val = (ud && key) ? ((id (*)(id, SEL, id))objc_msgSend)(ud, sel_registerName("stringForKey:"), key) : NULL;
    int dark = 0;
    if (val) {
        const char *s = ((const char *(*)(id, SEL))objc_msgSend)(val, sel_registerName("UTF8String"));
        if (s && str_eq_ci(s, "Dark")) dark = 1;
    }
    objc_autoreleasePoolPop(pool);
    return (int32_t)dark;
}

// --- Executable path, read-only volume ----------------------------------------

static id nsstr_from_cstr(const char *s) {
    Class cls = objc_getClass("NSString");
    if (!cls || !s) return NULL;
    return ((id (*)(id, SEL, const char *))objc_msgSend)((id)cls, sel_registerName("stringWithUTF8String:"), s);
}

static id shared_nsapp(void) {
    Class cls = objc_getClass("NSApplication");
    if (!cls) return NULL;
    return ((id (*)(id, SEL))objc_msgSend)((id)cls, sel_registerName("sharedApplication"));
}

int64_t oc_sys_executable_path(uint8_t *buf, size_t cap) {
    char raw[PATH_MAX];
    uint32_t sz = (uint32_t)sizeof(raw);
    if (_NSGetExecutablePath(raw, &sz) != 0) return -1;
    char resolved[PATH_MAX];
    const char *p = realpath(raw, resolved) ? resolved : raw;
    size_t len = strlen(p);
    if (len > cap) return -1;
    if (len > 0) memcpy(buf, p, len);
    return (int64_t)len;
}

int32_t oc_sys_on_read_only_volume(const uint8_t *path_ptr, size_t path_len) {
    char *path = dup_cstr(path_ptr, path_len);
    if (!path) return 0;
    struct statfs info;
    int ro = 0;
    if (statfs(path, &info) == 0 && (info.f_flags & MNT_RDONLY) != 0) {
        ro = 1;
    }
    free(path);
    return (int32_t)ro;
}

// The allocator caches a large block after `free`, and its pages stay in the footprint of the
// process. Only whole pages inside the buffer can go.
void oc_sys_discard_pages(uint8_t *buf, size_t len) {
    uintptr_t page = (uintptr_t)getpagesize();
    uintptr_t from = ((uintptr_t)buf + page - 1) & ~(page - 1);
    uintptr_t to = ((uintptr_t)buf + len) & ~(page - 1);
    if (to > from) madvise((void *)from, to - from, MADV_FREE_REUSABLE);
}
