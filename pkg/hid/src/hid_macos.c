// Minimal, thread-safe macOS IOKit HID and sleep-aware clock shim for OpenCraft.
// Enumeration never opens any HID device (no Input Monitoring prompt, never touches keyboard interfaces).

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include <time.h>
#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/hid/IOHIDManager.h>
#include <IOKit/hid/IOHIDDevice.h>
#include <IOKit/hid/IOHIDKeys.h>

#define OC_HID_MAX_REPORT 1088
#define OC_HID_QUEUE_CAP  128

// Error codes returned by C helpers.
#define OC_HID_OK             0
#define OC_HID_TIMEOUT        0
#define OC_HID_ERR_NOT_FOUND -1
#define OC_HID_ERR_PERM      -2
#define OC_HID_ERR_DISCONN   -3
#define OC_HID_ERR_IO        -4

typedef struct {
    uint8_t data[OC_HID_MAX_REPORT];
    size_t len;
} oc_hid_packet_t;

typedef struct {
    IOHIDDeviceRef device;
    uint8_t input_buf[OC_HID_MAX_REPORT];

    pthread_mutex_t mu;
    pthread_cond_t cv;
    oc_hid_packet_t queue[OC_HID_QUEUE_CAP];
    size_t head;
    size_t tail;
    size_t count;
    int disconnected;
    int closing;

    pthread_t thread;
    CFRunLoopRef run_loop;
    int started;
    pthread_cond_t ready_cv;
    int ready;
} oc_hid_handle_t;

// The write end tells the event loop of the application that a report or a removal waits.
static int g_wake_pipe[2] = { -1, -1 };

int32_t oc_hid_wake_fd(void) {
    if (g_wake_pipe[0] < 0 && pipe(g_wake_pipe) == 0) {
        for (int i = 0; i < 2; i++) {
            fcntl(g_wake_pipe[i], F_SETFD, FD_CLOEXEC);
            fcntl(g_wake_pipe[i], F_SETFL, O_NONBLOCK);
        }
    }
    return g_wake_pipe[0];
}

// Returns 1 if something woke the pipe since the last call.
int32_t oc_hid_take_wake(void) {
    char buf[64];
    int woke = 0;
    while (g_wake_pipe[0] >= 0 && read(g_wake_pipe[0], buf, sizeof(buf)) > 0) woke = 1;
    return woke;
}

static void wake_loop(void) {
    // A full pipe is already readable, so a failed write is no loss.
    if (g_wake_pipe[1] >= 0) (void)!write(g_wake_pipe[1], "", 1);
}

static int get_cf_int(IOHIDDeviceRef dev, CFStringRef key, int32_t *out) {
    CFTypeRef val = IOHIDDeviceGetProperty(dev, key);
    if (!val || CFGetTypeID(val) != CFNumberGetTypeID()) {
        *out = 0;
        return 0;
    }
    return CFNumberGetValue((CFNumberRef)val, kCFNumberSInt32Type, out) ? 1 : 0;
}

static size_t get_cf_utf8(IOHIDDeviceRef dev, CFStringRef key, char *buf, size_t cap) {
    if (cap == 0) return 0;
    buf[0] = '\0';
    CFTypeRef val = IOHIDDeviceGetProperty(dev, key);
    if (!val || CFGetTypeID(val) != CFStringGetTypeID()) {
        return 0;
    }
    if (!CFStringGetCString((CFStringRef)val, buf, (CFIndex)cap, kCFStringEncodingUTF8)) {
        buf[0] = '\0';
        return 0;
    }
    return strlen(buf);
}

static uint64_t get_registry_id(IOHIDDeviceRef dev) {
    io_service_t svc = IOHIDDeviceGetService(dev);
    if (svc == IO_OBJECT_NULL) return 0;
    uint64_t entry_id = 0;
    if (IORegistryEntryGetRegistryEntryID(svc, &entry_id) != kIOReturnSuccess) {
        return 0;
    }
    return entry_id;
}

static void json_append_escaped(char *out, size_t cap, size_t *pos, const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
        unsigned char c = *p;
        if (c == '"' || c == '\\') {
            if (*pos + 2 >= cap) return;
            out[(*pos)++] = '\\';
            out[(*pos)++] = (char)c;
        } else if (c == '\n') {
            if (*pos + 2 >= cap) return;
            out[(*pos)++] = '\\';
            out[(*pos)++] = 'n';
        } else if (c == '\r') {
            if (*pos + 2 >= cap) return;
            out[(*pos)++] = '\\';
            out[(*pos)++] = 'r';
        } else if (c == '\t') {
            if (*pos + 2 >= cap) return;
            out[(*pos)++] = '\\';
            out[(*pos)++] = 't';
        } else if (c < 0x20) {
            if (*pos + 6 >= cap) return;
            int n = snprintf(out + *pos, cap - *pos, "\\u%04x", (unsigned)c);
            if (n > 0) *pos += (size_t)n;
        } else {
            if (*pos + 1 >= cap) return;
            out[(*pos)++] = (char)c;
        }
    }
}

// Writes one tab-separated record per line:
//   vid \t pid \t usage_page \t iface \t regid:<hex> \t product \t serial \n
// Wait: JSON is even safer if product/serial contains tabs. Use newline-delimited JSON objects?
// Simple TSV with control chars stripped is trivial and zero-dependency in Blood.
static void append_sanitized(char *out, size_t cap, size_t *pos, const char *s) {
    for (const unsigned char *p = (const unsigned char *)s; *p != '\0'; p++) {
        unsigned char c = *p;
        if (c < 0x20 || c == 0x7f) {
            c = ' ';
        }
        if (*pos + 1 >= cap) return;
        out[(*pos)++] = (char)c;
    }
}

// Enumerate all HID devices without opening any device.
// Output format: one line per device:
//   <vid>\t<pid>\t<usage_page>\t<iface>\tregid:<hex>\t<product>\t<serial>\n
// Returns number of bytes written (excluding NUL), or negative error code.
int64_t oc_hid_list_tsv(uint8_t *buf, size_t cap) {
    if (!buf || cap == 0) return OC_HID_ERR_IO;
    IOHIDManagerRef mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!mgr) return OC_HID_ERR_IO;
    IOHIDManagerSetDeviceMatching(mgr, NULL);
    CFSetRef devices = IOHIDManagerCopyDevices(mgr);
    if (!devices) {
        CFRelease(mgr);
        buf[0] = '\0';
        return 0;
    }
    CFIndex count = CFSetGetCount(devices);
    const void **list = (count > 0) ? (const void **)calloc((size_t)count, sizeof(void *)) : NULL;
    if (count > 0 && !list) {
        CFRelease(devices);
        CFRelease(mgr);
        return OC_HID_ERR_IO;
    }
    if (count > 0) {
        CFSetGetValues(devices, list);
    }

    char *out = (char *)buf;
    size_t pos = 0;
    char product[256];
    char serial[256];
    char header[160];

    for (CFIndex i = 0; i < count; i++) {
        IOHIDDeviceRef dev = (IOHIDDeviceRef)list[i];
        int32_t vid = 0, pid = 0, usage_page = 0, iface = 0;
        get_cf_int(dev, CFSTR(kIOHIDVendorIDKey), &vid);
        get_cf_int(dev, CFSTR(kIOHIDProductIDKey), &pid);
        get_cf_int(dev, CFSTR(kIOHIDPrimaryUsagePageKey), &usage_page);
        if (!get_cf_int(dev, CFSTR("bInterfaceNumber"), &iface)) {
            iface = -1;
        }
        uint64_t regid = get_registry_id(dev);
        get_cf_utf8(dev, CFSTR(kIOHIDProductKey), product, sizeof(product));
        get_cf_utf8(dev, CFSTR(kIOHIDSerialNumberKey), serial, sizeof(serial));

        int hn = snprintf(
            header,
            sizeof(header),
            "%d\t%d\t%d\t%d\tregid:%llx\t",
            vid & 0xFFFF,
            pid & 0xFFFF,
            usage_page & 0xFFFF,
            iface,
            (unsigned long long)regid
        );
        if (hn < 0) continue;
        if (pos + (size_t)hn + strlen(product) + strlen(serial) + 4 >= cap) {
            break;
        }
        memcpy(out + pos, header, (size_t)hn);
        pos += (size_t)hn;
        append_sanitized(out, cap, &pos, product);
        if (pos + 1 < cap) out[pos++] = '\t';
        append_sanitized(out, cap, &pos, serial);
        if (pos + 1 < cap) out[pos++] = '\n';
    }
    if (pos < cap) out[pos] = '\0';
    free(list);
    CFRelease(devices);
    CFRelease(mgr);
    (void)json_append_escaped;
    return (int64_t)pos;
}

static void on_input_report(
    void *ctx,
    IOReturn result,
    void *sender,
    IOHIDReportType type,
    uint32_t report_id,
    uint8_t *report,
    CFIndex report_length
) {
    (void)sender;
    (void)type;
    (void)report_id;
    oc_hid_handle_t *h = (oc_hid_handle_t *)ctx;
    if (result != kIOReturnSuccess || !report || report_length <= 0) {
        return;
    }
    size_t n = (size_t)report_length;
    if (n > OC_HID_MAX_REPORT) n = OC_HID_MAX_REPORT;

    pthread_mutex_lock(&h->mu);
    if (!h->closing && !h->disconnected) {
        if (h->count == OC_HID_QUEUE_CAP) {
            // Drop oldest packet if caller fell far behind.
            h->head = (h->head + 1) % OC_HID_QUEUE_CAP;
            h->count--;
        }
        memcpy(h->queue[h->tail].data, report, n);
        h->queue[h->tail].len = n;
        h->tail = (h->tail + 1) % OC_HID_QUEUE_CAP;
        h->count++;
        pthread_cond_signal(&h->cv);
    }
    pthread_mutex_unlock(&h->mu);
    wake_loop();
}

static void on_device_removed(void *ctx, IOReturn result, void *sender) {
    (void)result;
    (void)sender;
    oc_hid_handle_t *h = (oc_hid_handle_t *)ctx;
    pthread_mutex_lock(&h->mu);
    h->disconnected = 1;
    if (h->run_loop) CFRunLoopStop(h->run_loop);
    pthread_cond_broadcast(&h->cv);
    pthread_mutex_unlock(&h->mu);
    wake_loop();
}

static void *run_loop_thread(void *arg) {
    oc_hid_handle_t *h = (oc_hid_handle_t *)arg;
    CFRunLoopRef rl = CFRunLoopGetCurrent();

    pthread_mutex_lock(&h->mu);
    h->run_loop = rl;
    CFRetain(rl);
    IOHIDDeviceScheduleWithRunLoop(h->device, rl, kCFRunLoopDefaultMode);
    IOHIDDeviceRegisterInputReportCallback(
        h->device,
        h->input_buf,
        sizeof(h->input_buf),
        on_input_report,
        h
    );
    IOHIDDeviceRegisterRemovalCallback(h->device, on_device_removed, h);
    h->ready = 1;
    pthread_cond_broadcast(&h->ready_cv);
    pthread_mutex_unlock(&h->mu);

    while (1) {
        pthread_mutex_lock(&h->mu);
        int stop = h->closing || h->disconnected;
        pthread_mutex_unlock(&h->mu);
        if (stop) break;
        CFRunLoopRunInMode(kCFRunLoopDefaultMode, 60.0, false);
    }

    IOHIDDeviceRegisterInputReportCallback(h->device, h->input_buf, sizeof(h->input_buf), NULL, NULL);
    IOHIDDeviceRegisterRemovalCallback(h->device, NULL, NULL);
    IOHIDDeviceUnscheduleFromRunLoop(h->device, rl, kCFRunLoopDefaultMode);
    return NULL;
}

static uint64_t parse_regid(const uint8_t *path, size_t path_len) {
    if (!path || path_len <= 6) return 0;
    if (memcmp(path, "regid:", 6) != 0) return 0;
    char tmp[64];
    size_t n = path_len - 6;
    if (n >= sizeof(tmp)) return 0;
    memcpy(tmp, path + 6, n);
    tmp[n] = '\0';
    char *end = NULL;
    unsigned long long val = strtoull(tmp, &end, 16);
    if (!end || *end != '\0') return 0;
    return (uint64_t)val;
}

// Open the single HID device matching `regid:<hex>` exclusively.
// Returns non-zero opaque handle pointer cast to uint64_t; on error returns 0 and writes error code to *err_out.
uint64_t oc_hid_open(const uint8_t *path, size_t path_len, int32_t *err_out) {
    if (err_out) *err_out = OC_HID_ERR_NOT_FOUND;
    uint64_t target_regid = parse_regid(path, path_len);
    if (target_regid == 0) {
        return 0;
    }

    IOHIDManagerRef mgr = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!mgr) {
        if (err_out) *err_out = OC_HID_ERR_IO;
        return 0;
    }
    IOHIDManagerSetDeviceMatching(mgr, NULL);
    CFSetRef devices = IOHIDManagerCopyDevices(mgr);
    if (!devices) {
        CFRelease(mgr);
        return 0;
    }

    IOHIDDeviceRef matched = NULL;
    CFIndex count = CFSetGetCount(devices);
    if (count > 0) {
        const void **list = (const void **)calloc((size_t)count, sizeof(void *));
        if (list) {
            CFSetGetValues(devices, list);
            for (CFIndex i = 0; i < count; i++) {
                IOHIDDeviceRef dev = (IOHIDDeviceRef)list[i];
                if (get_registry_id(dev) == target_regid) {
                    matched = dev;
                    CFRetain(matched);
                    break;
                }
            }
            free(list);
        }
    }
    CFRelease(devices);
    CFRelease(mgr);

    if (!matched) {
        if (err_out) *err_out = OC_HID_ERR_NOT_FOUND;
        return 0;
    }

    IOReturn ret = IOHIDDeviceOpen(matched, kIOHIDOptionsTypeSeizeDevice);
    if (ret != kIOReturnSuccess) {
        CFRelease(matched);
        if (err_out) {
            if (ret == kIOReturnNotPermitted || ret == kIOReturnExclusiveAccess) {
                *err_out = OC_HID_ERR_PERM;
            } else {
                *err_out = OC_HID_ERR_IO;
            }
        }
        return 0;
    }

    oc_hid_handle_t *h = (oc_hid_handle_t *)calloc(1, sizeof(oc_hid_handle_t));
    if (!h) {
        IOHIDDeviceClose(matched, kIOHIDOptionsTypeSeizeDevice);
        CFRelease(matched);
        if (err_out) *err_out = OC_HID_ERR_IO;
        return 0;
    }
    h->device = matched;
    pthread_mutex_init(&h->mu, NULL);
    pthread_cond_init(&h->cv, NULL);
    pthread_cond_init(&h->ready_cv, NULL);

    if (pthread_create(&h->thread, NULL, run_loop_thread, h) != 0) {
        pthread_cond_destroy(&h->ready_cv);
        pthread_cond_destroy(&h->cv);
        pthread_mutex_destroy(&h->mu);
        IOHIDDeviceClose(matched, kIOHIDOptionsTypeSeizeDevice);
        CFRelease(matched);
        free(h);
        if (err_out) *err_out = OC_HID_ERR_IO;
        return 0;
    }
    h->started = 1;

    pthread_mutex_lock(&h->mu);
    while (!h->ready) {
        pthread_cond_wait(&h->ready_cv, &h->mu);
    }
    pthread_mutex_unlock(&h->mu);

    if (err_out) *err_out = OC_HID_OK;
    return (uint64_t)(uintptr_t)h;
}

int32_t oc_hid_write(uint64_t handle_val, const uint8_t *report, size_t len) {
    if (handle_val == 0 || !report || len == 0) return OC_HID_ERR_IO;
    oc_hid_handle_t *h = (oc_hid_handle_t *)(uintptr_t)handle_val;

    pthread_mutex_lock(&h->mu);
    int gone = h->disconnected || h->closing;
    pthread_mutex_unlock(&h->mu);
    if (gone) return OC_HID_ERR_DISCONN;

    // Match hidapi on macOS: strip leading 0x00 report ID byte before IOHIDDeviceSetReport.
    CFIndex report_id = report[0];
    const uint8_t *payload = report;
    CFIndex payload_len = (CFIndex)len;
    if (report_id == 0 && len > 1) {
        payload = report + 1;
        payload_len = (CFIndex)(len - 1);
    }

    IOReturn ret = IOHIDDeviceSetReport(
        h->device,
        kIOHIDReportTypeOutput,
        report_id,
        payload,
        payload_len
    );
    if (ret == kIOReturnSuccess) return OC_HID_OK;
    if (ret == kIOReturnNotAttached || ret == kIOReturnNoDevice || ret == kIOReturnAborted) {
        pthread_mutex_lock(&h->mu);
        h->disconnected = 1;
        pthread_cond_broadcast(&h->cv);
        pthread_mutex_unlock(&h->mu);
        return OC_HID_ERR_DISCONN;
    }
    return OC_HID_ERR_IO;
}

// Returns >0 bytes copied, 0 timeout, OC_HID_ERR_DISCONN if gone, OC_HID_ERR_IO on error.
int64_t oc_hid_read_timeout(uint64_t handle_val, uint8_t *buf, size_t cap, uint64_t timeout_ms) {
    if (handle_val == 0 || !buf || cap == 0) return OC_HID_ERR_IO;
    oc_hid_handle_t *h = (oc_hid_handle_t *)(uintptr_t)handle_val;

    pthread_mutex_lock(&h->mu);
    if (h->count == 0 && !h->disconnected && !h->closing && timeout_ms > 0) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        uint64_t add_ns = timeout_ms * 1000000ULL;
        ts.tv_sec += (time_t)(add_ns / 1000000000ULL);
        ts.tv_nsec += (long)(add_ns % 1000000000ULL);
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        while (h->count == 0 && !h->disconnected && !h->closing) {
            int wr = pthread_cond_timedwait(&h->cv, &h->mu, &ts);
            if (wr == ETIMEDOUT) break;
        }
    }

    if (h->count > 0) {
        oc_hid_packet_t *pkt = &h->queue[h->head];
        size_t n = pkt->len < cap ? pkt->len : cap;
        memcpy(buf, pkt->data, n);
        h->head = (h->head + 1) % OC_HID_QUEUE_CAP;
        h->count--;
        pthread_mutex_unlock(&h->mu);
        return (int64_t)n;
    }

    int gone = h->disconnected || h->closing;
    pthread_mutex_unlock(&h->mu);
    return gone ? OC_HID_ERR_DISCONN : OC_HID_TIMEOUT;
}

int64_t oc_hid_get_feature_report(uint64_t handle_val, uint8_t report_id, uint8_t *buf, size_t cap) {
    if (handle_val == 0 || !buf || cap == 0) return OC_HID_ERR_IO;
    oc_hid_handle_t *h = (oc_hid_handle_t *)(uintptr_t)handle_val;

    pthread_mutex_lock(&h->mu);
    int gone = h->disconnected || h->closing;
    pthread_mutex_unlock(&h->mu);
    if (gone) return OC_HID_ERR_DISCONN;

    buf[0] = report_id;
    CFIndex len = (CFIndex)cap;
    IOReturn ret = IOHIDDeviceGetReport(
        h->device,
        kIOHIDReportTypeFeature,
        (CFIndex)report_id,
        buf,
        &len
    );
    if (ret == kIOReturnSuccess) {
        return (int64_t)(len > 0 ? len : 0);
    }
    if (ret == kIOReturnNotAttached || ret == kIOReturnNoDevice) {
        return OC_HID_ERR_DISCONN;
    }
    return OC_HID_ERR_IO;
}

void oc_hid_close(uint64_t handle_val) {
    if (handle_val == 0) return;
    oc_hid_handle_t *h = (oc_hid_handle_t *)(uintptr_t)handle_val;

    pthread_mutex_lock(&h->mu);
    h->closing = 1;
    pthread_cond_broadcast(&h->cv);
    CFRunLoopRef rl = h->run_loop;
    pthread_mutex_unlock(&h->mu);

    if (rl) {
        CFRunLoopStop(rl);
    }
    if (h->started) {
        pthread_join(h->thread, NULL);
    }
    if (rl) {
        CFRelease(rl);
    }
    if (h->device) {
        IOHIDDeviceClose(h->device, kIOHIDOptionsTypeSeizeDevice);
        CFRelease(h->device);
    }
    pthread_cond_destroy(&h->ready_cv);
    pthread_cond_destroy(&h->cv);
    pthread_mutex_destroy(&h->mu);
    free(h);
}

// --- Sleep-aware clocks ------------------------------------------------------

uint64_t oc_clock_uptime_ns(void) {
    struct timespec ts = {0, 0};
    if (clock_gettime(CLOCK_UPTIME_RAW, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

uint64_t oc_clock_monotonic_ns(void) {
    struct timespec ts = {0, 0};
    if (clock_gettime(CLOCK_MONOTONIC_RAW, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

void oc_clock_sleep_ms(uint64_t ms) {
    struct timespec req;
    req.tv_sec = (time_t)(ms / 1000ULL);
    req.tv_nsec = (long)((ms % 1000ULL) * 1000000ULL);
    while (nanosleep(&req, &req) == -1 && errno == EINTR) {
        // Retry remaining sleep if interrupted by a signal.
    }
}
