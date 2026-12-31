// Minimal Windows GDI text layout and rasterization shim for OpenCraft.
// Renders UTF-8 labels (with the font fallback of Windows, italic, underline, step-down sizing
// and ellipsis truncation) to straight RGBA8 buffers. It has the functions and the rules of
// `text_macos.c`.
//
// Limit: GDI draws an emoji in one colour, that of the label.

// The C library of Microsoft gives a warning for the standard string functions.
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include <windows.h>

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <wchar.h>
#include <wctype.h>

#define OC_TEXT_MIN_SIZE 10
#define OC_TEXT_MAX_SIZE 96
#define OC_TEXT_BAND_SPACE 3
#define OC_TEXT_BAND_PART 0.4
#define OC_TEXT_MAX_LINES 64
#define OC_TEXT_MAX_UNITS 4096
#define OC_TEXT_DEFAULT_FAMILY L"Segoe UI"

typedef struct {
    int start; // The first UTF-16 unit of the line.
    int len;   // The number of units, with no space at the end.
    int width; // The width in pixels.
} oc_line_t;

typedef struct {
    oc_line_t lines[OC_TEXT_MAX_LINES];
    int count;
    int more;        // 1: the text has more lines than `OC_TEXT_MAX_LINES`.
    int line_height;
    int max_width;
} oc_layout_t;

// A copy of `len` bytes of UTF-8 text as UTF-16 with a zero at the end. `*units` gets the
// number of units. The caller frees it.
static wchar_t *wide_dup(const uint8_t *ptr, size_t len, int *units) {
    *units = 0;
    if (len > 0x0FFFFFFF) return NULL;
    int need = len > 0 ? MultiByteToWideChar(CP_UTF8, 0, (const char *)ptr, (int)len, NULL, 0) : 0;
    if (need < 0) need = 0;
    if (need > OC_TEXT_MAX_UNITS) need = OC_TEXT_MAX_UNITS;
    wchar_t *out = (wchar_t *)malloc(((size_t)need + 1) * sizeof(wchar_t));
    if (!out) return NULL;
    if (need > 0) {
        int got = MultiByteToWideChar(CP_UTF8, 0, (const char *)ptr, (int)len, out, need);
        // A text that is longer than the limit does not go in the buffer: convert it in full.
        if (got == 0) {
            int full = MultiByteToWideChar(CP_UTF8, 0, (const char *)ptr, (int)len, NULL, 0);
            wchar_t *all = (wchar_t *)malloc(((size_t)full + 1) * sizeof(wchar_t));
            if (!all) {
                free(out);
                return NULL;
            }
            MultiByteToWideChar(CP_UTF8, 0, (const char *)ptr, (int)len, all, full);
            memcpy(out, all, (size_t)need * sizeof(wchar_t));
            free(all);
            // Not one half of a pair at the end.
            if (need > 0 && out[need - 1] >= 0xD800 && out[need - 1] < 0xDC00) need--;
        }
    }
    out[need] = L'\0';
    *units = need;
    return out;
}

static size_t build_try_sizes(uint8_t requested, int *out, size_t max_out) {
    static const uint8_t presets[] = { 10, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 48, 56, 64, 72, 80, 96 };
    uint8_t s = requested;
    if (s < OC_TEXT_MIN_SIZE) s = OC_TEXT_MIN_SIZE;
    if (s > OC_TEXT_MAX_SIZE) s = OC_TEXT_MAX_SIZE;
    size_t n = 0;
    if (s <= 40) {
        for (int cur = (int)s; cur >= OC_TEXT_MIN_SIZE && n < max_out; cur -= 2) {
            out[n++] = cur;
        }
        if ((n == 0 || out[n - 1] != OC_TEXT_MIN_SIZE) && n < max_out) {
            out[n++] = OC_TEXT_MIN_SIZE;
        }
        return n;
    }
    if (n < max_out) out[n++] = (int)s;
    for (int i = (int)(sizeof(presets) / sizeof(presets[0])) - 1; i >= 0 && n < max_out; i--) {
        if (presets[i] > 40 && presets[i] < s) {
            out[n++] = (int)presets[i];
        }
    }
    for (int cur = 40; cur >= OC_TEXT_MIN_SIZE && n < max_out; cur -= 2) {
        out[n++] = cur;
    }
    return n;
}

static HFONT create_font(const wchar_t *family, int size, int bold, int italic, int underline) {
    LOGFONTW lf;
    memset(&lf, 0, sizeof(lf));
    // A negative height is the height of the characters in pixels.
    lf.lfHeight = -size;
    lf.lfWeight = bold ? FW_BOLD : FW_NORMAL;
    lf.lfItalic = italic ? TRUE : FALSE;
    lf.lfUnderline = underline ? TRUE : FALSE;
    lf.lfCharSet = DEFAULT_CHARSET;
    lf.lfOutPrecision = OUT_TT_PRECIS;
    lf.lfQuality = ANTIALIASED_QUALITY;
    lf.lfPitchAndFamily = DEFAULT_PITCH | FF_DONTCARE;
    wcsncpy(lf.lfFaceName, family, LF_FACESIZE - 1);
    lf.lfFaceName[LF_FACESIZE - 1] = L'\0';
    return CreateFontIndirectW(&lf);
}

// Select the font for the style in `dc`. With a family that the computer does not have, the
// font is that of the system. The caller deletes the result after it selected `*old` again.
static HFONT select_font(HDC dc, const wchar_t *family, int size, int bold, int italic, int underline, HGDIOBJ *old) {
    HFONT font = NULL;
    *old = NULL;
    if (family && family[0] != L'\0') {
        font = create_font(family, size, bold, italic, underline);
        if (font) {
            *old = SelectObject(dc, font);
            wchar_t actual[LF_FACESIZE];
            actual[0] = L'\0';
            GetTextFaceW(dc, LF_FACESIZE, actual);
            if (_wcsicmp(actual, family) == 0) return font;
            SelectObject(dc, *old);
            DeleteObject(font);
            font = NULL;
        }
    }
    font = create_font(OC_TEXT_DEFAULT_FAMILY, size, bold, italic, underline);
    if (font) *old = SelectObject(dc, font);
    return font;
}

static int text_width(HDC dc, const wchar_t *text, int len) {
    if (len <= 0) return 0;
    SIZE size = { 0, 0 };
    if (!GetTextExtentPoint32W(dc, text, len, &size)) return 0;
    return (int)size.cx;
}

// The number of units at the start of `text` that go in `width`. Not less than one character.
static int units_that_fit(HDC dc, const wchar_t *text, int len, int width) {
    int fit = 0;
    SIZE size = { 0, 0 };
    if (!GetTextExtentExPointW(dc, text, len, width, &fit, NULL, &size)) fit = len;
    if (fit < 1) fit = 1;
    if (fit > len) fit = len;
    // Not between the two halves of a pair.
    if (fit < len && text[fit] >= 0xDC00 && text[fit] < 0xE000 && fit > 1) fit--;
    if (fit == 1 && len > 1 && text[0] >= 0xD800 && text[0] < 0xDC00) fit = 2;
    return fit;
}

static void add_line(HDC dc, oc_layout_t *layout, const wchar_t *text, int start, int len) {
    while (len > 0 && iswspace(text[start + len - 1])) len--;
    if (layout->count >= OC_TEXT_MAX_LINES) {
        layout->more = 1;
        return;
    }
    oc_line_t *line = &layout->lines[layout->count++];
    line->start = start;
    line->len = len;
    line->width = text_width(dc, text + start, len);
    if (line->width > layout->max_width) layout->max_width = line->width;
}

// Break `text` into lines that go in `width`: at a line end, at a space, or in a word that is
// longer than the width. The font is that of `dc`.
static void layout_text(HDC dc, const wchar_t *text, int total, int width, oc_layout_t *layout) {
    memset(layout, 0, sizeof(*layout));
    TEXTMETRICW tm;
    memset(&tm, 0, sizeof(tm));
    GetTextMetricsW(dc, &tm);
    layout->line_height = (int)(tm.tmHeight + tm.tmExternalLeading);
    if (layout->line_height < 1) layout->line_height = 1;
    if (width < 1) width = 1;

    int pos = 0;
    while (pos <= total) {
        // One paragraph: to the next line end.
        int para_end = pos;
        while (para_end < total && text[para_end] != L'\n') para_end++;
        if (para_end == pos) {
            // An empty line. The text has no such line at its end.
            if (para_end < total) add_line(dc, layout, text, pos, 0);
        }
        int at = pos;
        while (at < para_end) {
            // No space at the start of a line after the first.
            if (at > pos) {
                while (at < para_end && text[at] == L' ') at++;
                if (at >= para_end) break;
            }
            int left = para_end - at;
            int fit = units_that_fit(dc, text + at, left, width);
            if (fit < left) {
                // Go back to the last space in the part that fits.
                int cut = fit;
                while (cut > 0 && text[at + cut] != L' ' && text[at + cut - 1] != L' ') cut--;
                if (cut > 0) fit = cut;
            }
            add_line(dc, layout, text, at, fit);
            at += fit;
        }
        if (para_end >= total) break;
        pos = para_end + 1;
    }
}

typedef struct {
    wchar_t names[1024][LF_FACESIZE];
    size_t count;
} oc_font_list_t;

static int CALLBACK font_family_cb(const LOGFONTW *lf, const TEXTMETRICW *tm, DWORD type, LPARAM lp) {
    (void)tm;
    oc_font_list_t *list = (oc_font_list_t *)lp;
    const wchar_t *name = lf->lfFaceName;
    // Only the fonts with outlines. A name with `@` is a font for vertical text.
    if ((type & TRUETYPE_FONTTYPE) == 0 || name[0] == L'\0' || name[0] == L'@' || name[0] == L'.') return 1;
    for (size_t i = 0; i < list->count; i++) {
        if (_wcsicmp(list->names[i], name) == 0) return 1;
    }
    if (list->count >= 1024) return 0;
    wcsncpy(list->names[list->count], name, LF_FACESIZE - 1);
    list->names[list->count][LF_FACESIZE - 1] = L'\0';
    list->count++;
    return 1;
}

static int cmp_font_names(const void *a, const void *b) {
    int order = _wcsicmp((const wchar_t *)a, (const wchar_t *)b);
    return order != 0 ? order : wcscmp((const wchar_t *)a, (const wchar_t *)b);
}

// Writes "name\tdisplay\n" lines into `out_buf`. Returns bytes written, or negative on error.
int64_t oc_text_font_families(uint8_t *out_buf, size_t out_cap) {
    oc_font_list_t *list = (oc_font_list_t *)calloc(1, sizeof(oc_font_list_t));
    if (!list) return -1;
    HDC dc = CreateCompatibleDC(NULL);
    if (!dc) {
        free(list);
        return -1;
    }
    LOGFONTW all;
    memset(&all, 0, sizeof(all));
    all.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW(dc, &all, font_family_cb, (LPARAM)list, 0);
    DeleteDC(dc);

    qsort(list->names, list->count, sizeof(list->names[0]), cmp_font_names);

    size_t pos = 0;
    for (size_t i = 0; i < list->count; i++) {
        char name[LF_FACESIZE * 4];
        int n = WideCharToMultiByte(CP_UTF8, 0, list->names[i], -1, name, (int)sizeof(name), NULL, NULL);
        if (n <= 1) continue;
        size_t nl = (size_t)n - 1;
        if (pos + nl + 1 + nl + 1 <= out_cap) {
            memcpy(out_buf + pos, name, nl);
            pos += nl;
            out_buf[pos++] = '\t';
            memcpy(out_buf + pos, name, nl);
            pos += nl;
            out_buf[pos++] = '\n';
        }
    }
    free(list);
    return (int64_t)pos;
}

uint32_t oc_text_band_height(
    const uint8_t *text_ptr,
    size_t text_len,
    const uint8_t *family_ptr,
    size_t family_len,
    uint8_t size,
    int32_t bold,
    int32_t italic,
    int32_t underline,
    uint32_t width,
    uint32_t surface_height
) {
    uint32_t limit = (uint32_t)((double)surface_height * OC_TEXT_BAND_PART);
    if (text_len == 0 || width == 0 || limit == 0) return 0;

    int total = 0;
    int family_units = 0;
    wchar_t *text = wide_dup(text_ptr, text_len, &total);
    wchar_t *family = wide_dup(family_ptr, family_len, &family_units);
    HDC dc = CreateCompatibleDC(NULL);
    oc_layout_t *layout = (oc_layout_t *)malloc(sizeof(oc_layout_t));
    if (!text || !family || !dc || !layout) {
        free(text);
        free(family);
        free(layout);
        if (dc) DeleteDC(dc);
        return 0;
    }

    int sizes[32];
    size_t n_sizes = build_try_sizes(size, sizes, 32);
    int max_h = limit > 2 * OC_TEXT_BAND_SPACE ? (int)(limit - 2 * OC_TEXT_BAND_SPACE) : 0;
    int best_h = max_h;

    for (size_t i = 0; i < n_sizes; i++) {
        HGDIOBJ old = NULL;
        HFONT font = select_font(dc, family, sizes[i], bold, italic, underline, &old);
        if (!font) continue;
        layout_text(dc, text, total, (int)width, layout);
        int h = layout->count * layout->line_height;
        SelectObject(dc, old);
        DeleteObject(font);
        best_h = h;
        if (h <= max_h) break;
    }

    free(layout);
    DeleteDC(dc);
    free(family);
    free(text);

    uint32_t band = (uint32_t)(best_h > 0 ? best_h : 0) + 2 * OC_TEXT_BAND_SPACE;
    return band < limit ? band : limit;
}

// Draw one line in white. With `ellipsis`, the line ends with the sign for more text, and it
// loses characters until it goes in `width`.
static void draw_line(HDC dc, const wchar_t *text, const oc_line_t *line, int width, int y, int ellipsis) {
    wchar_t buf[OC_TEXT_MAX_UNITS + 2];
    int len = line->len;
    if (len > OC_TEXT_MAX_UNITS) len = OC_TEXT_MAX_UNITS;
    memcpy(buf, text + line->start, (size_t)len * sizeof(wchar_t));
    int line_width = line->width;
    if (ellipsis) {
        while (1) {
            while (len > 0 && iswspace(buf[len - 1])) len--;
            buf[len] = 0x2026;
            line_width = text_width(dc, buf, len + 1);
            if (line_width <= width || len == 0) break;
            len--;
            if (len > 0 && buf[len - 1] >= 0xD800 && buf[len - 1] < 0xDC00) len--;
        }
        len++;
    }
    int x = (width - line_width) / 2;
    if (x < 0) x = 0;
    TextOutW(dc, x, y, buf, len);
}

// Draws UTF-8 text into a transparent straight-RGBA8 buffer of size `width * height * 4`.
// align: 0 = Top, 1 = Middle, 2 = Bottom.
int32_t oc_text_draw_label(
    const uint8_t *text_ptr,
    size_t text_len,
    const uint8_t *family_ptr,
    size_t family_len,
    uint8_t size,
    int32_t bold,
    int32_t italic,
    int32_t underline,
    uint8_t r,
    uint8_t g,
    uint8_t b,
    int32_t align,
    uint32_t width,
    uint32_t height,
    uint8_t *out_rgba,
    size_t out_len
) {
    size_t need = (size_t)width * (size_t)height * 4;
    if (!out_rgba || out_len < need || width == 0 || height == 0 || width > 16384 || height > 16384) return -1;
    memset(out_rgba, 0, need);
    if (!text_ptr || text_len == 0) return 0;

    int total = 0;
    int family_units = 0;
    wchar_t *text = wide_dup(text_ptr, text_len, &total);
    wchar_t *family = wide_dup(family_ptr, family_len, &family_units);
    oc_layout_t *layout = (oc_layout_t *)malloc(sizeof(oc_layout_t));
    HDC dc = CreateCompatibleDC(NULL);
    HBITMAP bitmap = NULL;
    uint8_t *pixels = NULL;
    if (dc) {
        BITMAPINFO info;
        memset(&info, 0, sizeof(info));
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = (LONG)width;
        // A negative height: the first row of the pixels is the top row.
        info.bmiHeader.biHeight = -(LONG)height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, (void **)&pixels, NULL, 0);
    }
    if (!text || !family || !layout || !dc || !bitmap || !pixels) {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        free(layout);
        free(family);
        free(text);
        return -1;
    }
    memset(pixels, 0, need);
    HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
    // White on black: the brightness of a pixel is then the part of it that the text covers.
    SetTextColor(dc, RGB(255, 255, 255));
    SetBkMode(dc, TRANSPARENT);
    SetTextAlign(dc, TA_LEFT | TA_TOP | TA_NOUPDATECP);

    int sizes[32];
    size_t n_sizes = build_try_sizes(size, sizes, 32);
    HFONT font = NULL;
    HGDIOBJ old_font = NULL;
    for (size_t i = 0; i < n_sizes; i++) {
        if (font) {
            SelectObject(dc, old_font);
            DeleteObject(font);
        }
        font = select_font(dc, family, sizes[i], bold, italic, underline, &old_font);
        if (!font) continue;
        layout_text(dc, text, total, (int)width, layout);
        int total_h = layout->count * layout->line_height;
        if (!layout->more && total_h <= (int)height && layout->max_width <= (int)width) break;
    }

    int32_t result = -1;
    if (font && layout->count > 0) {
        int line_h = layout->line_height;
        int max_lines = (int)height / line_h;
        if (max_lines < 1) max_lines = 1;
        int draw_count = layout->count;
        int truncate_last = layout->more;
        if (draw_count > max_lines) {
            draw_count = max_lines;
            truncate_last = 1;
        }
        int total_h = draw_count * line_h;
        int top;
        if (align == 0) {
            top = 0;
        } else if (align == 2) {
            top = (int)height - total_h;
        } else {
            top = ((int)height - total_h) / 2;
        }
        if (top < 0) top = 0;
        for (int i = 0; i < draw_count; i++) {
            int ellipsis = truncate_last && i == draw_count - 1;
            draw_line(dc, text, &layout->lines[i], (int)width, top + i * line_h, ellipsis);
        }
        GdiFlush();

        // The pixels of the bitmap are B, G, R and one byte with no content.
        size_t px_count = (size_t)width * (size_t)height;
        for (size_t i = 0; i < px_count; i++) {
            const uint8_t *src = pixels + i * 4;
            uint32_t cover = ((uint32_t)src[0] + (uint32_t)src[1] + (uint32_t)src[2] + 1) / 3;
            if (cover == 0) continue;
            uint8_t *dst = out_rgba + i * 4;
            dst[0] = r;
            dst[1] = g;
            dst[2] = b;
            dst[3] = (uint8_t)(cover > 255 ? 255 : cover);
        }
        result = 0;
    } else if (font) {
        result = 0;
    }

    if (font) {
        SelectObject(dc, old_font);
        DeleteObject(font);
    }
    SelectObject(dc, old_bitmap);
    DeleteObject(bitmap);
    DeleteDC(dc);
    free(layout);
    free(family);
    free(text);
    return result;
}
