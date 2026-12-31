// Minimal Windows native system shim for OpenCraft (`oc.sys`).
// Pure C with the functions of Win32 and the C bindings of COM. It has the same functions and
// the same results as `sys_macos.c`.
//
// The names of the keys are those of macOS, as the profiles have them:
//   ctrl -> Ctrl, alt -> Alt, shift -> Shift, cmd -> the Windows key. Windows has no fn key.

// The C library of Microsoft gives a warning for the standard string functions.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <commdlg.h>
#include <mmsystem.h>
#include <tlhelp32.h>
#include <powrprof.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <wchar.h>
#include <wctype.h>

// Error codes mapped to oc.actions.SysError.
#define OC_SYS_OK                0
#define OC_SYS_ERR_NOT_SUPPORTED -1
#define OC_SYS_ERR_NO_VOLUME     -2
#define OC_SYS_ERR_NO_INPUT_MUTE -3
#define OC_SYS_ERR_NOT_RUNNING   -4
#define OC_SYS_ERR_SLEEP_DENIED  -5
#define OC_SYS_ERR_IO            -6

// Modifier bitmask passed from Blood (matches active_modifiers order).
#define MOD_BIT_CTRL        (1u << 0)
#define MOD_BIT_RIGHT_CTRL  (1u << 1)
#define MOD_BIT_ALT         (1u << 2)
#define MOD_BIT_RIGHT_ALT   (1u << 3)
#define MOD_BIT_SHIFT       (1u << 4)
#define MOD_BIT_RIGHT_SHIFT (1u << 5)
#define MOD_BIT_CMD         (1u << 6)
#define MOD_BIT_RIGHT_CMD   (1u << 7)
#define MOD_BIT_FN          (1u << 8)

#define OC_PATH_MAX 2048

typedef struct {
    uint32_t bit;
    WORD vk;
} oc_mod_spec_t;

static const oc_mod_spec_t OC_MODS[8] = {
    { MOD_BIT_CTRL,        VK_LCONTROL },
    { MOD_BIT_RIGHT_CTRL,  VK_RCONTROL },
    { MOD_BIT_ALT,         VK_LMENU },
    { MOD_BIT_RIGHT_ALT,   VK_RMENU },
    { MOD_BIT_SHIFT,       VK_LSHIFT },
    { MOD_BIT_RIGHT_SHIFT, VK_RSHIFT },
    { MOD_BIT_CMD,         VK_LWIN },
    { MOD_BIT_RIGHT_CMD,   VK_RWIN },
};

// --- Text between UTF-8 and UTF-16 ------------------------------------------

// A copy of `len` bytes of UTF-8 text as UTF-16 with a zero at the end. The caller frees it.
static wchar_t *wide_dup(const uint8_t *ptr, size_t len) {
    if (len > 0x3FFFFFFF) return NULL;
    int need = len > 0 ? MultiByteToWideChar(CP_UTF8, 0, (const char *)ptr, (int)len, NULL, 0) : 0;
    if (need < 0) need = 0;
    wchar_t *out = (wchar_t *)malloc(((size_t)need + 1) * sizeof(wchar_t));
    if (!out) return NULL;
    if (need > 0) MultiByteToWideChar(CP_UTF8, 0, (const char *)ptr, (int)len, out, need);
    out[need] = L'\0';
    return out;
}

// As `wide_dup`, for a path of a file. OpenCraft joins the parts of a path with `/`. The
// kernel accepts that, but the shell and the sound player do not always. Thus a path that starts
// with a drive (`C:/`) or with two slashes gets `\` between its parts. A URL does not change.
static wchar_t *path_dup(const uint8_t *ptr, size_t len) {
    wchar_t *path = wide_dup(ptr, len);
    if (!path) return NULL;
    int drive = iswalpha(path[0]) && path[1] == L':' && (path[2] == L'/' || path[2] == L'\\');
    int share = (path[0] == L'/' || path[0] == L'\\') && (path[1] == L'/' || path[1] == L'\\');
    if (drive || share) {
        for (wchar_t *p = path; *p != L'\0'; p++) {
            if (*p == L'/') *p = L'\\';
        }
    }
    return path;
}

// Write `text` as UTF-8 with no zero at the end. Returns the number of bytes, or -1 if it does
// not go in `cap` bytes.
static int64_t utf8_out(const wchar_t *text, uint8_t *buf, size_t cap) {
    int len = (int)wcslen(text);
    if (len == 0) return 0;
    int need = WideCharToMultiByte(CP_UTF8, 0, text, len, NULL, 0, NULL, NULL);
    if (need <= 0 || (size_t)need > cap) return -1;
    WideCharToMultiByte(CP_UTF8, 0, text, len, (char *)buf, need, NULL, NULL);
    return (int64_t)need;
}

static const wchar_t *base_name(const wchar_t *path) {
    const wchar_t *base = path;
    for (const wchar_t *p = path; *p != L'\0'; p++) {
        if (*p == L'\\' || *p == L'/') base = p + 1;
    }
    return base;
}

// Compare with no difference between upper case and lower case, and between `/` and `\`.
static int path_eq_ci(const wchar_t *a, const wchar_t *b) {
    while (*a && *b) {
        wchar_t ca = *a == L'/' ? L'\\' : towlower(*a);
        wchar_t cb = *b == L'/' ? L'\\' : towlower(*b);
        if (ca != cb) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

// The path of the program file of the process `pid`. 0: the process does not permit it.
static int process_image_path(DWORD pid, wchar_t *out, DWORD cap) {
    out[0] = L'\0';
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return 0;
    DWORD size = cap;
    BOOL ok = QueryFullProcessImageNameW(proc, 0, out, &size);
    CloseHandle(proc);
    if (!ok) out[0] = L'\0';
    return ok ? 1 : 0;
}

// The first visible top window of this process that has no owner, or NULL.
static BOOL CALLBACK find_own_window_cb(HWND hwnd, LPARAM lp) {
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == GetCurrentProcessId() && IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == NULL) {
        *(HWND *)lp = hwnd;
        return FALSE;
    }
    return TRUE;
}

static HWND own_window(void) {
    HWND found = NULL;
    EnumWindows(find_own_window_cb, (LPARAM)&found);
    return found;
}

// --- WallClock ---------------------------------------------------------------

void oc_sys_local_time(int32_t *out7) {
    if (!out7) return;
    SYSTEMTIME now;
    GetLocalTime(&now);
    out7[0] = now.wYear;
    out7[1] = now.wMonth;
    out7[2] = now.wDay;
    out7[3] = now.wDayOfWeek;
    out7[4] = now.wHour;
    out7[5] = now.wMinute;
    out7[6] = now.wSecond;
}

// --- Permission to send keys -------------------------------------------------

// Windows asks for no permission. A program with higher rights does not get the keys of a
// program with lower rights: that is a limit of Windows, and no setting changes it.
int32_t oc_sys_can_send_keys(void) {
    return 1;
}

void oc_sys_ask_to_send_keys(void) {
}

// --- Hotkeys (SendInput) -----------------------------------------------------

// The virtual key of Windows for a key code of macOS (ANSI US layout): the Blood side has
// one table for the names of the keys, and its values are the key codes of macOS.
static WORD vk_of_mac_keycode(int32_t keycode) {
    switch (keycode) {
        case 0: return 'A';
        case 1: return 'S';
        case 2: return 'D';
        case 3: return 'F';
        case 4: return 'H';
        case 5: return 'G';
        case 6: return 'Z';
        case 7: return 'X';
        case 8: return 'C';
        case 9: return 'V';
        case 11: return 'B';
        case 12: return 'Q';
        case 13: return 'W';
        case 14: return 'E';
        case 15: return 'R';
        case 16: return 'Y';
        case 17: return 'T';
        case 18: return '1';
        case 19: return '2';
        case 20: return '3';
        case 21: return '4';
        case 22: return '6';
        case 23: return '5';
        case 24: return VK_OEM_PLUS;
        case 25: return '9';
        case 26: return '7';
        case 27: return VK_OEM_MINUS;
        case 28: return '8';
        case 29: return '0';
        case 30: return VK_OEM_6;
        case 31: return 'O';
        case 32: return 'U';
        case 33: return VK_OEM_4;
        case 34: return 'I';
        case 35: return 'P';
        case 36: return VK_RETURN;
        case 37: return 'L';
        case 38: return 'J';
        case 39: return VK_OEM_7;
        case 40: return 'K';
        case 41: return VK_OEM_1;
        case 42: return VK_OEM_5;
        case 43: return VK_OEM_COMMA;
        case 44: return VK_OEM_2;
        case 45: return 'N';
        case 46: return 'M';
        case 47: return VK_OEM_PERIOD;
        case 48: return VK_TAB;
        case 49: return VK_SPACE;
        case 50: return VK_OEM_3;
        case 51: return VK_BACK;
        case 53: return VK_ESCAPE;
        case 64: return VK_F17;
        case 79: return VK_F18;
        case 80: return VK_F19;
        case 90: return VK_F20;
        case 96: return VK_F5;
        case 97: return VK_F6;
        case 98: return VK_F7;
        case 99: return VK_F3;
        case 100: return VK_F8;
        case 101: return VK_F9;
        case 103: return VK_F11;
        case 105: return VK_F13;
        case 106: return VK_F16;
        case 107: return VK_F14;
        case 109: return VK_F10;
        case 111: return VK_F12;
        case 113: return VK_F15;
        case 115: return VK_HOME;
        case 116: return VK_PRIOR;
        case 117: return VK_DELETE;
        case 118: return VK_F4;
        case 119: return VK_END;
        case 120: return VK_F2;
        case 121: return VK_NEXT;
        case 122: return VK_F1;
        case 123: return VK_LEFT;
        case 124: return VK_RIGHT;
        case 125: return VK_DOWN;
        case 126: return VK_UP;
        default: return 0;
    }
}

static int vk_is_extended(WORD vk) {
    switch (vk) {
        case VK_RCONTROL:
        case VK_RMENU:
        case VK_LWIN:
        case VK_RWIN:
        case VK_HOME:
        case VK_END:
        case VK_PRIOR:
        case VK_NEXT:
        case VK_INSERT:
        case VK_DELETE:
        case VK_LEFT:
        case VK_RIGHT:
        case VK_UP:
        case VK_DOWN:
            return 1;
        default:
            return 0;
    }
}

static void fill_key(INPUT *in, WORD vk, int down) {
    memset(in, 0, sizeof(*in));
    in->type = INPUT_KEYBOARD;
    in->ki.wVk = vk;
    in->ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in->ki.dwFlags = (down ? 0 : KEYEVENTF_KEYUP) | (vk_is_extended(vk) ? KEYEVENTF_EXTENDEDKEY : 0);
}

static int32_t send_inputs(INPUT *inputs, UINT count) {
    if (count == 0) return OC_SYS_OK;
    return SendInput(count, inputs, sizeof(INPUT)) == count ? OC_SYS_OK : OC_SYS_ERR_IO;
}

static int32_t post_vk_edge(uint32_t mod_mask, WORD vk, int has_key, int down) {
    WORD mods[8];
    UINT n_mods = 0;
    for (size_t i = 0; i < 8; i++) {
        if (mod_mask & OC_MODS[i].bit) mods[n_mods++] = OC_MODS[i].vk;
    }
    if (n_mods == 0 && !has_key) return OC_SYS_ERR_NOT_SUPPORTED;

    INPUT inputs[9];
    UINT n = 0;
    if (down) {
        for (UINT i = 0; i < n_mods; i++) fill_key(&inputs[n++], mods[i], 1);
        if (has_key) fill_key(&inputs[n++], vk, 1);
    } else {
        if (has_key) fill_key(&inputs[n++], vk, 0);
        for (UINT i = n_mods; i > 0; i--) fill_key(&inputs[n++], mods[i - 1], 0);
    }
    return send_inputs(inputs, n);
}

static int32_t post_hotkey_edge(uint32_t mod_mask, int32_t keycode, int down) {
    WORD vk = 0;
    if (keycode >= 0) {
        vk = vk_of_mac_keycode(keycode);
        if (vk == 0) return OC_SYS_ERR_NOT_SUPPORTED;
    }
    // Windows has no fn key. A hotkey that is only fn does nothing.
    return post_vk_edge(mod_mask & ~MOD_BIT_FN, vk, keycode >= 0, down);
}

static int32_t send_vk_chord(uint32_t mod_mask, WORD vk) {
    int32_t rc = post_vk_edge(mod_mask, vk, 1, 1);
    if (rc != OC_SYS_OK) return rc;
    return post_vk_edge(mod_mask, vk, 1, 0);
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

// --- Text (SendInput with Unicode, and the clipboard) ------------------------

int32_t oc_sys_type_text(const uint8_t *utf8, size_t len) {
    if (!utf8 || len == 0) return OC_SYS_OK;
    wchar_t *units = wide_dup(utf8, len);
    if (!units) return OC_SYS_ERR_IO;
    size_t total = wcslen(units);
    int32_t rc = OC_SYS_OK;
    size_t start = 0;
    while (start < total && rc == OC_SYS_OK) {
        INPUT inputs[40];
        UINT n = 0;
        while (start < total && n + 2 <= 40) {
            wchar_t unit = units[start++];
            // A new line in the text is the Enter key.
            if (unit == L'\r') continue;
            if (unit == L'\n') {
                fill_key(&inputs[n++], VK_RETURN, 1);
                fill_key(&inputs[n++], VK_RETURN, 0);
                continue;
            }
            for (int down = 1; down >= 0; down--) {
                memset(&inputs[n], 0, sizeof(INPUT));
                inputs[n].type = INPUT_KEYBOARD;
                inputs[n].ki.wScan = unit;
                inputs[n].ki.dwFlags = KEYEVENTF_UNICODE | (down ? 0 : KEYEVENTF_KEYUP);
                n++;
            }
        }
        rc = send_inputs(inputs, n);
    }
    free(units);
    return rc;
}

static SRWLOCK g_paste_lock = SRWLOCK_INIT;

static int open_clipboard_retry(void) {
    for (int i = 0; i < 20; i++) {
        if (OpenClipboard(NULL)) return 1;
        Sleep(10);
    }
    return 0;
}

// Put `text` on the clipboard as Unicode text. 0: the clipboard did not take it.
static int clipboard_set_text(const wchar_t *text) {
    size_t bytes = (wcslen(text) + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) return 0;
    void *dst = GlobalLock(mem);
    if (!dst) {
        GlobalFree(mem);
        return 0;
    }
    memcpy(dst, text, bytes);
    GlobalUnlock(mem);
    if (!open_clipboard_retry()) {
        GlobalFree(mem);
        return 0;
    }
    EmptyClipboard();
    int ok = SetClipboardData(CF_UNICODETEXT, mem) != NULL;
    CloseClipboard();
    if (!ok) GlobalFree(mem);
    return ok;
}

// A copy of the Unicode text on the clipboard, or NULL if it has none. The caller frees it.
static wchar_t *clipboard_get_text(void) {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !open_clipboard_retry()) return NULL;
    wchar_t *copy = NULL;
    HANDLE data = GetClipboardData(CF_UNICODETEXT);
    if (data) {
        const wchar_t *src = (const wchar_t *)GlobalLock(data);
        if (src) {
            copy = _wcsdup(src);
            GlobalUnlock(data);
        }
    }
    CloseClipboard();
    return copy;
}

// Put the text on the clipboard, send Ctrl+V, and put the earlier text back. Only the text of
// the earlier content comes back: an image or a file on the clipboard is lost.
int32_t oc_sys_paste_text(const uint8_t *utf8, size_t len) {
    wchar_t *text = wide_dup(utf8, len);
    if (!text) return OC_SYS_ERR_IO;
    AcquireSRWLockExclusive(&g_paste_lock);
    wchar_t *saved = clipboard_get_text();
    int32_t rc = OC_SYS_ERR_IO;
    if (clipboard_set_text(text)) {
        DWORD written = GetClipboardSequenceNumber();
        rc = send_vk_chord(MOD_BIT_CTRL, 'V');
        Sleep(300);
        // A different program changed the clipboard in this time: its content stays.
        if (GetClipboardSequenceNumber() == written) {
            if (saved) {
                (void)clipboard_set_text(saved);
            } else if (open_clipboard_retry()) {
                EmptyClipboard();
                CloseClipboard();
            }
        }
    }
    free(saved);
    ReleaseSRWLockExclusive(&g_paste_lock);
    free(text);
    return rc;
}

// --- Media keys --------------------------------------------------------------

// `nx_key_type` is the key type of macOS that the Blood side sends.
int32_t oc_sys_media_key(int32_t nx_key_type) {
    WORD vk = 0;
    switch (nx_key_type) {
        case 0: vk = VK_VOLUME_UP; break;
        case 1: vk = VK_VOLUME_DOWN; break;
        case 7: vk = VK_VOLUME_MUTE; break;
        case 16: vk = VK_MEDIA_PLAY_PAUSE; break;
        case 17: vk = VK_MEDIA_NEXT_TRACK; break;
        case 18: vk = VK_MEDIA_PREV_TRACK; break;
        case 19:
        case 20: {
            // Windows has no key for these two. The front window gets the command.
            HWND front = GetForegroundWindow();
            if (!front) return OC_SYS_ERR_NOT_SUPPORTED;
            LPARAM command = (LPARAM)(nx_key_type == 19 ? APPCOMMAND_MEDIA_FAST_FORWARD : APPCOMMAND_MEDIA_REWIND) << 16;
            return PostMessageW(front, WM_APPCOMMAND, (WPARAM)front, command) ? OC_SYS_OK : OC_SYS_ERR_IO;
        }
        default: return OC_SYS_ERR_NOT_SUPPORTED;
    }
    INPUT inputs[2];
    fill_key(&inputs[0], vk, 1);
    fill_key(&inputs[1], vk, 0);
    inputs[0].ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    inputs[1].ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    return send_inputs(inputs, 2);
}

// --- Mouse (SendInput) -------------------------------------------------------

static void mouse_btn_flags(int32_t btn, DWORD *down, DWORD *up) {
    if (btn == 1) {
        *down = MOUSEEVENTF_RIGHTDOWN;
        *up = MOUSEEVENTF_RIGHTUP;
    } else if (btn == 2) {
        *down = MOUSEEVENTF_MIDDLEDOWN;
        *up = MOUSEEVENTF_MIDDLEUP;
    } else {
        *down = MOUSEEVENTF_LEFTDOWN;
        *up = MOUSEEVENTF_LEFTUP;
    }
}

static void fill_mouse(INPUT *in, DWORD flags, DWORD data) {
    memset(in, 0, sizeof(*in));
    in->type = INPUT_MOUSE;
    in->mi.dwFlags = flags;
    in->mi.mouseData = data;
}

int32_t oc_sys_mouse_click(int32_t button, int32_t count) {
    if (count < 1 || count > 2) return OC_SYS_ERR_NOT_SUPPORTED;
    DWORD down, up;
    mouse_btn_flags(button, &down, &up);
    INPUT inputs[4];
    UINT n = 0;
    for (int32_t c = 0; c < count; c++) {
        fill_mouse(&inputs[n++], down, 0);
        fill_mouse(&inputs[n++], up, 0);
    }
    return send_inputs(inputs, n);
}

int32_t oc_sys_mouse_move(int32_t x, int32_t y, int32_t relative) {
    POINT target = { x, y };
    if (relative) {
        POINT cur;
        if (!GetCursorPos(&cur)) return OC_SYS_ERR_IO;
        target.x += cur.x;
        target.y += cur.y;
    }
    return SetCursorPos(target.x, target.y) ? OC_SYS_OK : OC_SYS_ERR_IO;
}

// A positive `y` moves the content up, and a positive `x` moves it to the left, as on macOS.
int32_t oc_sys_mouse_scroll(int32_t x, int32_t y) {
    INPUT inputs[2];
    UINT n = 0;
    if (y != 0) fill_mouse(&inputs[n++], MOUSEEVENTF_WHEEL, (DWORD)(y * WHEEL_DELTA));
    if (x != 0) fill_mouse(&inputs[n++], MOUSEEVENTF_HWHEEL, (DWORD)(-x * WHEEL_DELTA));
    return send_inputs(inputs, n);
}

int32_t oc_sys_mouse_drag(int32_t button, int32_t x, int32_t y) {
    POINT start;
    if (!GetCursorPos(&start)) return OC_SYS_ERR_IO;
    DWORD down, up;
    mouse_btn_flags(button, &down, &up);
    INPUT in;
    fill_mouse(&in, down, 0);
    if (send_inputs(&in, 1) != OC_SYS_OK) return OC_SYS_ERR_IO;
    for (int step = 1; step <= 12; step++) {
        double f = (double)step / 12.0;
        int px = (int)((double)start.x + ((double)x - (double)start.x) * f);
        int py = (int)((double)start.y + ((double)y - (double)start.y) * f);
        Sleep(8);
        SetCursorPos(px, py);
        // A program that reads the moves of the mouse gets one for each step.
        fill_mouse(&in, MOUSEEVENTF_MOVE, 0);
        (void)send_inputs(&in, 1);
    }
    SetCursorPos(x, y);
    fill_mouse(&in, up, 0);
    return send_inputs(&in, 1);
}

// --- System functions --------------------------------------------------------

// The functions have the names of macOS. Each one does the function of Windows that is
// nearest to it.
int32_t oc_sys_mac_function(int32_t fn_id) {
    switch (fn_id) {
        case 0: return send_vk_chord(MOD_BIT_CMD, VK_TAB);                // Mission Control -> Task View
        case 1: return send_vk_chord(0, VK_LWIN);                         // Launchpad -> the Start menu
        case 2: return send_vk_chord(MOD_BIT_CMD | MOD_BIT_SHIFT, 'S');   // Screenshot -> the snipping tool
        case 3: {                                                         // Screen saver
            HWND front = GetForegroundWindow();
            if (!front) front = GetDesktopWindow();
            return PostMessageW(front, WM_SYSCOMMAND, SC_SCREENSAVE, 0) ? OC_SYS_OK : OC_SYS_ERR_IO;
        }
        case 4: return SetSuspendState(FALSE, FALSE, FALSE) ? OC_SYS_OK : OC_SYS_ERR_SLEEP_DENIED;
        case 5: return LockWorkStation() ? OC_SYS_OK : OC_SYS_ERR_IO;
        case 6: return send_vk_chord(MOD_BIT_CMD, 'D');                   // Show desktop
        default: return OC_SYS_ERR_NOT_SUPPORTED;
    }
}

// --- Volume, microphone, and output devices (Core Audio of Windows) ----------

static const GUID OC_CLSID_MMDeviceEnumerator = {
    0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E }
};
static const GUID OC_IID_IMMDeviceEnumerator = {
    0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 }
};
static const GUID OC_IID_IAudioEndpointVolume = {
    0x5CDF2C82, 0x841E, 0x4546, { 0x97, 0x22, 0x0C, 0xF7, 0x40, 0x78, 0x22, 0x9A }
};
// The property "friendly name" of a device (PKEY_Device_FriendlyName).
static const PROPERTYKEY OC_PKEY_FriendlyName = {
    { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14
};
// The class and the interface that the sound settings of Windows use to set the default
// device. Microsoft does not document them. They are the same from Windows 7 to Windows 11.
static const GUID OC_CLSID_PolicyConfigClient = {
    0x870AF99C, 0x171D, 0x4F9E, { 0xAF, 0x0D, 0xE6, 0x3D, 0xF4, 0x0C, 0x2B, 0xC9 }
};
static const GUID OC_IID_IPolicyConfig = {
    0xF8679F50, 0x850A, 0x41CF, { 0x9C, 0x72, 0x43, 0x0F, 0x29, 0x02, 0x90, 0xC8 }
};

typedef struct oc_policy_config oc_policy_config_t;
typedef struct {
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(oc_policy_config_t *, REFIID, void **);
    ULONG (STDMETHODCALLTYPE *AddRef)(oc_policy_config_t *);
    ULONG (STDMETHODCALLTYPE *Release)(oc_policy_config_t *);
    void *GetMixFormat;
    void *GetDeviceFormat;
    void *ResetDeviceFormat;
    void *SetDeviceFormat;
    void *GetProcessingPeriod;
    void *SetProcessingPeriod;
    void *GetShareMode;
    void *SetShareMode;
    void *GetPropertyValue;
    void *SetPropertyValue;
    HRESULT (STDMETHODCALLTYPE *SetDefaultEndpoint)(oc_policy_config_t *, PCWSTR, ERole);
    void *SetEndpointVisibility;
} oc_policy_config_vtbl_t;
struct oc_policy_config {
    const oc_policy_config_vtbl_t *vtbl;
};

// COM starts one time on each thread that uses it, and stays for the life of the thread.
static int com_ready(void) {
    static _Thread_local int state = 0; // 0: not tried, 1: ready, 2: failed
    if (state == 0) {
        HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
        // RPC_E_CHANGED_MODE: the thread has COM in the other mode, and that is sufficient.
        state = (SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE) ? 1 : 2;
    }
    return state == 1;
}

static IMMDeviceEnumerator *device_enumerator(void) {
    if (!com_ready()) return NULL;
    IMMDeviceEnumerator *all = NULL;
    HRESULT hr = CoCreateInstance(
        &OC_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &OC_IID_IMMDeviceEnumerator, (void **)&all
    );
    return SUCCEEDED(hr) ? all : NULL;
}

// The volume control of the default device for `flow`, or NULL.
static IAudioEndpointVolume *default_endpoint_volume(EDataFlow flow) {
    IMMDeviceEnumerator *all = device_enumerator();
    if (!all) return NULL;
    IMMDevice *dev = NULL;
    IAudioEndpointVolume *vol = NULL;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(all, flow, eConsole, &dev)) && dev) {
        if (FAILED(IMMDevice_Activate(dev, &OC_IID_IAudioEndpointVolume, CLSCTX_ALL, NULL, (void **)&vol))) {
            vol = NULL;
        }
        IMMDevice_Release(dev);
    }
    IMMDeviceEnumerator_Release(all);
    return vol;
}

int32_t oc_sys_volume_get(int32_t *out_pair) {
    if (!out_pair) return OC_SYS_ERR_IO;
    IAudioEndpointVolume *vol = default_endpoint_volume(eRender);
    if (!vol) return OC_SYS_ERR_NO_VOLUME;
    float level = 0.0f;
    BOOL muted = FALSE;
    HRESULT hr = IAudioEndpointVolume_GetMasterVolumeLevelScalar(vol, &level);
    if (SUCCEEDED(hr)) (void)IAudioEndpointVolume_GetMute(vol, &muted);
    IAudioEndpointVolume_Release(vol);
    if (FAILED(hr)) return OC_SYS_ERR_NO_VOLUME;
    int32_t lvl = (int32_t)(level * 100.0f + 0.5f);
    if (lvl < 0) lvl = 0;
    if (lvl > 100) lvl = 100;
    out_pair[0] = lvl;
    out_pair[1] = muted ? 1 : 0;
    return OC_SYS_OK;
}

int32_t oc_sys_volume_set(uint8_t level) {
    IAudioEndpointVolume *vol = default_endpoint_volume(eRender);
    if (!vol) return OC_SYS_ERR_NO_VOLUME;
    float v = (float)(level > 100 ? 100 : level) / 100.0f;
    HRESULT hr = IAudioEndpointVolume_SetMasterVolumeLevelScalar(vol, v, NULL);
    IAudioEndpointVolume_Release(vol);
    return SUCCEEDED(hr) ? OC_SYS_OK : OC_SYS_ERR_IO;
}

int32_t oc_sys_volume_set_muted(int32_t muted) {
    IAudioEndpointVolume *vol = default_endpoint_volume(eRender);
    if (!vol) return OC_SYS_ERR_NO_VOLUME;
    HRESULT hr = IAudioEndpointVolume_SetMute(vol, muted ? TRUE : FALSE, NULL);
    IAudioEndpointVolume_Release(vol);
    return SUCCEEDED(hr) ? OC_SYS_OK : OC_SYS_ERR_IO;
}

int32_t oc_sys_mic_muted_get(int32_t *out_state) {
    if (!out_state) return OC_SYS_ERR_IO;
    *out_state = -1;
    IAudioEndpointVolume *vol = default_endpoint_volume(eCapture);
    if (!vol) return OC_SYS_OK;
    BOOL muted = FALSE;
    if (SUCCEEDED(IAudioEndpointVolume_GetMute(vol, &muted))) *out_state = muted ? 1 : 0;
    IAudioEndpointVolume_Release(vol);
    return OC_SYS_OK;
}

int32_t oc_sys_mic_muted_set(int32_t muted) {
    IAudioEndpointVolume *vol = default_endpoint_volume(eCapture);
    if (!vol) return OC_SYS_ERR_NO_INPUT_MUTE;
    HRESULT hr = IAudioEndpointVolume_SetMute(vol, muted ? TRUE : FALSE, NULL);
    IAudioEndpointVolume_Release(vol);
    return SUCCEEDED(hr) ? OC_SYS_OK : OC_SYS_ERR_IO;
}

// Write "id\tname" of `dev` to `buf` with no line end. Returns the number of bytes, or 0.
static size_t device_row(IMMDevice *dev, uint8_t *buf, size_t cap) {
    LPWSTR id = NULL;
    if (FAILED(IMMDevice_GetId(dev, &id)) || !id) return 0;
    char id8[1024];
    char name8[1024];
    int il = WideCharToMultiByte(CP_UTF8, 0, id, -1, id8, (int)sizeof(id8), NULL, NULL);
    int nl = 0;
    IPropertyStore *props = NULL;
    if (SUCCEEDED(IMMDevice_OpenPropertyStore(dev, STGM_READ, &props)) && props) {
        PROPVARIANT value;
        PropVariantInit(&value);
        if (SUCCEEDED(IPropertyStore_GetValue(props, &OC_PKEY_FriendlyName, &value)) && value.vt == VT_LPWSTR && value.pwszVal) {
            nl = WideCharToMultiByte(CP_UTF8, 0, value.pwszVal, -1, name8, (int)sizeof(name8), NULL, NULL);
        }
        PropVariantClear(&value);
        IPropertyStore_Release(props);
    }
    CoTaskMemFree(id);
    if (il <= 1) return 0;
    size_t ul = (size_t)il - 1;
    size_t name_len = nl > 1 ? (size_t)nl - 1 : 0;
    const char *name = name_len > 0 ? name8 : id8;
    if (name_len == 0) name_len = ul;
    // A tab or a line end in a name would break the rows.
    char clean[1024];
    for (size_t i = 0; i < name_len; i++) {
        unsigned char c = (unsigned char)name[i];
        clean[i] = (c < 0x20) ? ' ' : (char)c;
    }
    if (ul + 1 + name_len > cap) return 0;
    memcpy(buf, id8, ul);
    buf[ul] = '\t';
    memcpy(buf + ul + 1, clean, name_len);
    return ul + 1 + name_len;
}

int64_t oc_sys_output_devices_tsv(uint8_t *buf, size_t cap) {
    IMMDeviceEnumerator *all = device_enumerator();
    if (!all) return -1;
    IMMDeviceCollection *list = NULL;
    if (FAILED(IMMDeviceEnumerator_EnumAudioEndpoints(all, eRender, DEVICE_STATE_ACTIVE, &list)) || !list) {
        IMMDeviceEnumerator_Release(all);
        return -1;
    }
    UINT count = 0;
    (void)IMMDeviceCollection_GetCount(list, &count);
    size_t pos = 0;
    for (UINT i = 0; i < count; i++) {
        IMMDevice *dev = NULL;
        if (FAILED(IMMDeviceCollection_Item(list, i, &dev)) || !dev) continue;
        if (pos < cap) {
            size_t n = device_row(dev, buf + pos, cap - pos - 1);
            if (n > 0) {
                pos += n;
                buf[pos++] = '\n';
            }
        }
        IMMDevice_Release(dev);
    }
    IMMDeviceCollection_Release(list);
    IMMDeviceEnumerator_Release(all);
    return (int64_t)pos;
}

int64_t oc_sys_default_output_tsv(uint8_t *buf, size_t cap) {
    IMMDeviceEnumerator *all = device_enumerator();
    if (!all) return -1;
    IMMDevice *dev = NULL;
    int64_t result = -1;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(all, eRender, eConsole, &dev)) && dev) {
        size_t n = device_row(dev, buf, cap);
        if (n > 0) result = (int64_t)n;
        IMMDevice_Release(dev);
    }
    IMMDeviceEnumerator_Release(all);
    return result;
}

int32_t oc_sys_set_output(const uint8_t *uid_ptr, size_t uid_len) {
    wchar_t *want = wide_dup(uid_ptr, uid_len);
    if (!want) return OC_SYS_ERR_IO;
    IMMDeviceEnumerator *all = device_enumerator();
    if (!all) {
        free(want);
        return OC_SYS_ERR_NO_VOLUME;
    }
    IMMDevice *dev = NULL;
    HRESULT found = IMMDeviceEnumerator_GetDevice(all, want, &dev);
    if (dev) IMMDevice_Release(dev);
    IMMDeviceEnumerator_Release(all);
    if (FAILED(found)) {
        free(want);
        return OC_SYS_ERR_NO_VOLUME;
    }
    oc_policy_config_t *policy = NULL;
    HRESULT hr = CoCreateInstance(
        &OC_CLSID_PolicyConfigClient, NULL, CLSCTX_ALL, &OC_IID_IPolicyConfig, (void **)&policy
    );
    if (FAILED(hr) || !policy) {
        free(want);
        return OC_SYS_ERR_NOT_SUPPORTED;
    }
    hr = policy->vtbl->SetDefaultEndpoint(policy, want, eConsole);
    if (SUCCEEDED(hr)) (void)policy->vtbl->SetDefaultEndpoint(policy, want, eMultimedia);
    policy->vtbl->Release(policy);
    free(want);
    return SUCCEEDED(hr) ? OC_SYS_OK : OC_SYS_ERR_IO;
}

// --- Sound playback (MCI) & bell ---------------------------------------------

// MCI keeps a sound for the thread that opened it. Thus one thread opens, plays and closes all
// sounds, and the other threads give it their requests.
#define OC_SOUND_SLOTS 16
#define OC_SOUND_PLAY 1
#define OC_SOUND_STOP 2

static SRWLOCK g_sound_lock = SRWLOCK_INIT; // One request at a time.
static HANDLE g_sound_thread = NULL;
static HANDLE g_sound_request = NULL;
static HANDLE g_sound_done = NULL;
static int g_sound_kind = 0;
static const wchar_t *g_sound_path = NULL;
static int g_sound_volume = 100;
static int32_t g_sound_result = 0;

static unsigned g_sound_ids[OC_SOUND_SLOTS];
static size_t g_sound_count = 0;
static unsigned g_sound_next = 1;

static void sound_close(unsigned id) {
    wchar_t cmd[64];
    swprintf(cmd, 64, L"close ocsnd%u", id);
    (void)mciSendStringW(cmd, NULL, 0, NULL);
}

static int sound_is_playing(unsigned id) {
    wchar_t cmd[64];
    wchar_t mode[64];
    mode[0] = L'\0';
    swprintf(cmd, 64, L"status ocsnd%u mode", id);
    if (mciSendStringW(cmd, mode, 64, NULL) != 0) return 0;
    return wcscmp(mode, L"playing") == 0;
}

static void sound_reap(void) {
    size_t kept = 0;
    for (size_t i = 0; i < g_sound_count; i++) {
        if (sound_is_playing(g_sound_ids[i])) {
            g_sound_ids[kept++] = g_sound_ids[i];
        } else {
            sound_close(g_sound_ids[i]);
        }
    }
    g_sound_count = kept;
}

static int32_t sound_play(const wchar_t *path, int volume) {
    // A quotation mark cannot be in a path of Windows, and it would end the name in the command.
    if (wcschr(path, L'"') != NULL || wcslen(path) > OC_PATH_MAX - 128) return OC_SYS_ERR_IO;
    sound_reap();
    if (g_sound_count >= OC_SOUND_SLOTS) {
        sound_close(g_sound_ids[0]);
        memmove(g_sound_ids, g_sound_ids + 1, (OC_SOUND_SLOTS - 1) * sizeof(unsigned));
        g_sound_count = OC_SOUND_SLOTS - 1;
    }
    unsigned id = g_sound_next++;
    wchar_t cmd[OC_PATH_MAX];
    // This type plays WAV, MP3 and the other formats of the system, and it has a volume.
    swprintf(cmd, OC_PATH_MAX, L"open \"%ls\" type mpegvideo alias ocsnd%u", path, id);
    int with_volume = 1;
    if (mciSendStringW(cmd, NULL, 0, NULL) != 0) {
        with_volume = 0;
        swprintf(cmd, OC_PATH_MAX, L"open \"%ls\" alias ocsnd%u", path, id);
        if (mciSendStringW(cmd, NULL, 0, NULL) != 0) return OC_SYS_ERR_IO;
    }
    if (with_volume) {
        int v = volume > 100 ? 100 : (volume < 0 ? 0 : volume);
        swprintf(cmd, OC_PATH_MAX, L"setaudio ocsnd%u volume to %d", id, v * 10);
        (void)mciSendStringW(cmd, NULL, 0, NULL);
    }
    swprintf(cmd, OC_PATH_MAX, L"play ocsnd%u", id);
    if (mciSendStringW(cmd, NULL, 0, NULL) != 0) {
        sound_close(id);
        return OC_SYS_ERR_IO;
    }
    g_sound_ids[g_sound_count++] = id;
    return OC_SYS_OK;
}

static DWORD WINAPI sound_thread(LPVOID arg) {
    (void)arg;
    while (1) {
        DWORD got = MsgWaitForMultipleObjects(1, &g_sound_request, FALSE, 2000, QS_ALLINPUT);
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (got == WAIT_OBJECT_0) {
            if (g_sound_kind == OC_SOUND_PLAY) {
                g_sound_result = sound_play(g_sound_path, g_sound_volume);
            } else {
                for (size_t i = 0; i < g_sound_count; i++) sound_close(g_sound_ids[i]);
                g_sound_count = 0;
                g_sound_result = OC_SYS_OK;
            }
            SetEvent(g_sound_done);
        } else if (got == WAIT_TIMEOUT) {
            sound_reap();
        }
    }
    return 0;
}

// Give one request to the thread of the sounds and wait for its result.
static int32_t sound_request(int kind, const wchar_t *path, int volume) {
    AcquireSRWLockExclusive(&g_sound_lock);
    if (!g_sound_thread) {
        g_sound_request = CreateEventW(NULL, FALSE, FALSE, NULL);
        g_sound_done = CreateEventW(NULL, FALSE, FALSE, NULL);
        if (g_sound_request && g_sound_done) {
            g_sound_thread = CreateThread(NULL, 0, sound_thread, NULL, 0, NULL);
        }
    }
    int32_t rc = OC_SYS_ERR_IO;
    if (g_sound_thread) {
        g_sound_kind = kind;
        g_sound_path = path;
        g_sound_volume = volume;
        ResetEvent(g_sound_done);
        SetEvent(g_sound_request);
        // The thread reads the path only before it sets the event. Thus the wait has no limit.
        if (WaitForSingleObject(g_sound_done, INFINITE) == WAIT_OBJECT_0) rc = g_sound_result;
        g_sound_path = NULL;
    }
    ReleaseSRWLockExclusive(&g_sound_lock);
    return rc;
}

int32_t oc_sys_play_bell(void) {
    return MessageBeep(MB_OK) ? OC_SYS_OK : OC_SYS_ERR_IO;
}

// The sound goes to the default device: `dev_ptr` has no effect on Windows.
int32_t oc_sys_play_sound(const uint8_t *file_ptr, size_t file_len, uint8_t volume, const uint8_t *dev_ptr, size_t dev_len) {
    (void)dev_ptr;
    (void)dev_len;
    wchar_t *path = path_dup(file_ptr, file_len);
    if (!path) return OC_SYS_ERR_IO;
    DWORD attrs = GetFileAttributesW(path);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        free(path);
        return OC_SYS_ERR_IO;
    }
    int32_t rc = sound_request(OC_SOUND_PLAY, path, (int)volume);
    free(path);
    return rc;
}

int32_t oc_sys_stop_sounds(void) {
    AcquireSRWLockShared(&g_sound_lock);
    int started = g_sound_thread != NULL;
    ReleaseSRWLockShared(&g_sound_lock);
    if (!started) return OC_SYS_OK;
    return sound_request(OC_SOUND_STOP, NULL, 0);
}

// --- Applications, Files, URLs, Shell, Frontmost App -------------------------

// Add `arg` to the command line in `out` with the quotation rules of `CommandLineToArgvW`.
static void append_argument(wchar_t *out, size_t cap, const wchar_t *arg) {
    size_t pos = wcslen(out);
    if (pos > 0 && pos + 1 < cap) out[pos++] = L' ';
    int quote = arg[0] == L'\0' || wcspbrk(arg, L" \t\"") != NULL;
    if (quote && pos + 1 < cap) out[pos++] = L'"';
    size_t slashes = 0;
    for (const wchar_t *p = arg; *p != L'\0'; p++) {
        if (*p == L'\\') {
            slashes++;
        } else if (*p == L'"') {
            // The backslashes before a quotation mark are doubled, and the mark gets one more.
            for (size_t i = 0; i < slashes + 1 && pos + 1 < cap; i++) out[pos++] = L'\\';
            slashes = 0;
        } else {
            slashes = 0;
        }
        if (pos + 1 < cap) out[pos++] = *p;
    }
    if (quote) {
        for (size_t i = 0; i < slashes && pos + 1 < cap; i++) out[pos++] = L'\\';
        if (pos + 1 < cap) out[pos++] = L'"';
    }
    out[pos < cap ? pos : cap - 1] = L'\0';
}

static int shell_open(const wchar_t *file, const wchar_t *params) {
    SHELLEXECUTEINFOW info;
    memset(&info, 0, sizeof(info));
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    info.lpVerb = L"open";
    info.lpFile = file;
    info.lpParameters = (params && params[0] != L'\0') ? params : NULL;
    info.nShow = SW_SHOWNORMAL;
    (void)com_ready();
    return ShellExecuteExW(&info) ? 1 : 0;
}

// Find the shortcut `<name>.lnk` in `dir` and in the folders in it. 1: `out` has its path.
static int find_shortcut(const wchar_t *dir, const wchar_t *name, int depth, wchar_t *out, size_t cap) {
    wchar_t pattern[OC_PATH_MAX];
    if (swprintf(pattern, OC_PATH_MAX, L"%ls\\*", dir) < 0) return 0;
    WIN32_FIND_DATAW entry;
    HANDLE find = FindFirstFileW(pattern, &entry);
    if (find == INVALID_HANDLE_VALUE) return 0;
    int found = 0;
    do {
        if (wcscmp(entry.cFileName, L".") == 0 || wcscmp(entry.cFileName, L"..") == 0) continue;
        wchar_t full[OC_PATH_MAX];
        if (swprintf(full, OC_PATH_MAX, L"%ls\\%ls", dir, entry.cFileName) < 0) continue;
        if (entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth > 0) found = find_shortcut(full, name, depth - 1, out, cap);
            continue;
        }
        size_t len = wcslen(entry.cFileName);
        if (len <= 4 || _wcsicmp(entry.cFileName + len - 4, L".lnk") != 0) continue;
        if (wcslen(name) == len - 4 && _wcsnicmp(entry.cFileName, name, len - 4) == 0 && wcslen(full) < cap) {
            wcscpy(out, full);
            found = 1;
        }
    } while (!found && FindNextFileW(find, &entry));
    FindClose(find);
    return found;
}

// Open the application `app`: a path, a name that Windows knows (such as `notepad`), or the
// name of a shortcut of the Start menu (such as `Google Chrome`).
static int open_app(const wchar_t *app, const wchar_t *params) {
    if (shell_open(app, params)) return 1;
    if (wcspbrk(app, L"\\/:") != NULL) return 0;
    wchar_t name[512];
    wcsncpy(name, app, 511);
    name[511] = L'\0';
    size_t len = wcslen(name);
    if (len > 4 && (_wcsicmp(name + len - 4, L".lnk") == 0 || _wcsicmp(name + len - 4, L".app") == 0 || _wcsicmp(name + len - 4, L".exe") == 0)) {
        name[len - 4] = L'\0';
    }
    static const int folders[2] = { CSIDL_PROGRAMS, CSIDL_COMMON_PROGRAMS };
    for (int i = 0; i < 2; i++) {
        wchar_t dir[MAX_PATH];
        wchar_t link[OC_PATH_MAX];
        if (SHGetFolderPathW(NULL, folders[i], NULL, SHGFP_TYPE_CURRENT, dir) != S_OK) continue;
        if (find_shortcut(dir, name, 4, link, OC_PATH_MAX) && shell_open(link, params)) return 1;
    }
    return 0;
}

int32_t oc_sys_open_application(const uint8_t *app_ptr, size_t app_len, const uint8_t *args_ptr, size_t args_len) {
    wchar_t *app = path_dup(app_ptr, app_len);
    wchar_t *args = wide_dup(args_ptr, args_len);
    wchar_t *params = (wchar_t *)calloc(OC_PATH_MAX * 4, sizeof(wchar_t));
    if (!app || !args || !params) {
        free(app);
        free(args);
        free(params);
        return OC_SYS_ERR_IO;
    }
    // The arguments have a tab between them.
    wchar_t *p = args;
    while (*p != L'\0') {
        wchar_t *end = p;
        while (*end != L'\0' && *end != L'\t') end++;
        wchar_t last = *end;
        *end = L'\0';
        append_argument(params, OC_PATH_MAX * 4, p);
        if (last == L'\0') break;
        p = end + 1;
    }
    int ok = open_app(app, params);
    free(params);
    free(args);
    free(app);
    return ok ? OC_SYS_OK : OC_SYS_ERR_IO;
}

int32_t oc_sys_open_file(const uint8_t *path_ptr, size_t path_len) {
    wchar_t *path = path_dup(path_ptr, path_len);
    if (!path) return OC_SYS_ERR_IO;
    int ok = shell_open(path, NULL);
    free(path);
    return ok ? OC_SYS_OK : OC_SYS_ERR_IO;
}

int32_t oc_sys_open_url(const uint8_t *url_ptr, size_t url_len, const uint8_t *app_ptr, size_t app_len) {
    wchar_t *url = wide_dup(url_ptr, url_len);
    wchar_t *app = app_len > 0 ? path_dup(app_ptr, app_len) : NULL;
    if (!url) {
        free(app);
        return OC_SYS_ERR_IO;
    }
    int ok;
    if (app && app[0] != L'\0') {
        wchar_t *params = (wchar_t *)calloc(wcslen(url) * 2 + 8, sizeof(wchar_t));
        if (params) {
            append_argument(params, wcslen(url) * 2 + 8, url);
            ok = open_app(app, params);
            free(params);
        } else {
            ok = 0;
        }
    } else {
        ok = shell_open(url, NULL);
    }
    free(app);
    free(url);
    return ok ? OC_SYS_OK : OC_SYS_ERR_IO;
}

// The description of the program file `path` (such as `Google Chrome`), or an empty text.
static void file_description(const wchar_t *path, wchar_t *out, size_t cap) {
    out[0] = L'\0';
    DWORD ignored = 0;
    DWORD size = GetFileVersionInfoSizeW(path, &ignored);
    if (size == 0 || size > (1u << 20)) return;
    void *block = malloc(size);
    if (!block) return;
    if (GetFileVersionInfoW(path, 0, size, block)) {
        struct { WORD language; WORD code_page; } *langs = NULL;
        UINT langs_len = 0;
        if (VerQueryValueW(block, L"\\VarFileInfo\\Translation", (void **)&langs, &langs_len) && langs_len >= 4) {
            wchar_t key[80];
            swprintf(key, 80, L"\\StringFileInfo\\%04x%04x\\FileDescription", langs[0].language, langs[0].code_page);
            wchar_t *text = NULL;
            UINT text_len = 0;
            if (VerQueryValueW(block, key, (void **)&text, &text_len) && text && text_len > 0) {
                wcsncpy(out, text, cap - 1);
                out[cap - 1] = L'\0';
            }
        }
    }
    free(block);
}

// 1: the process with the program file `path` is the application `query`. The query is a
// full path, the name of the program file with or without `.exe`, or its description.
static int app_matches_query(const wchar_t *query, const wchar_t *path) {
    if (!query[0] || !path[0]) return 0;
    if (wcspbrk(query, L"\\/") != NULL) return path_eq_ci(query, path);
    const wchar_t *base = base_name(path);
    if (_wcsicmp(base, query) == 0) return 1;
    size_t bl = wcslen(base);
    if (bl > 4 && _wcsicmp(base + bl - 4, L".exe") == 0 && wcslen(query) == bl - 4 && _wcsnicmp(base, query, bl - 4) == 0) {
        return 1;
    }
    // A name from a profile of macOS, such as `Notes.app`.
    size_t ql = wcslen(query);
    if (ql > 4 && _wcsicmp(query + ql - 4, L".app") == 0 && bl > 4 && ql == bl && _wcsnicmp(base, query, bl - 4) == 0) {
        return 1;
    }
    wchar_t description[256];
    file_description(path, description, 256);
    return description[0] != L'\0' && _wcsicmp(description, query) == 0;
}

typedef struct {
    DWORD pid;
    int posted;
} oc_close_ctx_t;

static BOOL CALLBACK close_windows_cb(HWND hwnd, LPARAM lp) {
    oc_close_ctx_t *ctx = (oc_close_ctx_t *)lp;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == ctx->pid && IsWindowVisible(hwnd) && GetWindow(hwnd, GW_OWNER) == NULL) {
        if (PostMessageW(hwnd, WM_CLOSE, 0, 0)) ctx->posted = 1;
    }
    return TRUE;
}

int32_t oc_sys_quit_application(const uint8_t *q_ptr, size_t q_len, int32_t force) {
    wchar_t *query = wide_dup(q_ptr, q_len);
    if (!query) return OC_SYS_ERR_IO;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) {
        free(query);
        return OC_SYS_ERR_IO;
    }
    DWORD own = GetCurrentProcessId();
    int found = 0, sent = 0;
    PROCESSENTRY32W entry;
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snap, &entry)) {
        do {
            if (entry.th32ProcessID == own || entry.th32ProcessID == 0) continue;
            wchar_t path[OC_PATH_MAX];
            if (!process_image_path(entry.th32ProcessID, path, OC_PATH_MAX)) {
                // A process of a different user: only its name is known.
                wcsncpy(path, entry.szExeFile, OC_PATH_MAX - 1);
                path[OC_PATH_MAX - 1] = L'\0';
            }
            if (!app_matches_query(query, path)) continue;
            if (force) {
                found = 1;
                HANDLE proc = OpenProcess(PROCESS_TERMINATE, FALSE, entry.th32ProcessID);
                if (proc) {
                    if (TerminateProcess(proc, 1)) sent = 1;
                    CloseHandle(proc);
                }
            } else {
                // A process with no window is a helper of the application: it gets no request.
                oc_close_ctx_t ctx = { entry.th32ProcessID, 0 };
                EnumWindows(close_windows_cb, (LPARAM)&ctx);
                if (ctx.posted) {
                    found = 1;
                    sent = 1;
                }
            }
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);
    free(query);
    if (!found) return OC_SYS_ERR_NOT_RUNNING;
    return sent ? OC_SYS_OK : OC_SYS_ERR_IO;
}

// Run `cmd` with the command interpreter of Windows (`cmd.exe /c`) and with no window.
// Returns the exit code, or a negative value if the command did not start.
int32_t oc_sys_run_shell_command(const uint8_t *cmd_ptr, size_t cmd_len) {
    wchar_t *cmd = wide_dup(cmd_ptr, cmd_len);
    if (!cmd) return OC_SYS_ERR_IO;
    wchar_t shell[MAX_PATH];
    DWORD got = GetEnvironmentVariableW(L"ComSpec", shell, MAX_PATH);
    if (got == 0 || got >= MAX_PATH) wcscpy(shell, L"cmd.exe");
    size_t cap = wcslen(cmd) + wcslen(shell) + 32;
    wchar_t *line = (wchar_t *)calloc(cap, sizeof(wchar_t));
    if (!line) {
        free(cmd);
        return OC_SYS_ERR_IO;
    }
    // With /s, the interpreter removes the first and the last quotation mark and changes
    // nothing between them.
    swprintf(line, cap, L"\"%ls\" /d /s /c \"%ls\"", shell, cmd);
    free(cmd);

    SECURITY_ATTRIBUTES inherit = { sizeof(inherit), NULL, TRUE };
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
    STARTUPINFOW start;
    memset(&start, 0, sizeof(start));
    start.cb = sizeof(start);
    if (nul != INVALID_HANDLE_VALUE) {
        start.dwFlags = STARTF_USESTDHANDLES;
        start.hStdInput = nul;
        start.hStdOutput = nul;
        start.hStdError = nul;
    }
    PROCESS_INFORMATION proc;
    memset(&proc, 0, sizeof(proc));
    BOOL ok = CreateProcessW(shell, line, NULL, NULL, nul != INVALID_HANDLE_VALUE, CREATE_NO_WINDOW, NULL, NULL, &start, &proc);
    DWORD error = ok ? 0 : GetLastError();
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    free(line);
    if (!ok) return -(int32_t)(error ? error : 1);
    WaitForSingleObject(proc.hProcess, INFINITE);
    DWORD code = 0;
    if (!GetExitCodeProcess(proc.hProcess, &code)) code = (DWORD)-1;
    CloseHandle(proc.hThread);
    CloseHandle(proc.hProcess);
    return (int32_t)code;
}

void oc_sys_sleep_ms(uint64_t ms) {
    while (ms > 0) {
        DWORD part = ms > 0x7FFFFFFFull ? 0x7FFFFFFFu : (DWORD)ms;
        Sleep(part);
        ms -= part;
    }
}

// The identity of the front application: the name of its program file in lower case with no
// `.exe`, such as `chrome`. It stands in the place of the bundle identifier of macOS.
int64_t oc_sys_front_application_tsv(uint8_t *buf, size_t cap) {
    HWND front = GetForegroundWindow();
    if (!front) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(front, &pid);
    if (pid == 0) return 0;
    wchar_t path[OC_PATH_MAX];
    if (!process_image_path(pid, path, OC_PATH_MAX)) return 0;
    wchar_t name[512];
    wcsncpy(name, base_name(path), 511);
    name[511] = L'\0';
    size_t len = wcslen(name);
    if (len > 4 && _wcsicmp(name + len - 4, L".exe") == 0) name[len - 4] = L'\0';
    for (wchar_t *p = name; *p != L'\0'; p++) *p = towlower(*p);
    int64_t n = utf8_out(name, buf, cap);
    return n > 0 ? n : 0;
}

// --- Single-instance process lock and system appearance ---------------------

#define OC_LOCK_SLOTS 8
static SRWLOCK g_lock_table_lock = SRWLOCK_INIT;
static HANDLE g_lock_handles[OC_LOCK_SLOTS];

int32_t oc_sys_getpid(void) {
    return (int32_t)GetCurrentProcessId();
}

// Open `path` so that no second process can open it for a write, write our PID, and return a
// number for the lock. A different process can read the file.
// Returns -2 if held by another process, or -1 on other error.
int32_t oc_sys_lock_acquire(const uint8_t *path_ptr, size_t path_len) {
    wchar_t *path = path_dup(path_ptr, path_len);
    if (!path) return -1;
    HANDLE file = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD error = file == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    free(path);
    if (file == INVALID_HANDLE_VALUE) {
        return (error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION) ? -2 : -1;
    }
    (void)SetHandleInformation(file, HANDLE_FLAG_INHERIT, 0);
    SetFilePointer(file, 0, NULL, FILE_BEGIN);
    SetEndOfFile(file);
    char text[32];
    int n = snprintf(text, sizeof(text), "%lu\n", (unsigned long)GetCurrentProcessId());
    DWORD put = 0;
    if (n > 0) (void)WriteFile(file, text, (DWORD)n, &put, NULL);
    (void)FlushFileBuffers(file);

    int32_t slot = -1;
    AcquireSRWLockExclusive(&g_lock_table_lock);
    for (int i = 0; i < OC_LOCK_SLOTS; i++) {
        if (g_lock_handles[i] == NULL) {
            g_lock_handles[i] = file;
            slot = i;
            break;
        }
    }
    ReleaseSRWLockExclusive(&g_lock_table_lock);
    if (slot < 0) CloseHandle(file);
    return slot;
}

void oc_sys_lock_release(int32_t fd) {
    if (fd < 0 || fd >= OC_LOCK_SLOTS) return;
    AcquireSRWLockExclusive(&g_lock_table_lock);
    HANDLE file = g_lock_handles[fd];
    g_lock_handles[fd] = NULL;
    ReleaseSRWLockExclusive(&g_lock_table_lock);
    if (file) CloseHandle(file);
}

// Return the PID of a different process whose name matches `proc_name`, or 0. The name is
// that of the program file with or without `.exe`.
int32_t oc_sys_lock_holder_pid(const uint8_t *path_ptr, size_t path_len, const uint8_t *name_ptr, size_t name_len) {
    wchar_t *path = path_dup(path_ptr, path_len);
    wchar_t *expected = wide_dup(name_ptr, name_len);
    if (!path || !expected) {
        free(path);
        free(expected);
        return 0;
    }
    HANDLE file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    free(path);
    if (file == INVALID_HANDLE_VALUE) {
        free(expected);
        return 0;
    }
    char text[64];
    DWORD got = 0;
    if (!ReadFile(file, text, sizeof(text) - 1, &got, NULL)) got = 0;
    CloseHandle(file);
    text[got] = '\0';
    long pid = strtol(text, NULL, 10);
    int32_t result = 0;
    if (pid > 0 && (DWORD)pid != GetCurrentProcessId()) {
        wchar_t image[OC_PATH_MAX];
        if (process_image_path((DWORD)pid, image, OC_PATH_MAX)) {
            wchar_t name[512];
            wcsncpy(name, base_name(image), 511);
            name[511] = L'\0';
            if (_wcsicmp(name, expected) == 0) {
                result = (int32_t)pid;
            } else {
                size_t len = wcslen(name);
                if (len > 4 && _wcsicmp(name + len - 4, L".exe") == 0) {
                    name[len - 4] = L'\0';
                    if (_wcsicmp(name, expected) == 0) result = (int32_t)pid;
                }
            }
        }
    }
    free(expected);
    return result;
}

// Return 1 if the applications of Windows have the dark mode, else 0.
int32_t oc_sys_system_is_dark(void) {
    DWORD light = 1;
    DWORD size = sizeof(light);
    LSTATUS got = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        NULL,
        &light,
        &size
    );
    return (got == ERROR_SUCCESS && light == 0) ? 1 : 0;
}

// --- Start at login -----------------------------------------------------------

#define OC_RUN_KEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define OC_RUN_VALUE L"OpenCraft"

// The start of OpenCraft when the user logs in: the value `OpenCraft` of the Run key of the
// user. `mode` 0: returns 1 if the value is `command`, else 0. `mode` 1: write the value.
// `mode` 2: remove the value.
int32_t oc_sys_start_at_login(int32_t mode, const uint8_t *cmd_ptr, size_t cmd_len) {
    wchar_t *command = wide_dup(cmd_ptr, cmd_len);
    if (!command) return OC_SYS_ERR_IO;
    int32_t result = OC_SYS_ERR_IO;
    if (mode == 0) {
        wchar_t have[OC_PATH_MAX];
        DWORD size = sizeof(have);
        LSTATUS got = RegGetValueW(HKEY_CURRENT_USER, OC_RUN_KEY, OC_RUN_VALUE, RRF_RT_REG_SZ, NULL, have, &size);
        result = (got == ERROR_SUCCESS && _wcsicmp(have, command) == 0) ? 1 : 0;
    } else if (mode == 1) {
        HKEY key = NULL;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, OC_RUN_KEY, 0, NULL, 0, KEY_SET_VALUE, NULL, &key, NULL) == ERROR_SUCCESS) {
            DWORD bytes = (DWORD)((wcslen(command) + 1) * sizeof(wchar_t));
            if (RegSetValueExW(key, OC_RUN_VALUE, 0, REG_SZ, (const BYTE *)command, bytes) == ERROR_SUCCESS) {
                result = OC_SYS_OK;
            }
            RegCloseKey(key);
        }
    } else if (mode == 2) {
        LSTATUS got = RegDeleteKeyValueW(HKEY_CURRENT_USER, OC_RUN_KEY, OC_RUN_VALUE);
        result = (got == ERROR_SUCCESS || got == ERROR_FILE_NOT_FOUND) ? OC_SYS_OK : OC_SYS_ERR_IO;
    } else {
        result = OC_SYS_ERR_NOT_SUPPORTED;
    }
    free(command);
    return result;
}

// --- Executable path, read-only volume, window, dialogs, notification area ---

int64_t oc_sys_executable_path(uint8_t *buf, size_t cap) {
    wchar_t path[OC_PATH_MAX];
    DWORD n = GetModuleFileNameW(NULL, path, OC_PATH_MAX);
    if (n == 0 || n >= OC_PATH_MAX) return -1;
    return utf8_out(path, buf, cap);
}

int32_t oc_sys_on_read_only_volume(const uint8_t *path_ptr, size_t path_len) {
    wchar_t *path = path_dup(path_ptr, path_len);
    if (!path) return 0;
    wchar_t root[MAX_PATH];
    int ro = 0;
    if (GetVolumePathNameW(path, root, MAX_PATH)) {
        DWORD flags = 0;
        if (GetVolumeInformationW(root, NULL, 0, NULL, NULL, &flags, NULL, 0) && (flags & FILE_READ_ONLY_VOLUME) != 0) {
            ro = 1;
        }
    }
    free(path);
    return (int32_t)ro;
}

// Windows shows a program on the taskbar only while it has a window. Nothing to do.
void oc_sys_set_dock_visible(int32_t visible) {
    (void)visible;
}

void oc_sys_activate_app(void) {
    HWND hwnd = own_window();
    if (!hwnd) return;
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
}

// "png, jpg" -> "Files (*.png;*.jpg)\0*.png;*.jpg\0All files (*.*)\0*.*\0\0". The result has
// two zeros at the end. The caller frees it.
static wchar_t *dialog_filter(const wchar_t *exts) {
    size_t cap = wcslen(exts) * 6 + 96;
    wchar_t *pattern = (wchar_t *)calloc(cap, sizeof(wchar_t));
    wchar_t *filter = (wchar_t *)calloc(cap * 2 + 64, sizeof(wchar_t));
    if (!pattern || !filter) {
        free(pattern);
        free(filter);
        return NULL;
    }
    size_t pos = 0;
    const wchar_t *p = exts;
    while (*p != L'\0') {
        while (*p == L' ' || *p == L'\t' || *p == L',' || *p == L'.') p++;
        const wchar_t *end = p;
        while (*end != L'\0' && *end != L',' && *end != L' ' && *end != L'\t') end++;
        if (end > p) {
            if (pos > 0) pattern[pos++] = L';';
            pattern[pos++] = L'*';
            pattern[pos++] = L'.';
            while (p < end) pattern[pos++] = *p++;
        }
        p = end;
    }
    pattern[pos] = L'\0';
    size_t at = 0;
    if (pos > 0) {
        at += (size_t)swprintf(filter + at, cap * 2 + 64 - at, L"Files (%ls)", pattern) + 1;
        wcscpy(filter + at, pattern);
        at += pos + 1;
    }
    wcscpy(filter + at, L"All files (*.*)");
    at += wcslen(L"All files (*.*)") + 1;
    wcscpy(filter + at, L"*.*");
    at += 4;
    filter[at] = L'\0';
    free(pattern);
    return filter;
}

int64_t oc_sys_open_file_dialog(
    const uint8_t *title_ptr,
    size_t title_len,
    const uint8_t *exts_ptr,
    size_t exts_len,
    uint8_t *out_buf,
    size_t out_cap
) {
    wchar_t *title = wide_dup(title_ptr, title_len);
    wchar_t *exts = wide_dup(exts_ptr, exts_len);
    wchar_t *filter = exts ? dialog_filter(exts) : NULL;
    wchar_t file[OC_PATH_MAX];
    file[0] = L'\0';
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = own_window();
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = file;
    ofn.nMaxFile = OC_PATH_MAX;
    ofn.lpstrTitle = (title && title[0] != L'\0') ? title : NULL;
    // OFN_NOCHANGEDIR: the dialog must not change the current directory of the process.
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    int64_t result = 0;
    if (GetOpenFileNameW(&ofn)) result = utf8_out(file, out_buf, out_cap);
    free(filter);
    free(exts);
    free(title);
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
    wchar_t *title = wide_dup(title_ptr, title_len);
    wchar_t *defname = wide_dup(name_ptr, name_len);
    wchar_t file[OC_PATH_MAX];
    file[0] = L'\0';
    if (defname && wcslen(defname) < OC_PATH_MAX) wcscpy(file, defname);
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = own_window();
    ofn.lpstrFilter = L"All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = OC_PATH_MAX;
    ofn.lpstrTitle = (title && title[0] != L'\0') ? title : NULL;
    ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    int64_t result = 0;
    if (GetSaveFileNameW(&ofn)) result = utf8_out(file, out_buf, out_cap);
    free(defname);
    free(title);
    return result;
}

// --- Icon in the notification area (the menu bar item of macOS) --------------

#define OC_TRAY_MESSAGE (WM_APP + 1)
#define OC_TRAY_STOP (WM_APP + 2)
#define OC_TRAY_ROWS 64

static CRITICAL_SECTION g_mb_lock;
static volatile LONG g_mb_lock_made = 0;
static int32_t g_mb_queue[64];
static size_t g_mb_head = 0;
static size_t g_mb_tail = 0;

static HANDLE g_tray_thread = NULL;
static HANDLE g_tray_ready = NULL;
static HWND g_tray_window = NULL;
static int g_tray_added = 0;
static UINT g_taskbar_created = 0;

// The content of the menu. `g_mb_lock` protects it.
static int g_tray_connected = 0;
static uint8_t g_tray_brightness = 0;
static wchar_t *g_tray_profiles = NULL;
static wchar_t *g_tray_pages = NULL;

static void mb_lock_init(void) {
    // The first call comes from one thread: that of the window.
    if (InterlockedCompareExchange(&g_mb_lock_made, 1, 0) == 0) {
        InitializeCriticalSection(&g_mb_lock);
    }
}

static void mb_push_tag(int32_t tag) {
    if (tag == 0) return;
    EnterCriticalSection(&g_mb_lock);
    size_t next = (g_mb_tail + 1) % 64;
    if (next != g_mb_head) {
        g_mb_queue[g_mb_tail] = tag;
        g_mb_tail = next;
    }
    LeaveCriticalSection(&g_mb_lock);
}

static void tray_add_item(HMENU menu, const wchar_t *title, int32_t tag, int enabled, int checked) {
    UINT flags = MF_STRING;
    if (!enabled) flags |= MF_GRAYED | MF_DISABLED;
    if (checked) flags |= MF_CHECKED;
    AppendMenuW(menu, flags, (UINT_PTR)tag, title);
}

// The rows have the form "label\tactive(0|1)" with a line end between them.
static void tray_add_rows(HMENU menu, const wchar_t *rows, int32_t base_tag) {
    if (!rows) return;
    int32_t idx = 0;
    const wchar_t *p = rows;
    while (*p != L'\0' && idx < OC_TRAY_ROWS) {
        const wchar_t *end = p;
        while (*end != L'\0' && *end != L'\n') end++;
        wchar_t line[256];
        size_t len = (size_t)(end - p);
        if (len > 255) len = 255;
        memcpy(line, p, len * sizeof(wchar_t));
        line[len] = L'\0';
        int checked = 0;
        wchar_t *tab = wcschr(line, L'\t');
        if (tab) {
            *tab = L'\0';
            checked = tab[1] == L'1';
        }
        if (line[0] != L'\0') tray_add_item(menu, line, base_tag + idx, 1, checked);
        idx++;
        p = *end == L'\n' ? end + 1 : end;
    }
}

static void tray_show_menu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    EnterCriticalSection(&g_mb_lock);
    tray_add_item(menu, g_tray_connected ? L"Connected" : L"Not connected", 0, 0, 0);
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    tray_add_item(menu, L"Open OpenCraft", 1, 1, 0);
    tray_add_item(menu, L"Settings\x2026", 2, 1, 0);
    if (g_tray_profiles && g_tray_profiles[0] != L'\0') {
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        tray_add_item(menu, L"Profiles", 0, 0, 0);
        tray_add_rows(menu, g_tray_profiles, 100);
    }
    if (g_tray_pages && g_tray_pages[0] != L'\0') {
        AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
        tray_add_item(menu, L"Pages", 0, 0, 0);
        tray_add_rows(menu, g_tray_pages, 200);
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    tray_add_item(menu, L"Brightness", 0, 0, 0);
    tray_add_item(menu, L"25%", 325, 1, g_tray_brightness == 25);
    tray_add_item(menu, L"50%", 350, 1, g_tray_brightness == 50);
    tray_add_item(menu, L"75%", 375, 1, g_tray_brightness == 75);
    tray_add_item(menu, L"100%", 400, 1, g_tray_brightness == 100);
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    tray_add_item(menu, L"Quit OpenCraft", 9, 1, 0);
    LeaveCriticalSection(&g_mb_lock);

    POINT at;
    GetCursorPos(&at);
    // Without this, the menu does not close when the user clicks a different window.
    SetForegroundWindow(hwnd);
    int tag = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, 0, hwnd, NULL);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (tag > 0) mb_push_tag((int32_t)tag);
}

// The icon: `OpenCraft.ico` in the folder of the program file, or the icon of the program
// file, or the icon of Windows for a program.
static HICON tray_icon(void) {
    int side = GetSystemMetrics(SM_CXSMICON);
    wchar_t path[OC_PATH_MAX];
    DWORD n = GetModuleFileNameW(NULL, path, OC_PATH_MAX);
    if (n > 0 && n < OC_PATH_MAX - 16) {
        wchar_t *base = (wchar_t *)base_name(path);
        wcscpy(base, L"OpenCraft.ico");
        HICON icon = (HICON)LoadImageW(NULL, path, IMAGE_ICON, side, side, LR_LOADFROMFILE);
        if (icon) return icon;
    }
    HICON own = (HICON)LoadImageW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(1), IMAGE_ICON, side, side, 0);
    if (own) return own;
    return LoadIconW(NULL, MAKEINTRESOURCEW(32512)); // IDI_APPLICATION
}

static int tray_add_icon(HWND hwnd) {
    NOTIFYICONDATAW data;
    memset(&data, 0, sizeof(data));
    data.cbSize = sizeof(data);
    data.hWnd = hwnd;
    data.uID = 1;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.uCallbackMessage = OC_TRAY_MESSAGE;
    data.hIcon = tray_icon();
    wcscpy(data.szTip, L"OpenCraft");
    return Shell_NotifyIconW(NIM_ADD, &data) ? 1 : 0;
}

static LRESULT CALLBACK tray_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == OC_TRAY_MESSAGE) {
        UINT event = (UINT)lp;
        if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK) {
            mb_push_tag(1);
        } else if (event == WM_RBUTTONUP || event == WM_CONTEXTMENU) {
            tray_show_menu(hwnd);
        }
        return 0;
    }
    // The taskbar started again: its earlier icons are gone.
    if (g_taskbar_created != 0 && msg == g_taskbar_created) {
        g_tray_added = tray_add_icon(hwnd);
        return 0;
    }
    // A different program asks OpenCraft to stop (`taskkill`, the installer): that is the
    // command "Quit OpenCraft" of the menu.
    if (msg == WM_CLOSE) {
        mb_push_tag(9);
        return 0;
    }
    if (msg == OC_TRAY_STOP) {
        DestroyWindow(hwnd);
        return 0;
    }
    if (msg == WM_DESTROY) {
        NOTIFYICONDATAW data;
        memset(&data, 0, sizeof(data));
        data.cbSize = sizeof(data);
        data.hWnd = hwnd;
        data.uID = 1;
        Shell_NotifyIconW(NIM_DELETE, &data);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI tray_thread(LPVOID arg) {
    (void)arg;
    HINSTANCE inst = GetModuleHandleW(NULL);
    WNDCLASSEXW cls;
    memset(&cls, 0, sizeof(cls));
    cls.cbSize = sizeof(cls);
    cls.lpfnWndProc = tray_proc;
    cls.hInstance = inst;
    cls.lpszClassName = L"OpenCraftNotificationArea";
    RegisterClassExW(&cls);
    g_taskbar_created = RegisterWindowMessageW(L"TaskbarCreated");
    // A window that is never shown. It gets the messages of the icon.
    HWND hwnd = CreateWindowExW(0, cls.lpszClassName, L"OpenCraft", WS_OVERLAPPED, 0, 0, 0, 0, NULL, NULL, inst, NULL);
    if (hwnd) g_tray_added = tray_add_icon(hwnd);
    g_tray_window = hwnd;
    SetEvent(g_tray_ready);
    if (!hwnd) return 0;
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    g_tray_window = NULL;
    g_tray_added = 0;
    return 0;
}

int32_t oc_sys_menubar_init(void) {
    mb_lock_init();
    if (g_tray_thread) return g_tray_added ? 1 : 0;
    g_tray_ready = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!g_tray_ready) return 0;
    g_tray_thread = CreateThread(NULL, 0, tray_thread, NULL, 0, NULL);
    if (!g_tray_thread) {
        CloseHandle(g_tray_ready);
        g_tray_ready = NULL;
        return 0;
    }
    WaitForSingleObject(g_tray_ready, 5000);
    return g_tray_added ? 1 : 0;
}

void oc_sys_menubar_update(
    int32_t connected,
    const uint8_t *prof_ptr,
    size_t prof_len,
    const uint8_t *page_ptr,
    size_t page_len,
    uint8_t brightness
) {
    if (!g_tray_thread) return;
    wchar_t *profs = wide_dup(prof_ptr, prof_len);
    wchar_t *pages = wide_dup(page_ptr, page_len);
    EnterCriticalSection(&g_mb_lock);
    wchar_t *old_profs = g_tray_profiles;
    wchar_t *old_pages = g_tray_pages;
    g_tray_profiles = profs;
    g_tray_pages = pages;
    g_tray_connected = connected ? 1 : 0;
    g_tray_brightness = brightness;
    LeaveCriticalSection(&g_mb_lock);
    free(old_profs);
    free(old_pages);
}

int32_t oc_sys_menubar_poll(void) {
    if (!g_mb_lock_made) return 0;
    EnterCriticalSection(&g_mb_lock);
    int32_t tag = 0;
    if (g_mb_head != g_mb_tail) {
        tag = g_mb_queue[g_mb_head];
        g_mb_head = (g_mb_head + 1) % 64;
    }
    LeaveCriticalSection(&g_mb_lock);
    return tag;
}

void oc_sys_menubar_destroy(void) {
    if (!g_tray_thread) return;
    HWND hwnd = g_tray_window;
    if (hwnd) PostMessageW(hwnd, OC_TRAY_STOP, 0, 0);
    WaitForSingleObject(g_tray_thread, 3000);
    CloseHandle(g_tray_thread);
    g_tray_thread = NULL;
    if (g_tray_ready) {
        CloseHandle(g_tray_ready);
        g_tray_ready = NULL;
    }
}

// On macOS this returns the pages of a large temporary buffer to the system. On Windows the
// allocator does that itself for a large block when the block is freed.
void oc_sys_discard_pages(uint8_t *buf, size_t len) {
    (void)buf;
    (void)len;
}
