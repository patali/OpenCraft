// Serial ports and TCP connections for the devices of OpenCraft that are not HID devices, on
// Windows. A stream is an entry of a table: a serial port (a handle with overlapped
// operations) or a socket of Winsock. The functions have the results of `stream_macos.c`.

// The C library of Microsoft gives a warning for the standard string functions.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <setupapi.h>
#include <cfgmgr32.h>

#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>

// Results that are not a stream and not a number of bytes.
#define OC_STREAM_ABSENT -1 // Nothing is at the address now.
#define OC_STREAM_BUSY   -2 // The port is there, and this process cannot have it.
#define OC_STREAM_GONE   -3 // The other end closed the stream, or the stream has an error.
#define OC_STREAM_ERR    -4 // Each other error. `err_out` gets the error code of Windows.

#define OC_STREAM_SLOTS    64
#define OC_STREAM_PATH_MAX 1024

#define OC_KIND_FREE   0
#define OC_KIND_SERIAL 1
#define OC_KIND_SOCKET 2

// The class of the device interfaces of the serial ports (GUID_DEVINTERFACE_COMPORT).
static const GUID OC_GUID_COMPORT = {
    0x86E0D1E0, 0x8089, 0x11D0, { 0x9C, 0xE4, 0x08, 0x00, 0x3E, 0x30, 0x1F, 0x73 }
};

typedef struct {
    int kind;
    HANDLE port;        // OC_KIND_SERIAL
    HANDLE read_event;  // OC_KIND_SERIAL: the event of the read operation
    HANDLE write_event; // OC_KIND_SERIAL: the event of the write operation
    DWORD read_limit;   // OC_KIND_SERIAL: the time limit that the port has now
    SOCKET sock;        // OC_KIND_SOCKET
} oc_stream_t;

static SRWLOCK g_lock = SRWLOCK_INIT;
static oc_stream_t g_streams[OC_STREAM_SLOTS];
static int g_winsock = 0;

static int winsock_ready(void) {
    AcquireSRWLockExclusive(&g_lock);
    if (!g_winsock) {
        WSADATA data;
        if (WSAStartup(MAKEWORD(2, 2), &data) == 0) g_winsock = 1;
    }
    int ok = g_winsock;
    ReleaseSRWLockExclusive(&g_lock);
    return ok;
}

// Put `stream` in the table. Returns its number, or -1 if the table is full.
static int64_t slot_put(const oc_stream_t *stream) {
    int64_t at = -1;
    AcquireSRWLockExclusive(&g_lock);
    for (int i = 0; i < OC_STREAM_SLOTS; i++) {
        if (g_streams[i].kind == OC_KIND_FREE) {
            g_streams[i] = *stream;
            at = i;
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
    return at;
}

// A copy of the entry `fd`. 0: the table has no such stream.
static int slot_get(int64_t fd, oc_stream_t *out) {
    if (fd < 0 || fd >= OC_STREAM_SLOTS) return 0;
    AcquireSRWLockShared(&g_lock);
    *out = g_streams[fd];
    ReleaseSRWLockShared(&g_lock);
    return out->kind != OC_KIND_FREE;
}

static void slot_set_read_limit(int64_t fd, DWORD limit) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_streams[fd].kind == OC_KIND_SERIAL) g_streams[fd].read_limit = limit;
    ReleaseSRWLockExclusive(&g_lock);
}

static DWORD limit_ms(uint64_t ms) {
    return ms > (uint64_t)(MAXDWORD - 2) ? (MAXDWORD - 2) : (DWORD)ms;
}

static int select_ms(SOCKET sock, int for_write, uint64_t ms) {
    fd_set set;
    FD_ZERO(&set);
    FD_SET(sock, &set);
    fd_set errors;
    FD_ZERO(&errors);
    FD_SET(sock, &errors);
    uint64_t capped = ms > (uint64_t)INT_MAX ? (uint64_t)INT_MAX : ms;
    struct timeval tv;
    tv.tv_sec = (long)(capped / 1000);
    tv.tv_usec = (long)((capped % 1000) * 1000);
    int n = select(0, for_write ? NULL : &set, for_write ? &set : NULL, &errors, &tv);
    if (n <= 0) return n;
    if (FD_ISSET(sock, &errors) && !FD_ISSET(sock, &set)) return -1;
    return 1;
}

// Copy `len` bytes of UTF-8 text to `out` as UTF-16 with a zero at the end. 0: the text has a
// zero byte in it, is empty, or is too long.
static int to_wide(const uint8_t *text, size_t len, wchar_t *out, size_t cap) {
    if (len == 0 || len >= cap || memchr(text, 0, len) != NULL) return 0;
    int n = MultiByteToWideChar(CP_UTF8, 0, (const char *)text, (int)len, out, (int)cap - 1);
    if (n <= 0) return 0;
    out[n] = L'\0';
    return 1;
}

static int has_text_no_case(const wchar_t *name, const wchar_t *text) {
    size_t n = wcslen(text);
    if (n == 0) return 1;
    for (const wchar_t *p = name; *p != L'\0'; p++) {
        if (_wcsnicmp(p, text, n) == 0) return 1;
    }
    return 0;
}

// The number in a port name such as `COM12`, or a large number for a different name.
static unsigned long port_number(const wchar_t *name) {
    if (_wcsnicmp(name, L"COM", 3) != 0) return ULONG_MAX;
    wchar_t *end = NULL;
    unsigned long n = wcstoul(name + 3, &end, 10);
    if (end == name + 3 || *end != L'\0') return ULONG_MAX;
    return n;
}

// 1: one of the names of the port has `want`. The names are the friendly name, the description
// of the bus, the identity of the device, and the identity of its parent. A USB device with
// more than one function has its serial number in the identity of the parent.
static int port_matches(HDEVINFO set, SP_DEVINFO_DATA *info, const wchar_t *want) {
    wchar_t text[OC_STREAM_PATH_MAX];
    DWORD type = 0;
    memset(text, 0, sizeof(text));
    if (SetupDiGetDeviceRegistryPropertyW(set, info, SPDRP_FRIENDLYNAME, &type, (PBYTE)text, sizeof(text) - sizeof(wchar_t), NULL)) {
        text[OC_STREAM_PATH_MAX - 1] = L'\0';
        if (has_text_no_case(text, want)) return 1;
    }
    memset(text, 0, sizeof(text));
    if (SetupDiGetDeviceRegistryPropertyW(set, info, SPDRP_DEVICEDESC, &type, (PBYTE)text, sizeof(text) - sizeof(wchar_t), NULL)) {
        text[OC_STREAM_PATH_MAX - 1] = L'\0';
        if (has_text_no_case(text, want)) return 1;
    }
    memset(text, 0, sizeof(text));
    if (SetupDiGetDeviceInstanceIdW(set, info, text, OC_STREAM_PATH_MAX - 1, NULL)) {
        if (has_text_no_case(text, want)) return 1;
    }
    DEVINST parent = 0;
    if (CM_Get_Parent(&parent, info->DevInst, 0) == CR_SUCCESS) {
        memset(text, 0, sizeof(text));
        if (CM_Get_Device_IDW(parent, text, OC_STREAM_PATH_MAX - 1, 0) == CR_SUCCESS) {
            if (has_text_no_case(text, want)) return 1;
        }
    }
    return 0;
}

// The name of the first serial port that has `text` in one of its names: see `port_matches`.
// The order is that of the port numbers. The comparison ignores upper case and lower case.
// Returns the length of the name in `out` (such as `COM5`), or 0 if the computer has no such
// port.
int64_t oc_stream_first_port(const uint8_t *text, size_t text_len, uint8_t *out, size_t out_cap) {
    wchar_t want[128];
    if (!to_wide(text, text_len, want, 128)) return 0;
    HDEVINFO set = SetupDiGetClassDevsW(&OC_GUID_COMPORT, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return 0;
    wchar_t best[64];
    best[0] = L'\0';
    unsigned long best_number = ULONG_MAX;
    SP_DEVINFO_DATA info;
    info.cbSize = sizeof(info);
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &info); i++) {
        HKEY key = SetupDiOpenDevRegKey(set, &info, DICS_FLAG_GLOBAL, 0, DIREG_DEV, KEY_READ);
        if (key == INVALID_HANDLE_VALUE) continue;
        wchar_t name[64];
        DWORD size = sizeof(name) - sizeof(wchar_t);
        DWORD type = 0;
        LSTATUS got = RegQueryValueExW(key, L"PortName", NULL, &type, (LPBYTE)name, &size);
        RegCloseKey(key);
        if (got != ERROR_SUCCESS || type != REG_SZ) continue;
        name[size / sizeof(wchar_t)] = L'\0';
        if (name[0] == L'\0' || !port_matches(set, &info, want)) continue;
        unsigned long number = port_number(name);
        if (best[0] == L'\0' || number < best_number) {
            wcsncpy(best, name, 63);
            best[63] = L'\0';
            best_number = number;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    if (best[0] == L'\0') return 0;
    int n = WideCharToMultiByte(CP_UTF8, 0, best, -1, NULL, 0, NULL, NULL);
    if (n <= 1 || (size_t)(n - 1) > out_cap) return 0;
    char name8[256];
    if (n > (int)sizeof(name8)) return 0;
    WideCharToMultiByte(CP_UTF8, 0, best, -1, name8, (int)sizeof(name8), NULL, NULL);
    memcpy(out, name8, (size_t)(n - 1));
    return n - 1;
}

// Open the serial port `path` (such as `COM5`) for this process only, and set it to 115200
// baud with 8 data bits and no control of the flow. The bytes that the port holds from an
// earlier program are dropped. Returns the stream, or one of the results above.
int64_t oc_stream_open_serial(const uint8_t *path, size_t path_len, int32_t *err_out) {
    if (err_out) *err_out = 0;
    wchar_t given[OC_STREAM_PATH_MAX];
    if (!to_wide(path, path_len, given, OC_STREAM_PATH_MAX - 8)) {
        if (err_out) *err_out = (int32_t)ERROR_INVALID_PARAMETER;
        return OC_STREAM_ERR;
    }
    // `COM10` and higher open only with the prefix of the device names.
    wchar_t name[OC_STREAM_PATH_MAX];
    if (given[0] == L'\\') {
        wcscpy(name, given);
    } else {
        wcscpy(name, L"\\\\.\\");
        wcscat(name, given);
    }
    HANDLE port = CreateFileW(name, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
    if (port == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND || e == ERROR_DEVICE_NOT_CONNECTED || e == ERROR_BAD_UNIT) {
            return OC_STREAM_ABSENT;
        }
        if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION || e == ERROR_BUSY) return OC_STREAM_BUSY;
        if (err_out) *err_out = (int32_t)e;
        return OC_STREAM_ERR;
    }
    DCB settings;
    memset(&settings, 0, sizeof(settings));
    settings.DCBlength = sizeof(settings);
    if (!GetCommState(port, &settings)) {
        // A file that is not a serial port.
        if (err_out) *err_out = (int32_t)GetLastError();
        CloseHandle(port);
        return OC_STREAM_ERR;
    }
    settings.BaudRate = CBR_115200;
    settings.ByteSize = 8;
    settings.Parity = NOPARITY;
    settings.StopBits = ONESTOPBIT;
    settings.fBinary = TRUE;
    settings.fParity = FALSE;
    settings.fOutxCtsFlow = FALSE;
    settings.fOutxDsrFlow = FALSE;
    settings.fDsrSensitivity = FALSE;
    settings.fOutX = FALSE;
    settings.fInX = FALSE;
    settings.fNull = FALSE;
    settings.fErrorChar = FALSE;
    settings.fAbortOnError = FALSE;
    // DTR tells a USB device that a program listens: the device sends only then. RTS stays
    // off. Windows changes the two lines one after the other, and a device with the USB
    // serial port of the Arduino core for the ESP32 reads one order of such changes as the
    // command to start its loader. With RTS always off, that order cannot occur.
    settings.fDtrControl = DTR_CONTROL_ENABLE;
    settings.fRtsControl = RTS_CONTROL_DISABLE;
    if (!SetCommState(port, &settings)) {
        if (err_out) *err_out = (int32_t)GetLastError();
        CloseHandle(port);
        return OC_STREAM_ERR;
    }
    (void)SetupComm(port, 65536, 65536);
    (void)PurgeComm(port, PURGE_RXCLEAR | PURGE_TXCLEAR | PURGE_RXABORT | PURGE_TXABORT);

    oc_stream_t stream;
    memset(&stream, 0, sizeof(stream));
    stream.kind = OC_KIND_SERIAL;
    stream.port = port;
    stream.sock = INVALID_SOCKET;
    stream.read_limit = MAXDWORD;
    stream.read_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    stream.write_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    int64_t fd = (stream.read_event && stream.write_event) ? slot_put(&stream) : -1;
    if (fd < 0) {
        if (stream.read_event) CloseHandle(stream.read_event);
        if (stream.write_event) CloseHandle(stream.write_event);
        CloseHandle(port);
        if (err_out) *err_out = (int32_t)ERROR_TOO_MANY_OPEN_FILES;
        return OC_STREAM_ERR;
    }
    return fd;
}

static void socket_setup(SOCKET sock) {
    u_long no_block = 1;
    (void)ioctlsocket(sock, FIONBIO, &no_block);
    (void)SetHandleInformation((HANDLE)sock, HANDLE_FLAG_INHERIT, 0);
}

static int64_t socket_slot(SOCKET sock) {
    oc_stream_t stream;
    memset(&stream, 0, sizeof(stream));
    stream.kind = OC_KIND_SOCKET;
    stream.sock = sock;
    int64_t fd = slot_put(&stream);
    if (fd < 0) closesocket(sock);
    return fd;
}

// Connect to the TCP port `port` of `host` and wait at most `timeout_ms`. Returns the stream,
// `OC_STREAM_ABSENT` if nothing listens at the address now, or `OC_STREAM_ERR`.
int64_t oc_stream_connect_tcp(const uint8_t *host, size_t host_len, uint16_t port, uint64_t timeout_ms, int32_t *err_out) {
    if (err_out) *err_out = 0;
    char name[256];
    if (host_len == 0 || host_len >= sizeof(name) || memchr(host, 0, host_len) != NULL) {
        if (err_out) *err_out = (int32_t)WSAEINVAL;
        return OC_STREAM_ERR;
    }
    memcpy(name, host, host_len);
    name[host_len] = '\0';
    if (!winsock_ready()) {
        if (err_out) *err_out = (int32_t)WSANOTINITIALISED;
        return OC_STREAM_ERR;
    }
    char service[8];
    snprintf(service, sizeof(service), "%u", (unsigned)port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *list = NULL;
    if (getaddrinfo(name, service, &hints, &list) != 0 || list == NULL) {
        return OC_STREAM_ABSENT;
    }
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)limit_ms(timeout_ms);
    int64_t result = OC_STREAM_ABSENT;
    for (struct addrinfo *ai = list; ai != NULL; ai = ai->ai_next) {
        SOCKET sock = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (sock == INVALID_SOCKET) continue;
        socket_setup(sock);
        int connected = connect(sock, ai->ai_addr, (int)ai->ai_addrlen) == 0;
        if (!connected && WSAGetLastError() == WSAEWOULDBLOCK) {
            ULONGLONG now = GetTickCount64();
            if (now < deadline && select_ms(sock, 1, deadline - now) > 0) {
                int so_error = 0;
                int so_len = sizeof(so_error);
                if (getsockopt(sock, SOL_SOCKET, SO_ERROR, (char *)&so_error, &so_len) == 0 && so_error == 0) {
                    connected = 1;
                }
            }
        }
        if (!connected) {
            closesocket(sock);
            continue;
        }
        // A report is small, and the device must get it immediately.
        BOOL on = TRUE;
        (void)setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, (const char *)&on, sizeof(on));
        result = socket_slot(sock);
        if (result < 0) {
            if (err_out) *err_out = (int32_t)ERROR_TOO_MANY_OPEN_FILES;
            result = OC_STREAM_ERR;
        }
        break;
    }
    freeaddrinfo(list);
    return result;
}

static int64_t serial_read(int64_t fd, const oc_stream_t *stream, uint8_t *buf, size_t cap, uint64_t timeout_ms) {
    // With these values a read returns at once with the bytes that are there. With no byte, it
    // waits for the first byte, and at most the constant.
    DWORD limit = limit_ms(timeout_ms);
    if (limit == 0) limit = 1;
    if (limit != stream->read_limit) {
        COMMTIMEOUTS limits;
        memset(&limits, 0, sizeof(limits));
        limits.ReadIntervalTimeout = MAXDWORD;
        limits.ReadTotalTimeoutMultiplier = MAXDWORD;
        limits.ReadTotalTimeoutConstant = limit;
        if (!SetCommTimeouts(stream->port, &limits)) return OC_STREAM_GONE;
        slot_set_read_limit(fd, limit);
    }
    OVERLAPPED op;
    memset(&op, 0, sizeof(op));
    op.hEvent = stream->read_event;
    ResetEvent(op.hEvent);
    DWORD want = cap > 65536 ? 65536 : (DWORD)cap;
    DWORD got = 0;
    ULONGLONG start = GetTickCount64();
    if (!ReadFile(stream->port, buf, want, &got, &op)) {
        if (GetLastError() != ERROR_IO_PENDING) return OC_STREAM_GONE;
        // The port ends the read at its time limit. The second limit is for a driver that does
        // not do so.
        int stopped = 0;
        if (WaitForSingleObject(op.hEvent, limit + 2000) != WAIT_OBJECT_0) {
            (void)CancelIoEx(stream->port, &op);
            stopped = 1;
        }
        if (!GetOverlappedResult(stream->port, &op, &got, TRUE)) {
            // Only a read that this function stopped is a time limit. A driver also ends a read
            // in this way when the device goes away.
            return (stopped && GetLastError() == ERROR_OPERATION_ABORTED) ? 0 : OC_STREAM_GONE;
        }
    }
    if (got == 0) {
        // A read with no byte that came back before its time limit: some drivers do that for a
        // device that is gone. The caller reads again immediately, thus without the wait below
        // it would use a full processor.
        ULONGLONG spent = GetTickCount64() - start;
        if (spent + 5 < (ULONGLONG)limit) {
            DWORD errors = 0;
            COMSTAT state;
            if (!ClearCommError(stream->port, &errors, &state)) return OC_STREAM_GONE;
            ULONGLONG left = (ULONGLONG)limit - spent;
            Sleep(left > 50 ? 50 : (DWORD)left);
        }
    }
    return (int64_t)got;
}

static int32_t serial_write(const oc_stream_t *stream, const uint8_t *data, size_t len, uint64_t timeout_ms) {
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)limit_ms(timeout_ms);
    while (len > 0) {
        OVERLAPPED op;
        memset(&op, 0, sizeof(op));
        op.hEvent = stream->write_event;
        ResetEvent(op.hEvent);
        DWORD want = len > 65536 ? 65536 : (DWORD)len;
        DWORD put = 0;
        if (!WriteFile(stream->port, data, want, &put, &op)) {
            if (GetLastError() != ERROR_IO_PENDING) return OC_STREAM_GONE;
            ULONGLONG now = GetTickCount64();
            DWORD left = now < deadline ? (DWORD)(deadline - now) : 0;
            if (WaitForSingleObject(op.hEvent, left) != WAIT_OBJECT_0) {
                (void)CancelIoEx(stream->port, &op);
                (void)GetOverlappedResult(stream->port, &op, &put, TRUE);
                return OC_STREAM_GONE;
            }
            if (!GetOverlappedResult(stream->port, &op, &put, FALSE)) return OC_STREAM_GONE;
        }
        if (put == 0) {
            if (GetTickCount64() >= deadline) return OC_STREAM_GONE;
            Sleep(1);
            continue;
        }
        data += put;
        len -= put;
    }
    return 0;
}

// Read at most `cap` bytes and wait at most `timeout_ms` for the first byte. Returns the
// number of bytes, 0 if the time limit expired with no byte, or `OC_STREAM_GONE`.
int64_t oc_stream_read(int64_t fd, uint8_t *buf, size_t cap, uint64_t timeout_ms) {
    oc_stream_t stream;
    if (cap == 0 || !slot_get(fd, &stream)) return OC_STREAM_GONE;
    if (stream.kind == OC_KIND_SERIAL) return serial_read(fd, &stream, buf, cap, timeout_ms);
    int ready = select_ms(stream.sock, 0, timeout_ms);
    if (ready == 0) return 0;
    if (ready < 0) return OC_STREAM_GONE;
    int want = cap > (size_t)INT_MAX ? INT_MAX : (int)cap;
    int n = recv(stream.sock, (char *)buf, want, 0);
    if (n > 0) return (int64_t)n;
    // `select` told that the stream is ready. A read of no byte then means that the other end
    // is gone.
    if (n == 0) return OC_STREAM_GONE;
    return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : OC_STREAM_GONE;
}

// Write all of `data`. A stream that takes no byte for `timeout_ms` counts as gone.
// Returns 0, or `OC_STREAM_GONE`.
int32_t oc_stream_write(int64_t fd, const uint8_t *data, size_t len, uint64_t timeout_ms) {
    oc_stream_t stream;
    if (!slot_get(fd, &stream)) return OC_STREAM_GONE;
    if (stream.kind == OC_KIND_SERIAL) return serial_write(&stream, data, len, timeout_ms);
    ULONGLONG deadline = GetTickCount64() + (ULONGLONG)limit_ms(timeout_ms);
    while (len > 0) {
        int want = len > (size_t)INT_MAX ? INT_MAX : (int)len;
        int n = send(stream.sock, (const char *)data, want, 0);
        if (n > 0) {
            data += n;
            len -= (size_t)n;
            continue;
        }
        if (n < 0 && WSAGetLastError() == WSAEWOULDBLOCK) {
            ULONGLONG now = GetTickCount64();
            if (now >= deadline) return OC_STREAM_GONE;
            (void)select_ms(stream.sock, 1, deadline - now);
            continue;
        }
        return OC_STREAM_GONE;
    }
    return 0;
}

void oc_stream_close(int64_t fd) {
    if (fd < 0 || fd >= OC_STREAM_SLOTS) return;
    AcquireSRWLockExclusive(&g_lock);
    oc_stream_t stream = g_streams[fd];
    memset(&g_streams[fd], 0, sizeof(g_streams[fd]));
    ReleaseSRWLockExclusive(&g_lock);
    if (stream.kind == OC_KIND_SERIAL) {
        (void)CancelIoEx(stream.port, NULL);
        CloseHandle(stream.port);
        CloseHandle(stream.read_event);
        CloseHandle(stream.write_event);
    } else if (stream.kind == OC_KIND_SOCKET) {
        closesocket(stream.sock);
    }
}

// --- For the tests -----------------------------------------------------------------------

// Windows has no pseudo-terminal that is a serial port. The tests with one do not run there.
int64_t oc_stream_test_pty(uint8_t *path_out, size_t cap, int32_t *len_out) {
    (void)path_out;
    (void)cap;
    if (len_out) *len_out = 0;
    return OC_STREAM_ERR;
}

// Listen on a TCP port of the loopback interface that the system selects. The port number
// goes to `port_out`. Returns the stream of the listener, or a negative value.
int64_t oc_stream_test_listen(int32_t *port_out) {
    if (port_out) *port_out = 0;
    if (!winsock_ready()) return OC_STREAM_ERR;
    SOCKET sock = socket(AF_INET, SOCK_STREAM, 0);
    if (sock == INVALID_SOCKET) return OC_STREAM_ERR;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    int len = sizeof(addr);
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr)) != 0 || listen(sock, 4) != 0 ||
        getsockname(sock, (struct sockaddr *)&addr, &len) != 0) {
        closesocket(sock);
        return OC_STREAM_ERR;
    }
    if (port_out) *port_out = (int32_t)ntohs(addr.sin_port);
    int64_t fd = socket_slot(sock);
    return fd < 0 ? OC_STREAM_ERR : fd;
}

// Accept one connection on the listener `fd` and wait at most `timeout_ms`. Returns the stream
// of the connection, or a negative value.
int64_t oc_stream_test_accept(int64_t fd, uint64_t timeout_ms) {
    oc_stream_t listener;
    if (!slot_get(fd, &listener) || listener.kind != OC_KIND_SOCKET) return OC_STREAM_ERR;
    if (select_ms(listener.sock, 0, timeout_ms) <= 0) return OC_STREAM_ABSENT;
    SOCKET conn = accept(listener.sock, NULL, NULL);
    if (conn == INVALID_SOCKET) return OC_STREAM_ERR;
    socket_setup(conn);
    int64_t out = socket_slot(conn);
    return out < 0 ? OC_STREAM_ERR : out;
}
