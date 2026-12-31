// Minimal, thread-safe Windows HID and sleep-aware clock shim for OpenCraft.
// The list opens each interface with no access right: it reads the identity only, and thus it
// also operates for the interfaces of a keyboard, which Windows keeps for itself.

// The C library of Microsoft gives a warning for the standard string functions.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>
#include <setupapi.h>
#include <hidsdi.h>
#include <hidpi.h>

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <wchar.h>

#define OC_HID_MAX_REPORT 1088
#define OC_HID_QUEUE_CAP  128
#define OC_HID_PATH_MAX   1024
#define OC_HID_WRITE_LIMIT_MS 2000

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
    HANDLE device;
    USHORT input_len;
    USHORT output_len;
    USHORT feature_len;

    CRITICAL_SECTION mu;
    CONDITION_VARIABLE cv;
    oc_hid_packet_t queue[OC_HID_QUEUE_CAP];
    size_t head;
    size_t tail;
    size_t count;
    int disconnected;
    int closing;

    HANDLE thread;
    HANDLE read_event;
    HANDLE write_event;
    CRITICAL_SECTION write_mu;
} oc_hid_handle_t;

static int is_gone_error(DWORD e) {
    return e == ERROR_DEVICE_NOT_CONNECTED || e == ERROR_GEN_FAILURE || e == ERROR_BAD_COMMAND ||
           e == ERROR_INVALID_HANDLE || e == ERROR_DEV_NOT_EXIST || e == ERROR_FILE_NOT_FOUND ||
           e == ERROR_BAD_UNIT;
}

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

static void wide_to_utf8(const wchar_t *text, char *out, size_t cap) {
    out[0] = '\0';
    if (cap == 0) return;
    int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, out, (int)cap, NULL, NULL);
    if (n <= 0) out[0] = '\0';
    out[cap - 1] = '\0';
}

// The number of the USB interface in a path that has `&mi_XX`, or -1.
static int interface_of_path(const wchar_t *path) {
    for (const wchar_t *p = path; *p != L'\0'; p++) {
        if ((p[0] == L'&') && (p[1] == L'm' || p[1] == L'M') && (p[2] == L'i' || p[2] == L'I') && p[3] == L'_') {
            wchar_t *end = NULL;
            unsigned long n = wcstoul(p + 4, &end, 16);
            if (end != p + 4) return (int)n;
        }
    }
    return -1;
}

// Enumerate all HID interfaces. Not one of them is opened for a read or for a write.
// Output format: one line per interface:
//   <vid>\t<pid>\t<usage_page>\t<iface>\t<path>\t<product>\t<serial>\n
// Returns number of bytes written (excluding NUL), or negative error code.
int64_t oc_hid_list_tsv(uint8_t *buf, size_t cap) {
    if (!buf || cap == 0) return OC_HID_ERR_IO;
    GUID hid_guid;
    HidD_GetHidGuid(&hid_guid);
    HDEVINFO set = SetupDiGetClassDevsW(&hid_guid, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) {
        buf[0] = '\0';
        return 0;
    }

    char *out = (char *)buf;
    size_t pos = 0;
    union {
        SP_DEVICE_INTERFACE_DETAIL_DATA_W head;
        uint8_t bytes[sizeof(DWORD) + OC_HID_PATH_MAX * sizeof(wchar_t)];
    } detail;
    SP_DEVICE_INTERFACE_DATA iface_data;
    iface_data.cbSize = sizeof(iface_data);

    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, NULL, &hid_guid, i, &iface_data); i++) {
        memset(&detail, 0, sizeof(detail));
        detail.head.cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface_data, &detail.head, (DWORD)sizeof(detail) - 2, NULL, NULL)) {
            continue;
        }
        const wchar_t *wpath = detail.head.DevicePath;
        HANDLE dev = CreateFileW(wpath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (dev == INVALID_HANDLE_VALUE) continue;

        HIDD_ATTRIBUTES attrs;
        memset(&attrs, 0, sizeof(attrs));
        attrs.Size = sizeof(attrs);
        if (!HidD_GetAttributes(dev, &attrs)) {
            CloseHandle(dev);
            continue;
        }
        int usage_page = 0;
        PHIDP_PREPARSED_DATA parsed = NULL;
        if (HidD_GetPreparsedData(dev, &parsed)) {
            HIDP_CAPS caps;
            if (HidP_GetCaps(parsed, &caps) == HIDP_STATUS_SUCCESS) usage_page = caps.UsagePage;
            HidD_FreePreparsedData(parsed);
        }
        wchar_t wtext[256];
        char product[512];
        char serial[512];
        product[0] = '\0';
        serial[0] = '\0';
        wtext[0] = L'\0';
        if (HidD_GetProductString(dev, wtext, sizeof(wtext) - sizeof(wchar_t))) {
            wtext[255] = L'\0';
            wide_to_utf8(wtext, product, sizeof(product));
        }
        wtext[0] = L'\0';
        if (HidD_GetSerialNumberString(dev, wtext, sizeof(wtext) - sizeof(wchar_t))) {
            wtext[255] = L'\0';
            wide_to_utf8(wtext, serial, sizeof(serial));
        }
        CloseHandle(dev);

        char path[OC_HID_PATH_MAX * 3];
        wide_to_utf8(wpath, path, sizeof(path));
        if (path[0] == '\0') continue;

        char header[96];
        int hn = snprintf(
            header,
            sizeof(header),
            "%d\t%d\t%d\t%d\t",
            (int)attrs.VendorID,
            (int)attrs.ProductID,
            usage_page & 0xFFFF,
            interface_of_path(wpath)
        );
        if (hn < 0) continue;
        if (pos + (size_t)hn + strlen(path) + strlen(product) + strlen(serial) + 4 >= cap) {
            break;
        }
        memcpy(out + pos, header, (size_t)hn);
        pos += (size_t)hn;
        append_sanitized(out, cap, &pos, path);
        if (pos + 1 < cap) out[pos++] = '\t';
        append_sanitized(out, cap, &pos, product);
        if (pos + 1 < cap) out[pos++] = '\t';
        append_sanitized(out, cap, &pos, serial);
        if (pos + 1 < cap) out[pos++] = '\n';
    }
    if (pos < cap) out[pos] = '\0';
    SetupDiDestroyDeviceInfoList(set);
    return (int64_t)pos;
}

static void mark_disconnected(oc_hid_handle_t *h) {
    EnterCriticalSection(&h->mu);
    h->disconnected = 1;
    WakeAllConditionVariable(&h->cv);
    LeaveCriticalSection(&h->mu);
}

static void push_report(oc_hid_handle_t *h, const uint8_t *report, size_t n) {
    if (n > OC_HID_MAX_REPORT) n = OC_HID_MAX_REPORT;
    EnterCriticalSection(&h->mu);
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
        WakeConditionVariable(&h->cv);
    }
    LeaveCriticalSection(&h->mu);
}

static DWORD WINAPI read_thread(LPVOID arg) {
    oc_hid_handle_t *h = (oc_hid_handle_t *)arg;
    uint8_t buf[OC_HID_MAX_REPORT + 1];
    DWORD want = h->input_len;
    if (want == 0 || want > sizeof(buf)) want = sizeof(buf);

    while (1) {
        EnterCriticalSection(&h->mu);
        int stop = h->closing || h->disconnected;
        LeaveCriticalSection(&h->mu);
        if (stop) break;

        OVERLAPPED op;
        memset(&op, 0, sizeof(op));
        op.hEvent = h->read_event;
        ResetEvent(op.hEvent);
        DWORD got = 0;
        if (!ReadFile(h->device, buf, want, &got, &op)) {
            DWORD e = GetLastError();
            if (e != ERROR_IO_PENDING) {
                mark_disconnected(h);
                break;
            }
            if (!GetOverlappedResult(h->device, &op, &got, TRUE)) {
                // `oc_hid_close` stops the read. Each other cause is a device that is gone: a
                // thread that stops with no such mark would make the device look silent.
                EnterCriticalSection(&h->mu);
                int closing = h->closing;
                LeaveCriticalSection(&h->mu);
                if (!closing) mark_disconnected(h);
                break;
            }
        }
        if (got == 0) continue;
        // Windows puts the number of the report in the first byte. A device with no numbers
        // has the number 0 there, and macOS gives its reports with no such byte.
        if (buf[0] == 0x00) {
            if (got > 1) push_report(h, buf + 1, (size_t)got - 1);
        } else {
            push_report(h, buf, (size_t)got);
        }
    }
    return 0;
}

static int wide_from_path(const uint8_t *path, size_t path_len, wchar_t *out, size_t cap) {
    if (!path || path_len == 0 || path_len >= cap || memchr(path, 0, path_len) != NULL) return 0;
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)path, (int)path_len, out, (int)cap - 1);
    if (n <= 0) return 0;
    out[n] = L'\0';
    return 1;
}

// Open the HID interface with the path that `oc_hid_list_tsv` gave.
// Returns non-zero opaque handle pointer cast to uint64_t; on error returns 0 and writes error code to *err_out.
uint64_t oc_hid_open(const uint8_t *path, size_t path_len, int32_t *err_out) {
    if (err_out) *err_out = OC_HID_ERR_NOT_FOUND;
    wchar_t wpath[OC_HID_PATH_MAX];
    if (!wide_from_path(path, path_len, wpath, OC_HID_PATH_MAX)) {
        return 0;
    }
    HANDLE dev = CreateFileW(
        wpath,
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL,
        OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED,
        NULL
    );
    if (dev == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (err_out) {
            if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION) {
                *err_out = OC_HID_ERR_PERM;
            } else if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND || is_gone_error(e)) {
                *err_out = OC_HID_ERR_NOT_FOUND;
            } else {
                *err_out = OC_HID_ERR_IO;
            }
        }
        return 0;
    }

    oc_hid_handle_t *h = (oc_hid_handle_t *)calloc(1, sizeof(oc_hid_handle_t));
    if (!h) {
        CloseHandle(dev);
        if (err_out) *err_out = OC_HID_ERR_IO;
        return 0;
    }
    h->device = dev;
    PHIDP_PREPARSED_DATA parsed = NULL;
    if (HidD_GetPreparsedData(dev, &parsed)) {
        HIDP_CAPS caps;
        if (HidP_GetCaps(parsed, &caps) == HIDP_STATUS_SUCCESS) {
            h->input_len = caps.InputReportByteLength;
            h->output_len = caps.OutputReportByteLength;
            h->feature_len = caps.FeatureReportByteLength;
        }
        HidD_FreePreparsedData(parsed);
    }
    // More reports in the queue of the driver: the device sends them in groups.
    (void)HidD_SetNumInputBuffers(dev, 256);

    InitializeCriticalSection(&h->mu);
    InitializeCriticalSection(&h->write_mu);
    InitializeConditionVariable(&h->cv);
    h->read_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    h->write_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (h->read_event && h->write_event) {
        h->thread = CreateThread(NULL, 0, read_thread, h, 0, NULL);
    }
    if (!h->thread) {
        if (h->read_event) CloseHandle(h->read_event);
        if (h->write_event) CloseHandle(h->write_event);
        DeleteCriticalSection(&h->write_mu);
        DeleteCriticalSection(&h->mu);
        CloseHandle(dev);
        free(h);
        if (err_out) *err_out = OC_HID_ERR_IO;
        return 0;
    }

    if (err_out) *err_out = OC_HID_OK;
    return (uint64_t)(uintptr_t)h;
}

int32_t oc_hid_write(uint64_t handle_val, const uint8_t *report, size_t len) {
    if (handle_val == 0 || !report || len == 0) return OC_HID_ERR_IO;
    oc_hid_handle_t *h = (oc_hid_handle_t *)(uintptr_t)handle_val;

    EnterCriticalSection(&h->mu);
    int gone = h->disconnected || h->closing;
    LeaveCriticalSection(&h->mu);
    if (gone) return OC_HID_ERR_DISCONN;

    // The report has its number in the first byte, as Windows wants it. Windows takes only a
    // report of the full length of the device.
    uint8_t padded[OC_HID_MAX_REPORT + 1];
    const uint8_t *data = report;
    DWORD want = (DWORD)len;
    if (h->output_len > 0 && len < (size_t)h->output_len && (size_t)h->output_len <= sizeof(padded)) {
        memset(padded, 0, (size_t)h->output_len);
        memcpy(padded, report, len);
        data = padded;
        want = h->output_len;
    }

    EnterCriticalSection(&h->write_mu);
    OVERLAPPED op;
    memset(&op, 0, sizeof(op));
    op.hEvent = h->write_event;
    ResetEvent(op.hEvent);
    DWORD put = 0;
    DWORD error = ERROR_SUCCESS;
    if (!WriteFile(h->device, data, want, &put, &op)) {
        error = GetLastError();
        if (error == ERROR_IO_PENDING) {
            error = ERROR_SUCCESS;
            if (WaitForSingleObject(op.hEvent, OC_HID_WRITE_LIMIT_MS) != WAIT_OBJECT_0) {
                (void)CancelIoEx(h->device, &op);
                (void)GetOverlappedResult(h->device, &op, &put, TRUE);
                error = ERROR_TIMEOUT;
            } else if (!GetOverlappedResult(h->device, &op, &put, FALSE)) {
                error = GetLastError();
            }
        }
    }
    LeaveCriticalSection(&h->write_mu);

    if (error == ERROR_SUCCESS) return OC_HID_OK;
    if (is_gone_error(error)) {
        mark_disconnected(h);
        return OC_HID_ERR_DISCONN;
    }
    return OC_HID_ERR_IO;
}

// Returns >0 bytes copied, 0 timeout, OC_HID_ERR_DISCONN if gone, OC_HID_ERR_IO on error.
int64_t oc_hid_read_timeout(uint64_t handle_val, uint8_t *buf, size_t cap, uint64_t timeout_ms) {
    if (handle_val == 0 || !buf || cap == 0) return OC_HID_ERR_IO;
    oc_hid_handle_t *h = (oc_hid_handle_t *)(uintptr_t)handle_val;

    EnterCriticalSection(&h->mu);
    if (h->count == 0 && !h->disconnected && !h->closing && timeout_ms > 0) {
        ULONGLONG deadline = GetTickCount64() + timeout_ms;
        while (h->count == 0 && !h->disconnected && !h->closing) {
            ULONGLONG now = GetTickCount64();
            if (now >= deadline) break;
            ULONGLONG left = deadline - now;
            DWORD wait = left > 0x7FFFFFFFull ? 0x7FFFFFFFu : (DWORD)left;
            if (!SleepConditionVariableCS(&h->cv, &h->mu, wait) && GetLastError() == ERROR_TIMEOUT) break;
        }
    }

    if (h->count > 0) {
        oc_hid_packet_t *pkt = &h->queue[h->head];
        size_t n = pkt->len < cap ? pkt->len : cap;
        memcpy(buf, pkt->data, n);
        h->head = (h->head + 1) % OC_HID_QUEUE_CAP;
        h->count--;
        LeaveCriticalSection(&h->mu);
        return (int64_t)n;
    }

    int gone = h->disconnected || h->closing;
    LeaveCriticalSection(&h->mu);
    return gone ? OC_HID_ERR_DISCONN : OC_HID_TIMEOUT;
}

int64_t oc_hid_get_feature_report(uint64_t handle_val, uint8_t report_id, uint8_t *buf, size_t cap) {
    if (handle_val == 0 || !buf || cap == 0) return OC_HID_ERR_IO;
    oc_hid_handle_t *h = (oc_hid_handle_t *)(uintptr_t)handle_val;

    EnterCriticalSection(&h->mu);
    int gone = h->disconnected || h->closing;
    LeaveCriticalSection(&h->mu);
    if (gone) return OC_HID_ERR_DISCONN;

    // Windows wants a buffer of the full length of the feature reports of the device.
    uint8_t full[OC_HID_MAX_REPORT + 1];
    size_t want = h->feature_len > 0 ? (size_t)h->feature_len : cap;
    if (want > sizeof(full)) want = sizeof(full);
    memset(full, 0, want);
    full[0] = report_id;
    if (!HidD_GetFeature(h->device, full, (ULONG)want)) {
        DWORD e = GetLastError();
        return is_gone_error(e) ? OC_HID_ERR_DISCONN : OC_HID_ERR_IO;
    }
    // Windows gives the number of the report in the first byte. For a device with no numbers
    // macOS gives the report with no such byte, and the callers read that form.
    const uint8_t *data = full;
    if (report_id == 0 && want > 1) {
        data = full + 1;
        want -= 1;
    }
    size_t n = want < cap ? want : cap;
    memcpy(buf, data, n);
    return (int64_t)n;
}

void oc_hid_close(uint64_t handle_val) {
    if (handle_val == 0) return;
    oc_hid_handle_t *h = (oc_hid_handle_t *)(uintptr_t)handle_val;

    EnterCriticalSection(&h->mu);
    h->closing = 1;
    WakeAllConditionVariable(&h->cv);
    LeaveCriticalSection(&h->mu);

    (void)CancelIoEx(h->device, NULL);
    if (h->thread) {
        // The thread can be between its check and its read: stop that read also.
        while (WaitForSingleObject(h->thread, 50) == WAIT_TIMEOUT) {
            (void)CancelIoEx(h->device, NULL);
        }
        CloseHandle(h->thread);
    }
    CloseHandle(h->device);
    CloseHandle(h->read_event);
    CloseHandle(h->write_event);
    DeleteCriticalSection(&h->write_mu);
    DeleteCriticalSection(&h->mu);
    free(h);
}

// --- Sleep-aware clocks ------------------------------------------------------

// The time since the start of the computer in units of 100 ns, with no sleep time.
static ULONGLONG unbiased_100ns(void) {
    ULONGLONG t = 0;
    if (!QueryUnbiasedInterruptTime(&t)) return 0;
    return t;
}

// The same time with the sleep time. `QueryInterruptTime` is in Windows 10 and later, and not
// in `kernel32.lib`: thus the address comes from the library at run time.
static ULONGLONG biased_100ns(void) {
    static volatile LONG looked = 0;
    static void (WINAPI *query)(PULONGLONG) = NULL;
    if (!looked) {
        HMODULE lib = GetModuleHandleW(L"kernelbase.dll");
        if (lib) query = (void (WINAPI *)(PULONGLONG))(void *)GetProcAddress(lib, "QueryInterruptTime");
        InterlockedExchange(&looked, 1);
    }
    if (query) {
        ULONGLONG t = 0;
        query(&t);
        return t;
    }
    // An earlier Windows: the clock has no sleep time.
    return unbiased_100ns();
}

uint64_t oc_clock_uptime_ns(void) {
    return (uint64_t)unbiased_100ns() * 100ULL;
}

uint64_t oc_clock_monotonic_ns(void) {
    uint64_t with_sleep = (uint64_t)biased_100ns() * 100ULL;
    uint64_t awake = oc_clock_uptime_ns();
    // The two clocks are read one after the other. The time with sleep is never the smaller.
    return with_sleep < awake ? awake : with_sleep;
}

void oc_clock_sleep_ms(uint64_t ms) {
    while (ms > 0) {
        DWORD part = ms > 0x7FFFFFFFull ? 0x7FFFFFFFu : (DWORD)ms;
        Sleep(part);
        ms -= part;
    }
}
