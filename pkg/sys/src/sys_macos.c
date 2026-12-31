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

// Error codes mapped to oc.actions.SysError.
#define OC_SYS_OK                0
#define OC_SYS_ERR_NOT_SUPPORTED -1
#define OC_SYS_ERR_NO_VOLUME     -2
#define OC_SYS_ERR_NO_INPUT_MUTE -3
#define OC_SYS_ERR_NOT_RUNNING   -4
#define OC_SYS_ERR_SLEEP_DENIED  -5
#define OC_SYS_ERR_IO            -6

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

static int run_wait_cmd(const char *path, char *const argv[]) {
    pid_t pid = 0;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    int rc = posix_spawn(&pid, path, &fa, NULL, argv, environ);
    posix_spawn_file_actions_destroy(&fa);
    if (rc != 0) return -rc;
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -1;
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

static int32_t post_hotkey_edge(uint32_t mod_mask, int32_t keycode, int down) {
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) return OC_SYS_ERR_IO;

    size_t n_mods = 0;
    oc_mod_spec_t active[9];
    for (size_t i = 0; i < 9; i++) {
        if (mod_mask & OC_MODS[i].bit) active[n_mods++] = OC_MODS[i];
    }
    if (n_mods == 0 && keycode < 0) {
        CFRelease(src);
        return OC_SYS_ERR_NOT_SUPPORTED;
    }

    if (down) {
        uint64_t flags = 0;
        for (size_t i = 0; i < n_mods; i++) {
            flags |= active[i].mask;
            CGEventRef ev = CGEventCreateKeyboardEvent(src, active[i].keycode, true);
            if (ev) {
                CGEventSetType(ev, kCGEventFlagsChanged);
                CGEventSetFlags(ev, (CGEventFlags)flags);
                CGEventPost(kCGHIDEventTap, ev);
                CFRelease(ev);
            }
        }
        if (keycode >= 0) {
            CGEventRef ev = CGEventCreateKeyboardEvent(src, (CGKeyCode)keycode, true);
            if (ev) {
                CGEventSetFlags(ev, (CGEventFlags)flags);
                CGEventPost(kCGHIDEventTap, ev);
                CFRelease(ev);
            }
        }
    } else {
        uint64_t flags = 0;
        for (size_t i = 0; i < n_mods; i++) flags |= active[i].mask;
        if (keycode >= 0) {
            CGEventRef ev = CGEventCreateKeyboardEvent(src, (CGKeyCode)keycode, false);
            if (ev) {
                CGEventSetFlags(ev, (CGEventFlags)flags);
                CGEventPost(kCGHIDEventTap, ev);
                CFRelease(ev);
            }
        }
        for (size_t i = n_mods; i > 0; i--) {
            size_t idx = i - 1;
            flags &= ~active[idx].mask;
            CGEventRef ev = CGEventCreateKeyboardEvent(src, active[idx].keycode, false);
            if (ev) {
                CGEventSetType(ev, kCGEventFlagsChanged);
                CGEventSetFlags(ev, (CGEventFlags)flags);
                CGEventPost(kCGHIDEventTap, ev);
                CFRelease(ev);
            }
        }
    }
    CFRelease(src);
    return OC_SYS_OK;
}

int32_t oc_sys_hotkey_down(uint32_t mod_mask, int32_t keycode) {
    return post_hotkey_edge(mod_mask, keycode, 1);
}

int32_t oc_sys_hotkey_up(uint32_t mod_mask, int32_t keycode) {
    return post_hotkey_edge(mod_mask, keycode, 0);
}

int32_t oc_sys_hotkey_send(uint32_t mod_mask, int32_t keycode) {
    int32_t rc = post_hotkey_edge(mod_mask, keycode, 1);
    if (rc != OC_SYS_OK) return rc;
    return post_hotkey_edge(mod_mask, keycode, 0);
}

// --- Text (CGEvent UTF-16 & NSPasteboard) ------------------------------------

int32_t oc_sys_type_text(const uint8_t *utf8, size_t len) {
    if (!utf8 || len == 0) return OC_SYS_OK;
    CFStringRef s = CFStringCreateWithBytes(
        kCFAllocatorDefault, utf8, (CFIndex)len, kCFStringEncodingUTF8, false
    );
    if (!s) return OC_SYS_ERR_IO;
    CFIndex total = CFStringGetLength(s);
    UniChar *units = (UniChar *)malloc((size_t)(total > 0 ? total : 1) * sizeof(UniChar));
    if (!units) {
        CFRelease(s);
        return OC_SYS_ERR_IO;
    }
    CFStringGetCharacters(s, CFRangeMake(0, total), units);
    CFRelease(s);

    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) {
        free(units);
        return OC_SYS_ERR_IO;
    }
    CFIndex start = 0;
    while (start < total) {
        CFIndex end = start + 20;
        if (end > total) end = total;
        if (end < total && units[end] >= 0xDC00 && units[end] < 0xE000) end--;
        UniCharCount count = (UniCharCount)(end - start);
        for (int down = 1; down >= 0; down--) {
            CGEventRef ev = CGEventCreateKeyboardEvent(src, 0, down ? true : false);
            if (ev) {
                CGEventSetFlags(ev, kCGEventFlagMaskNonCoalesced);
                CGEventKeyboardSetUnicodeString(ev, count, units + start);
                CGEventPost(kCGHIDEventTap, ev);
                CFRelease(ev);
            }
        }
        start = end;
    }
    CFRelease(src);
    free(units);
    return OC_SYS_OK;
}

static pthread_mutex_t g_paste_mu = PTHREAD_MUTEX_INITIALIZER;

int32_t oc_sys_paste_text(const uint8_t *utf8, size_t len) {
    pthread_mutex_lock(&g_paste_mu);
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

    for (NSUInteger i = 0; i < item_count; i++) {
        id item = ((msg1_u_t)objc_msgSend)(items, sel_registerName("objectAtIndex:"), i);
        id copy = ((msg0_t)objc_msgSend)(((msg0_t)objc_msgSend)((id)cls_item, sel_registerName("alloc")), sel_registerName("init"));
        id types = ((msg0_t)objc_msgSend)(item, sel_registerName("types"));
        NSUInteger tcount = types ? ((msg0_u_t)objc_msgSend)(types, sel_registerName("count")) : 0;
        for (NSUInteger j = 0; j < tcount; j++) {
            id kind = ((msg1_u_t)objc_msgSend)(types, sel_registerName("objectAtIndex:"), j);
            id data = ((msg1_id_t)objc_msgSend)(item, sel_registerName("dataForType:"), kind);
            if (data) {
                ((msg2_id_b_t)objc_msgSend)(copy, sel_registerName("setData:forType:"), data, kind);
            }
        }
        ((msg1_id_v_t)objc_msgSend)(saved, sel_registerName("addObject:"), copy);
        ((void (*)(id, SEL))objc_msgSend)(copy, sel_registerName("release"));
    }

    CFStringRef val = CFStringCreateWithBytes(
        kCFAllocatorDefault, utf8 ? utf8 : (const uint8_t *)"", (CFIndex)len, kCFStringEncodingUTF8, false
    );
    CFStringRef type = CFSTR("public.utf8-plain-text");
    ((msg0_i_t)objc_msgSend)(board, sel_registerName("clearContents"));
    BOOL ok = val ? ((msg2_id_b_t)objc_msgSend)(board, sel_registerName("setString:forType:"), (id)val, (id)type) : NO;
    if (val) CFRelease(val);
    NSInteger written = ((msg0_i_t)objc_msgSend)(board, sel_registerName("changeCount"));

    int32_t rc = ok ? oc_sys_hotkey_send(MOD_CMD, 9 /* 'v' */) : OC_SYS_ERR_IO;
    usleep(300000);
    NSInteger current = ((msg0_i_t)objc_msgSend)(board, sel_registerName("changeCount"));
    if (current == written) {
        ((msg0_i_t)objc_msgSend)(board, sel_registerName("clearContents"));
        if (item_count > 0) {
            ((msg1_id_b_t)objc_msgSend)(board, sel_registerName("writeObjects:"), saved);
        }
    }
    ((void (*)(id, SEL))objc_msgSend)(saved, sel_registerName("release"));
    objc_autoreleasePoolPop(pool);
    pthread_mutex_unlock(&g_paste_mu);
    return rc;
}

// --- Media keys --------------------------------------------------------------

int32_t oc_sys_media_key(int32_t nx_key_type) {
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
            rc = OC_SYS_ERR_IO;
            break;
        }
        CGEventRef cg = ((CGEventRef (*)(id, SEL))objc_msgSend)(ev, sel_cg);
        if (!cg) {
            rc = OC_SYS_ERR_IO;
            break;
        }
        CGEventPost(kCGHIDEventTap, cg);
    }
    objc_autoreleasePoolPop(pool);
    return rc;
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

static CGPoint current_mouse_pos(CGEventSourceRef src) {
    CGEventRef ev = CGEventCreate(src);
    if (!ev) return CGPointMake(0, 0);
    CGPoint pt = CGEventGetLocation(ev);
    CFRelease(ev);
    return pt;
}

int32_t oc_sys_mouse_click(int32_t button, int32_t count) {
    if (count < 1 || count > 2) return OC_SYS_ERR_NOT_SUPPORTED;
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) return OC_SYS_ERR_IO;
    CGPoint pos = current_mouse_pos(src);
    CGMouseButton mb;
    CGEventType down, up, drag;
    mouse_btn_spec(button, &mb, &down, &up, &drag);
    for (int32_t c = 1; c <= count; c++) {
        CGEventRef ed = CGEventCreateMouseEvent(src, down, pos, mb);
        CGEventRef eu = CGEventCreateMouseEvent(src, up, pos, mb);
        if (ed) {
            CGEventSetIntegerValueField(ed, kCGMouseEventClickState, c);
            CGEventPost(kCGHIDEventTap, ed);
            CFRelease(ed);
        }
        if (eu) {
            CGEventSetIntegerValueField(eu, kCGMouseEventClickState, c);
            CGEventPost(kCGHIDEventTap, eu);
            CFRelease(eu);
        }
    }
    CFRelease(src);
    return OC_SYS_OK;
}

int32_t oc_sys_mouse_move(int32_t x, int32_t y, int32_t relative) {
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) return OC_SYS_ERR_IO;
    CGPoint target = CGPointMake((CGFloat)x, (CGFloat)y);
    if (relative) {
        CGPoint cur = current_mouse_pos(src);
        target.x += cur.x;
        target.y += cur.y;
    }
    CGEventRef ev = CGEventCreateMouseEvent(src, kCGEventMouseMoved, target, kCGMouseButtonLeft);
    if (ev) {
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
    }
    CFRelease(src);
    return OC_SYS_OK;
}

int32_t oc_sys_mouse_scroll(int32_t x, int32_t y) {
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) return OC_SYS_ERR_IO;
    CGEventRef ev = CGEventCreateScrollWheelEvent(src, kCGScrollEventUnitLine, 2, y, x);
    if (ev) {
        CGEventPost(kCGHIDEventTap, ev);
        CFRelease(ev);
    }
    CFRelease(src);
    return OC_SYS_OK;
}

int32_t oc_sys_mouse_drag(int32_t button, int32_t x, int32_t y) {
    CGEventSourceRef src = CGEventSourceCreate(kCGEventSourceStateHIDSystemState);
    if (!src) return OC_SYS_ERR_IO;
    CGPoint start = current_mouse_pos(src);
    CGMouseButton mb;
    CGEventType down, up, drag;
    mouse_btn_spec(button, &mb, &down, &up, &drag);

    CGEventRef ed = CGEventCreateMouseEvent(src, down, start, mb);
    if (ed) { CGEventPost(kCGHIDEventTap, ed); CFRelease(ed); }
    for (int step = 1; step <= 12; step++) {
        double f = (double)step / 12.0;
        CGPoint pt = CGPointMake(start.x + ((double)x - start.x) * f, start.y + ((double)y - start.y) * f);
        CGEventRef em = CGEventCreateMouseEvent(src, drag, pt, mb);
        if (em) {
            usleep(8000);
            CGEventPost(kCGHIDEventTap, em);
            CFRelease(em);
        }
    }
    CGEventRef eu = CGEventCreateMouseEvent(src, up, CGPointMake((CGFloat)x, (CGFloat)y), mb);
    if (eu) { CGEventPost(kCGHIDEventTap, eu); CFRelease(eu); }
    CFRelease(src);
    return OC_SYS_OK;
}

// --- Mac system functions ----------------------------------------------------

int32_t oc_sys_mac_function(int32_t fn_id) {
    switch (fn_id) {
        case 0: { // MissionControl
            char *argv[] = { "/usr/bin/open", "-b", "com.apple.exposelauncher", NULL };
            return run_wait_cmd("/usr/bin/open", argv) == 0 ? OC_SYS_OK : OC_SYS_ERR_IO;
        }
        case 1: return oc_sys_hotkey_send(MOD_SHIFT | MOD_FN, 0 /* a */);
        case 2: return oc_sys_hotkey_send(MOD_SHIFT | MOD_CMD, 23 /* 5 */);
        case 3: { // ScreenSaver
            char *argv[] = { "/usr/bin/open", "-b", "com.apple.ScreenSaver.Engine", NULL };
            return run_wait_cmd("/usr/bin/open", argv) == 0 ? OC_SYS_OK : OC_SYS_ERR_IO;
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
        case 5: return oc_sys_hotkey_send(MOD_CTRL | MOD_CMD, 12 /* q */);
        case 6: return oc_sys_hotkey_send(MOD_FN, 103 /* f11 */);
        default: return OC_SYS_ERR_NOT_SUPPORTED;
    }
}

// --- CoreAudio Volume, Mic, and Output Devices -------------------------------

static AudioDeviceID get_default_audio_device(AudioObjectPropertySelector sel) {
    AudioObjectPropertyAddress addr = { sel, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
    AudioDeviceID dev = 0;
    UInt32 sz = sizeof(dev);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, NULL, &sz, &dev) != noErr) {
        return 0;
    }
    return dev;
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
    if (!out_pair) return OC_SYS_ERR_IO;
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultOutputDevice);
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
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultOutputDevice);
    if (dev == 0) return OC_SYS_ERR_NO_VOLUME;
    Float32 v = (Float32)(level > 100 ? 100 : level) / 100.0f;
    AudioObjectPropertyAddress vol_addr = { 'vmvc', kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain };
    if (!AudioObjectHasProperty(dev, &vol_addr)) return OC_SYS_ERR_NO_VOLUME;
    return AudioObjectSetPropertyData(dev, &vol_addr, 0, NULL, sizeof(v), &v) == noErr ? OC_SYS_OK : OC_SYS_ERR_IO;
}

int32_t oc_sys_volume_set_muted(int32_t muted) {
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultOutputDevice);
    if (dev == 0) return OC_SYS_ERR_NO_VOLUME;
    UInt32 m = muted ? 1u : 0u;
    AudioObjectPropertyAddress mute_addr = { 'mute', kAudioDevicePropertyScopeOutput, kAudioObjectPropertyElementMain };
    if (!AudioObjectHasProperty(dev, &mute_addr)) return OC_SYS_ERR_NO_VOLUME;
    return AudioObjectSetPropertyData(dev, &mute_addr, 0, NULL, sizeof(m), &m) == noErr ? OC_SYS_OK : OC_SYS_ERR_IO;
}

int32_t oc_sys_mic_muted_get(int32_t *out_state) {
    if (!out_state) return OC_SYS_ERR_IO;
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultInputDevice);
    if (dev == 0) { *out_state = -1; return OC_SYS_OK; }
    AudioObjectPropertyAddress addr = { 'mute', kAudioDevicePropertyScopeInput, kAudioObjectPropertyElementMain };
    if (!AudioObjectHasProperty(dev, &addr)) { *out_state = -1; return OC_SYS_OK; }
    Boolean settable = false;
    if (AudioObjectIsPropertySettable(dev, &addr, &settable) != noErr || !settable) {
        *out_state = -1;
        return OC_SYS_OK;
    }
    UInt32 m = 0;
    UInt32 sz = sizeof(m);
    if (AudioObjectGetPropertyData(dev, &addr, 0, NULL, &sz, &m) != noErr) {
        *out_state = -1;
        return OC_SYS_OK;
    }
    *out_state = m ? 1 : 0;
    return OC_SYS_OK;
}

int32_t oc_sys_mic_muted_set(int32_t muted) {
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultInputDevice);
    if (dev == 0) return OC_SYS_ERR_NO_INPUT_MUTE;
    AudioObjectPropertyAddress addr = { 'mute', kAudioDevicePropertyScopeInput, kAudioObjectPropertyElementMain };
    Boolean settable = false;
    if (!AudioObjectHasProperty(dev, &addr) || AudioObjectIsPropertySettable(dev, &addr, &settable) != noErr || !settable) {
        return OC_SYS_ERR_NO_INPUT_MUTE;
    }
    UInt32 m = muted ? 1u : 0u;
    return AudioObjectSetPropertyData(dev, &addr, 0, NULL, sizeof(m), &m) == noErr ? OC_SYS_OK : OC_SYS_ERR_IO;
}

int64_t oc_sys_output_devices_tsv(uint8_t *buf, size_t cap) {
    AudioObjectPropertyAddress addr = {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain,
    };
    UInt32 sz = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, NULL, &sz) != noErr || sz == 0) {
        return 0;
    }
    size_t count = sz / sizeof(AudioDeviceID);
    AudioDeviceID *devs = (AudioDeviceID *)malloc(sz);
    if (!devs) return -1;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, NULL, &sz, devs) != noErr) {
        free(devs);
        return -1;
    }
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

int64_t oc_sys_default_output_tsv(uint8_t *buf, size_t cap) {
    AudioDeviceID dev = get_default_audio_device(kAudioHardwarePropertyDefaultOutputDevice);
    if (dev == 0) return -1;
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
    if (!want) return OC_SYS_ERR_IO;
    AudioObjectPropertyAddress addr = {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain,
    };
    UInt32 sz = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &addr, 0, NULL, &sz) != noErr || sz == 0) {
        free(want);
        return OC_SYS_ERR_NO_VOLUME;
    }
    size_t count = sz / sizeof(AudioDeviceID);
    AudioDeviceID *devs = (AudioDeviceID *)malloc(sz);
    if (!devs) { free(want); return OC_SYS_ERR_IO; }
    int32_t rc = OC_SYS_ERR_NO_VOLUME;
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &addr, 0, NULL, &sz, devs) == noErr) {
        char uid[512];
        for (size_t i = 0; i < count; i++) {
            audio_dev_str_prop(devs[i], kAudioDevicePropertyDeviceUID, uid, sizeof(uid));
            if (strcmp(uid, want) == 0) {
                AudioObjectPropertyAddress def_addr = {
                    kAudioHardwarePropertyDefaultOutputDevice,
                    kAudioObjectPropertyScopeGlobal,
                    kAudioObjectPropertyElementMain,
                };
                AudioDeviceID chosen = devs[i];
                rc = AudioObjectSetPropertyData(kAudioObjectSystemObject, &def_addr, 0, NULL, sizeof(chosen), &chosen) == noErr
                    ? OC_SYS_OK : OC_SYS_ERR_IO;
                break;
            }
        }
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

int32_t oc_sys_play_sound(const uint8_t *file_ptr, size_t file_len, uint8_t volume, const uint8_t *dev_ptr, size_t dev_len) {
    char *path = dup_cstr(file_ptr, file_len);
    if (!path) return OC_SYS_ERR_IO;
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        free(path);
        return OC_SYS_ERR_IO;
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
        return OC_SYS_ERR_IO;
    }
    id alloc_p = ((id (*)(id, SEL))objc_msgSend)((id)cls_player, sel_registerName("alloc"));
    id err = NULL;
    id player = ((id (*)(id, SEL, id, id *))objc_msgSend)(alloc_p, sel_registerName("initWithContentsOfURL:error:"), url, &err);
    if (!player) {
        objc_autoreleasePoolPop(pool);
        return OC_SYS_ERR_IO;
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
        return OC_SYS_ERR_IO;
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

// --- Applications, Files, URLs, Shell, Frontmost App -------------------------

int32_t oc_sys_open_application(const uint8_t *app_ptr, size_t app_len, const uint8_t *args_ptr, size_t args_len) {
    char *app = dup_cstr(app_ptr, app_len);
    if (!app) return OC_SYS_ERR_IO;
    char *args_copy = args_len > 0 ? dup_cstr(args_ptr, args_len) : NULL;

    size_t argc = 0;
    char *argv[68];
    argv[argc++] = "/usr/bin/open";
    argv[argc++] = "-a";
    argv[argc++] = app;
    if (args_copy && args_copy[0] != '\0') {
        argv[argc++] = "--args";
        char *p = args_copy;
        while (*p && argc < 67) {
            argv[argc++] = p;
            while (*p && *p != '\t') p++;
            if (*p == '\t') { *p = '\0'; p++; }
        }
    }
    argv[argc] = NULL;
    int rc = run_wait_cmd("/usr/bin/open", argv);
    free(args_copy);
    free(app);
    return rc == 0 ? OC_SYS_OK : OC_SYS_ERR_IO;
}

int32_t oc_sys_open_file(const uint8_t *path_ptr, size_t path_len) {
    char *path = dup_cstr(path_ptr, path_len);
    if (!path) return OC_SYS_ERR_IO;
    char *argv[] = { "/usr/bin/open", path, NULL };
    int rc = run_wait_cmd("/usr/bin/open", argv);
    free(path);
    return rc == 0 ? OC_SYS_OK : OC_SYS_ERR_IO;
}

int32_t oc_sys_open_url(const uint8_t *url_ptr, size_t url_len, const uint8_t *app_ptr, size_t app_len) {
    char *url = dup_cstr(url_ptr, url_len);
    if (!url) return OC_SYS_ERR_IO;
    char *app = app_len > 0 ? dup_cstr(app_ptr, app_len) : NULL;
    int rc;
    if (app && app[0] != '\0') {
        char *argv[] = { "/usr/bin/open", "-a", app, url, NULL };
        rc = run_wait_cmd("/usr/bin/open", argv);
    } else {
        char *argv[] = { "/usr/bin/open", url, NULL };
        rc = run_wait_cmd("/usr/bin/open", argv);
    }
    free(app);
    free(url);
    return rc == 0 ? OC_SYS_OK : OC_SYS_ERR_IO;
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

int32_t oc_sys_quit_application(const uint8_t *q_ptr, size_t q_len, int32_t force) {
    char *query = dup_cstr(q_ptr, q_len);
    if (!query) return OC_SYS_ERR_IO;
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
    free(query);
    if (!found) return OC_SYS_ERR_NOT_RUNNING;
    return sent ? OC_SYS_OK : OC_SYS_ERR_IO;
}

int32_t oc_sys_run_shell_command(const uint8_t *cmd_ptr, size_t cmd_len) {
    char *cmd = dup_cstr(cmd_ptr, cmd_len);
    if (!cmd) return OC_SYS_ERR_IO;
    char *argv[] = { "/bin/sh", "-c", cmd, NULL };
    int rc = run_wait_cmd("/bin/sh", argv);
    free(cmd);
    return rc;
}

void oc_sys_sleep_ms(uint64_t ms) {
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000ULL);
    req.tv_nsec = (long)((ms % 1000ULL) * 1000000ULL);
    nanosleep(&req, NULL);
}

int64_t oc_sys_front_application_tsv(uint8_t *buf, size_t cap) {
    void *pool = objc_autoreleasePoolPush();
    Class cls_ws = objc_getClass("NSWorkspace");
    id ws = ((id (*)(id, SEL))objc_msgSend)((id)cls_ws, sel_registerName("sharedWorkspace"));
    id app = ws ? ((id (*)(id, SEL))objc_msgSend)(ws, sel_registerName("frontmostApplication")) : NULL;
    id ns_bid = app ? ((id (*)(id, SEL))objc_msgSend)(app, sel_registerName("bundleIdentifier")) : NULL;
    int64_t written = 0;
    if (ns_bid) {
        const char *bid = ((const char *(*)(id, SEL))objc_msgSend)(ns_bid, sel_registerName("UTF8String"));
        if (bid) {
            size_t bl = strlen(bid);
            if (bl <= cap) {
                memcpy(buf, bid, bl);
                written = (int64_t)bl;
            }
        }
    }
    objc_autoreleasePoolPop(pool);
    return written;
}

// --- Single-instance process lock and system appearance ---------------------

int32_t oc_sys_getpid(void) {
    return (int32_t)getpid();
}

// Acquire an exclusive non-blocking flock on `path`, write our PID, and return the fd.
// Returns -2 if held by another process (EWOULDBLOCK), or -1 on other error.
int32_t oc_sys_lock_acquire(const uint8_t *path_ptr, size_t path_len) {
    char *path = dup_cstr(path_ptr, path_len);
    if (!path) return -1;
    int fd = open(path, O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
    free(path);
    if (fd < 0) return -1;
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
    return -1;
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

// --- Executable path, read-only volume, Dock policy, dialogs, menu bar ------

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

// The start at login of Windows. On macOS the application writes a LaunchAgent file itself.
int32_t oc_sys_start_at_login(int32_t mode, const uint8_t *cmd_ptr, size_t cmd_len) {
    (void)mode;
    (void)cmd_ptr;
    (void)cmd_len;
    return OC_SYS_ERR_NOT_SUPPORTED;
}

void oc_sys_set_dock_visible(int32_t visible) {
    void *pool = objc_autoreleasePoolPush();
    id app = shared_nsapp();
    if (app) {
        // 0 = NSApplicationActivationPolicyRegular, 1 = Accessory
        NSInteger policy = visible ? 0 : 1;
        ((BOOL (*)(id, SEL, NSInteger))objc_msgSend)(app, sel_registerName("setActivationPolicy:"), policy);
    }
    objc_autoreleasePoolPop(pool);
}

void oc_sys_activate_app(void) {
    void *pool = objc_autoreleasePoolPush();
    id app = shared_nsapp();
    if (app) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(app, sel_registerName("activateIgnoringOtherApps:"), (BOOL)1);
    }
    objc_autoreleasePoolPop(pool);
}

static int64_t write_panel_url_path(id panel, uint8_t *out_buf, size_t out_cap) {
    id url = ((id (*)(id, SEL))objc_msgSend)(panel, sel_registerName("URL"));
    if (!url) return 0;
    id path = ((id (*)(id, SEL))objc_msgSend)(url, sel_registerName("path"));
    if (!path) return 0;
    const char *s = ((const char *(*)(id, SEL))objc_msgSend)(path, sel_registerName("UTF8String"));
    if (!s) return 0;
    size_t n = strlen(s);
    if (n > out_cap) return -1;
    memcpy(out_buf, s, n);
    return (int64_t)n;
}

int64_t oc_sys_open_file_dialog(
    const uint8_t *title_ptr,
    size_t title_len,
    const uint8_t *exts_ptr,
    size_t exts_len,
    uint8_t *out_buf,
    size_t out_cap
) {
    char *title = dup_cstr(title_ptr, title_len);
    char *exts = dup_cstr(exts_ptr, exts_len);
    void *pool = objc_autoreleasePoolPush();
    int64_t result = 0;

    Class cls_panel = objc_getClass("NSOpenPanel");
    id panel = cls_panel ? ((id (*)(id, SEL))objc_msgSend)((id)cls_panel, sel_registerName("openPanel")) : NULL;
    if (panel) {
        ((void (*)(id, SEL, BOOL))objc_msgSend)(panel, sel_registerName("setCanChooseFiles:"), (BOOL)1);
        ((void (*)(id, SEL, BOOL))objc_msgSend)(panel, sel_registerName("setCanChooseDirectories:"), (BOOL)0);
        ((void (*)(id, SEL, BOOL))objc_msgSend)(panel, sel_registerName("setAllowsMultipleSelection:"), (BOOL)0);
        if (title && title[0] != '\0') {
            id nt = nsstr_from_cstr(title);
            if (nt) ((void (*)(id, SEL, id))objc_msgSend)(panel, sel_registerName("setTitle:"), nt);
        }
        if (exts && exts[0] != '\0') {
            Class cls_arr = objc_getClass("NSMutableArray");
            id arr = cls_arr ? ((id (*)(id, SEL))objc_msgSend)((id)cls_arr, sel_registerName("array")) : NULL;
            if (arr) {
                char *saveptr = NULL;
                char *tok = strtok_r(exts, ",", &saveptr);
                while (tok) {
                    while (*tok == ' ' || *tok == '\t') tok++;
                    size_t tl = strlen(tok);
                    while (tl > 0 && (tok[tl - 1] == ' ' || tok[tl - 1] == '\t')) tok[--tl] = '\0';
                    if (tl > 0) {
                        id ns_ext = nsstr_from_cstr(tok);
                        if (ns_ext) ((void (*)(id, SEL, id))objc_msgSend)(arr, sel_registerName("addObject:"), ns_ext);
                    }
                    tok = strtok_r(NULL, ",", &saveptr);
                }
                if (((NSUInteger (*)(id, SEL))objc_msgSend)(arr, sel_registerName("count")) > 0) {
                    ((void (*)(id, SEL, id))objc_msgSend)(panel, sel_registerName("setAllowedFileTypes:"), arr);
                }
            }
        }
        NSInteger resp = ((NSInteger (*)(id, SEL))objc_msgSend)(panel, sel_registerName("runModal"));
        // NSModalResponseOK == 1
        if (resp == 1) {
            result = write_panel_url_path(panel, out_buf, out_cap);
        }
    }

    objc_autoreleasePoolPop(pool);
    free(title);
    free(exts);
    return result;
}

int64_t oc_sys_save_file_dialog(
    const uint8_t *title_ptr,
    size_t title_len,
    const uint8_t *name_ptr,
    size_t name_len,
    uint8_t *out_buf,
    size_t out_cap
) {
    char *title = dup_cstr(title_ptr, title_len);
    char *defname = dup_cstr(name_ptr, name_len);
    void *pool = objc_autoreleasePoolPush();
    int64_t result = 0;

    Class cls_panel = objc_getClass("NSSavePanel");
    id panel = cls_panel ? ((id (*)(id, SEL))objc_msgSend)((id)cls_panel, sel_registerName("savePanel")) : NULL;
    if (panel) {
        if (title && title[0] != '\0') {
            id nt = nsstr_from_cstr(title);
            if (nt) ((void (*)(id, SEL, id))objc_msgSend)(panel, sel_registerName("setTitle:"), nt);
        }
        if (defname && defname[0] != '\0') {
            id nn = nsstr_from_cstr(defname);
            if (nn) ((void (*)(id, SEL, id))objc_msgSend)(panel, sel_registerName("setNameFieldStringValue:"), nn);
        }
        NSInteger resp = ((NSInteger (*)(id, SEL))objc_msgSend)(panel, sel_registerName("runModal"));
        if (resp == 1) {
            result = write_panel_url_path(panel, out_buf, out_cap);
        }
    }

    objc_autoreleasePoolPop(pool);
    free(title);
    free(defname);
    return result;
}

// --- NSStatusItem menu bar --------------------------------------------------

static pthread_mutex_t g_mb_lock = PTHREAD_MUTEX_INITIALIZER;
static int32_t g_mb_queue[64];
static size_t g_mb_head = 0;
static size_t g_mb_tail = 0;
static id g_status_item = NULL;
static id g_menu_target = NULL;

static void mb_push_tag(int32_t tag) {
    if (tag == 0) return;
    pthread_mutex_lock(&g_mb_lock);
    size_t next = (g_mb_tail + 1) % 64;
    if (next != g_mb_head) {
        g_mb_queue[g_mb_tail] = tag;
        g_mb_tail = next;
    }
    pthread_mutex_unlock(&g_mb_lock);
}

static void oc_mb_action_imp(id self, SEL _cmd, id sender) {
    (void)self;
    (void)_cmd;
    if (!sender) return;
    NSInteger tag = ((NSInteger (*)(id, SEL))objc_msgSend)(sender, sel_registerName("tag"));
    mb_push_tag((int32_t)tag);
}

static id mb_target_instance(void) {
    if (g_menu_target) return g_menu_target;
    Class cls = objc_getClass("OCMenuBarTarget");
    if (!cls) {
        Class super_cls = objc_getClass("NSObject");
        if (!super_cls) return NULL;
        cls = objc_allocateClassPair(super_cls, "OCMenuBarTarget", 0);
        if (!cls) return NULL;
        class_addMethod(cls, sel_registerName("menuAction:"), (IMP)oc_mb_action_imp, "v@:@");
        objc_registerClassPair(cls);
    }
    id inst = ((id (*)(id, SEL))objc_msgSend)((id)cls, sel_registerName("alloc"));
    g_menu_target = ((id (*)(id, SEL))objc_msgSend)(inst, sel_registerName("init"));
    return g_menu_target;
}

static void mb_add_item(id menu, const char *title, int32_t tag, int enabled, int checked, id target) {
    Class cls_mi = objc_getClass("NSMenuItem");
    if (!cls_mi || !menu) return;
    id empty = nsstr_from_cstr("");
    id nt = nsstr_from_cstr(title ? title : "");
    id item = ((id (*)(id, SEL))objc_msgSend)((id)cls_mi, sel_registerName("alloc"));
    item = ((id (*)(id, SEL, id, SEL, id))objc_msgSend)(
        item,
        sel_registerName("initWithTitle:action:keyEquivalent:"),
        nt,
        enabled ? sel_registerName("menuAction:") : NULL,
        empty
    );
    if (!item) return;
    ((void (*)(id, SEL, NSInteger))objc_msgSend)(item, sel_registerName("setTag:"), (NSInteger)tag);
    ((void (*)(id, SEL, BOOL))objc_msgSend)(item, sel_registerName("setEnabled:"), (BOOL)(enabled ? 1 : 0));
    if (enabled && target) {
        ((void (*)(id, SEL, id))objc_msgSend)(item, sel_registerName("setTarget:"), target);
    }
    if (checked) {
        ((void (*)(id, SEL, NSInteger))objc_msgSend)(item, sel_registerName("setState:"), (NSInteger)1);
    }
    ((void (*)(id, SEL, id))objc_msgSend)(menu, sel_registerName("addItem:"), item);
}

static void mb_add_sep(id menu) {
    Class cls_mi = objc_getClass("NSMenuItem");
    if (!cls_mi || !menu) return;
    id sep = ((id (*)(id, SEL))objc_msgSend)((id)cls_mi, sel_registerName("separatorItem"));
    if (sep) ((void (*)(id, SEL, id))objc_msgSend)(menu, sel_registerName("addItem:"), sep);
}

static void mb_add_tsv_rows(id menu, const char *tsv, int32_t base_tag, id target) {
    if (!tsv || tsv[0] == '\0') return;
    char *copy = strdup(tsv);
    if (!copy) return;
    int32_t idx = 0;
    char *saveptr = NULL;
    char *line = strtok_r(copy, "\n", &saveptr);
    while (line && idx < 64) {
        // Format: "label\tactive(0|1)"
        char *tab = strchr(line, '\t');
        int checked = 0;
        if (tab) {
            *tab = '\0';
            checked = (tab[1] == '1');
        }
        if (line[0] != '\0') {
            mb_add_item(menu, line, base_tag + idx, 1, checked, target);
        }
        idx++;
        line = strtok_r(NULL, "\n", &saveptr);
    }
    free(copy);
}

int32_t oc_sys_menubar_init(void) {
    void *pool = objc_autoreleasePoolPush();
    if (g_status_item) {
        objc_autoreleasePoolPop(pool);
        return 1;
    }
    Class cls_sb = objc_getClass("NSStatusBar");
    id sb = cls_sb ? ((id (*)(id, SEL))objc_msgSend)((id)cls_sb, sel_registerName("systemStatusBar")) : NULL;
    if (!sb) {
        objc_autoreleasePoolPop(pool);
        return 0;
    }
    // NSVariableStatusItemLength == -1.0
    id item = ((id (*)(id, SEL, double))objc_msgSend)(sb, sel_registerName("statusItemWithLength:"), -1.0);
    if (!item) {
        objc_autoreleasePoolPop(pool);
        return 0;
    }
    g_status_item = ((id (*)(id, SEL))objc_msgSend)(item, sel_registerName("retain"));
    id button = ((id (*)(id, SEL))objc_msgSend)(g_status_item, sel_registerName("button"));
    if (button) {
        Class cls_img = objc_getClass("NSImage");
        id sym_name = nsstr_from_cstr("square.grid.3x2");
        id desc = nsstr_from_cstr("OpenCraft");
        id img = NULL;
        if (cls_img && sym_name) {
            SEL sel_sym = sel_registerName("imageWithSystemSymbolName:accessibilityDescription:");
            if (((BOOL (*)(id, SEL, SEL))objc_msgSend)((id)cls_img, sel_registerName("respondsToSelector:"), sel_sym)) {
                img = ((id (*)(id, SEL, id, id))objc_msgSend)((id)cls_img, sel_sym, sym_name, desc);
            }
        }
        if (img) {
            ((void (*)(id, SEL, id))objc_msgSend)(button, sel_registerName("setImage:"), img);
        } else {
            ((void (*)(id, SEL, id))objc_msgSend)(button, sel_registerName("setTitle:"), desc);
        }
    }
    (void)mb_target_instance();
    objc_autoreleasePoolPop(pool);
    return 1;
}

void oc_sys_menubar_update(
    int32_t connected,
    const uint8_t *prof_ptr,
    size_t prof_len,
    const uint8_t *page_ptr,
    size_t page_len,
    uint8_t brightness
) {
    if (!g_status_item) return;
    char *profs = dup_cstr(prof_ptr, prof_len);
    char *pages = dup_cstr(page_ptr, page_len);
    void *pool = objc_autoreleasePoolPush();
    Class cls_menu = objc_getClass("NSMenu");
    id target = mb_target_instance();
    id menu = cls_menu ? ((id (*)(id, SEL))objc_msgSend)((id)cls_menu, sel_registerName("alloc")) : NULL;
    if (menu) {
        menu = ((id (*)(id, SEL, id))objc_msgSend)(menu, sel_registerName("initWithTitle:"), nsstr_from_cstr("OpenCraft"));
        ((void (*)(id, SEL, BOOL))objc_msgSend)(menu, sel_registerName("setAutoenablesItems:"), (BOOL)0);
        mb_add_item(menu, connected ? "Connected" : "Not connected", 0, 0, 0, target);
        mb_add_sep(menu);
        mb_add_item(menu, "Open OpenCraft", 1, 1, 0, target);
        mb_add_item(menu, "Settings…", 2, 1, 0, target);
        if (profs && profs[0] != '\0') {
            mb_add_sep(menu);
            mb_add_item(menu, "Profiles", 0, 0, 0, target);
            mb_add_tsv_rows(menu, profs, 100, target);
        }
        if (pages && pages[0] != '\0') {
            mb_add_sep(menu);
            mb_add_item(menu, "Pages", 0, 0, 0, target);
            mb_add_tsv_rows(menu, pages, 200, target);
        }
        mb_add_sep(menu);
        mb_add_item(menu, "Brightness", 0, 0, 0, target);
        mb_add_item(menu, "25%", 325, 1, brightness == 25, target);
        mb_add_item(menu, "50%", 350, 1, brightness == 50, target);
        mb_add_item(menu, "75%", 375, 1, brightness == 75, target);
        mb_add_item(menu, "100%", 400, 1, brightness == 100, target);
        mb_add_sep(menu);
        mb_add_item(menu, "Quit OpenCraft", 9, 1, 0, target);
        ((void (*)(id, SEL, id))objc_msgSend)(g_status_item, sel_registerName("setMenu:"), menu);
        ((void (*)(id, SEL))objc_msgSend)(menu, sel_registerName("release"));
    }
    objc_autoreleasePoolPop(pool);
    free(profs);
    free(pages);
}

int32_t oc_sys_menubar_poll(void) {
    pthread_mutex_lock(&g_mb_lock);
    int32_t tag = 0;
    if (g_mb_head != g_mb_tail) {
        tag = g_mb_queue[g_mb_head];
        g_mb_head = (g_mb_head + 1) % 64;
    }
    pthread_mutex_unlock(&g_mb_lock);
    return tag;
}

void oc_sys_menubar_destroy(void) {
    if (!g_status_item) return;
    void *pool = objc_autoreleasePoolPush();
    Class cls_sb = objc_getClass("NSStatusBar");
    id sb = cls_sb ? ((id (*)(id, SEL))objc_msgSend)((id)cls_sb, sel_registerName("systemStatusBar")) : NULL;
    if (sb) {
        ((void (*)(id, SEL, id))objc_msgSend)(sb, sel_registerName("removeStatusItem:"), g_status_item);
    }
    ((void (*)(id, SEL))objc_msgSend)(g_status_item, sel_registerName("release"));
    g_status_item = NULL;
    objc_autoreleasePoolPop(pool);
}

// The allocator caches a large block after `free`, and its pages stay in the footprint of the
// process. Only whole pages inside the buffer can go.
void oc_sys_discard_pages(uint8_t *buf, size_t len) {
    uintptr_t page = (uintptr_t)getpagesize();
    uintptr_t from = ((uintptr_t)buf + page - 1) & ~(page - 1);
    uintptr_t to = ((uintptr_t)buf + len) & ~(page - 1);
    if (to > from) madvise((void *)from, to - from, MADV_FREE_REUSABLE);
}
