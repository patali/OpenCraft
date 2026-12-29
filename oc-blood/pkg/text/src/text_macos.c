// Minimal macOS CoreText text layout and rasterization shim for OpenCraft.
// Renders UTF-8 labels (with system font fallback, synthetic italic shear, underline,
// step-down sizing, ellipsis truncation, and Apple Color Emoji) to straight RGBA8 buffers.

#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>

#define OC_TEXT_SLANT 0.2
#define OC_TEXT_UNDERLINE_PART 0.2
#define OC_TEXT_TALL 10000.0
#define OC_TEXT_MIN_SIZE 10
#define OC_TEXT_MAX_SIZE 96
#define OC_TEXT_BAND_SPACE 3
#define OC_TEXT_BAND_PART 0.4

typedef struct {
    char *name;
    char *display;
} oc_font_entry_t;

static int cmp_font_entries(const void *a, const void *b) {
    const oc_font_entry_t *fa = (const oc_font_entry_t *)a;
    const oc_font_entry_t *fb = (const oc_font_entry_t *)b;
    const char *da = fa->display;
    const char *db = fb->display;
    while (*da && *db) {
        int ca = tolower((unsigned char)*da);
        int cb = tolower((unsigned char)*db);
        if (ca != cb) return ca - cb;
        da++;
        db++;
    }
    if (*da != *db) return (unsigned char)*da - (unsigned char)*db;
    return strcmp(fa->display, fb->display);
}

static char *cfstr_to_utf8(CFStringRef s) {
    if (!s) return NULL;
    CFIndex len = CFStringGetLength(s);
    CFIndex max_size = CFStringGetMaximumSizeForEncoding(len, kCFStringEncodingUTF8) + 1;
    char *buf = (char *)malloc((size_t)max_size);
    if (!buf) return NULL;
    if (!CFStringGetCString(s, buf, max_size, kCFStringEncodingUTF8)) {
        free(buf);
        return NULL;
    }
    return buf;
}

static int is_blank_or_hidden(const char *s) {
    if (!s || s[0] == '\0' || s[0] == '.') return 1;
    while (*s) {
        if (!isspace((unsigned char)*s)) return 0;
        s++;
    }
    return 1;
}

static CTFontRef create_font_for_style(
    const char *family_utf8,
    size_t family_len,
    double size,
    int bold,
    int italic,
    int *needs_shear
) {
    *needs_shear = 0;
    CTFontRef base = NULL;
    if (family_utf8 && family_len > 0) {
        CFStringRef fam = CFStringCreateWithBytes(
            kCFAllocatorDefault,
            (const UInt8 *)family_utf8,
            (CFIndex)family_len,
            kCFStringEncodingUTF8,
            false
        );
        if (fam) {
            CFStringRef keys[1] = { kCTFontFamilyNameAttribute };
            CFTypeRef vals[1] = { fam };
            CFDictionaryRef attrs = CFDictionaryCreate(
                kCFAllocatorDefault,
                (const void **)keys,
                (const void **)vals,
                1,
                &kCFTypeDictionaryKeyCallBacks,
                &kCFTypeDictionaryValueCallBacks
            );
            if (attrs) {
                CTFontDescriptorRef desc = CTFontDescriptorCreateWithAttributes(attrs);
                if (desc) {
                    CTFontRef candidate = CTFontCreateWithFontDescriptor(desc, size, NULL);
                    CFStringRef actual = candidate ? CTFontCopyFamilyName(candidate) : NULL;
                    if (actual && CFStringCompare(actual, fam, kCFCompareCaseInsensitive) == kCFCompareEqualTo) {
                        base = candidate;
                        candidate = NULL;
                    }
                    if (actual) CFRelease(actual);
                    if (candidate) CFRelease(candidate);
                    CFRelease(desc);
                }
                CFRelease(attrs);
            }
            CFRelease(fam);
        }
    }
    if (!base) {
        CTFontUIFontType kind = bold ? kCTFontUIFontEmphasizedSystem : kCTFontUIFontSystem;
        base = CTFontCreateUIFontForLanguage(kind, size, NULL);
    }
    if (!base) {
        base = CTFontCreateWithName(CFSTR("Helvetica"), size, NULL);
    }

    CTFontSymbolicTraits want = 0;
    if (bold) want |= kCTFontTraitBold;
    if (italic) want |= kCTFontTraitItalic;

    if (want != 0) {
        CTFontRef styled = CTFontCreateCopyWithSymbolicTraits(base, size, NULL, want, want);
        if (styled) {
            CFRelease(base);
            base = styled;
        } else if (bold && italic) {
            CTFontRef bold_only = CTFontCreateCopyWithSymbolicTraits(base, size, NULL, kCTFontTraitBold, kCTFontTraitBold);
            if (bold_only) {
                CFRelease(base);
                base = bold_only;
            }
            *needs_shear = 1;
        } else if (italic) {
            *needs_shear = 1;
        }
    }
    return base;
}

static size_t build_try_sizes(uint8_t requested, double *out, size_t max_out) {
    static const uint8_t presets[] = { 10, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 48, 56, 64, 72, 80, 96 };
    uint8_t s = requested;
    if (s < OC_TEXT_MIN_SIZE) s = OC_TEXT_MIN_SIZE;
    if (s > OC_TEXT_MAX_SIZE) s = OC_TEXT_MAX_SIZE;
    size_t n = 0;
    if (s <= 40) {
        for (int cur = (int)s; cur >= OC_TEXT_MIN_SIZE && n < max_out; cur -= 2) {
            out[n++] = (double)cur;
        }
        if ((n == 0 || out[n - 1] != (double)OC_TEXT_MIN_SIZE) && n < max_out) {
            out[n++] = (double)OC_TEXT_MIN_SIZE;
        }
        return n;
    }
    if (n < max_out) out[n++] = (double)s;
    for (int i = (int)(sizeof(presets) / sizeof(presets[0])) - 1; i >= 0 && n < max_out; i--) {
        if (presets[i] > 40 && presets[i] < s) {
            out[n++] = (double)presets[i];
        }
    }
    for (int cur = 40; cur >= OC_TEXT_MIN_SIZE && n < max_out; cur -= 2) {
        out[n++] = (double)cur;
    }
    return n;
}

static CFAttributedStringRef create_attr_string(
    CFStringRef text,
    CTFontRef font,
    CGColorRef color,
    int underline
) {
    CFIndex len = CFStringGetLength(text);
    CFMutableAttributedStringRef attr = CFAttributedStringCreateMutable(kCFAllocatorDefault, len);
    if (!attr) return NULL;
    CFAttributedStringReplaceString(attr, CFRangeMake(0, 0), text);
    CFRange all = CFRangeMake(0, len);
    CFAttributedStringSetAttribute(attr, all, kCTFontAttributeName, font);
    CFAttributedStringSetAttribute(attr, all, kCTForegroundColorAttributeName, color);
    if (underline) {
        int32_t style = kCTUnderlineStyleSingle;
        CFNumberRef style_num = CFNumberCreate(kCFAllocatorDefault, kCFNumberSInt32Type, &style);
        CFAttributedStringSetAttribute(attr, all, kCTUnderlineStyleAttributeName, style_num);
        CFAttributedStringSetAttribute(attr, all, kCTUnderlineColorAttributeName, color);
        CFRelease(style_num);
    }
    return attr;
}

static CGSize measure_attr_height(CFAttributedStringRef attr, double width, double *out_line_count, CTFontRef font, int underline) {
    CTFramesetterRef fs = CTFramesetterCreateWithAttributedString(attr);
    if (!fs) {
        if (out_line_count) *out_line_count = 0;
        return CGSizeMake(0, 0);
    }
    CFRange fit = CFRangeMake(0, 0);
    CGSize constraints = CGSizeMake(width > 0 ? width : 1.0, OC_TEXT_TALL);
    CGSize sz = CTFramesetterSuggestFrameSizeWithConstraints(fs, CFRangeMake(0, 0), NULL, constraints, &fit);
    if (underline && font) {
        sz.height += CTFontGetSize(font) * OC_TEXT_UNDERLINE_PART;
    }
    if (out_line_count) {
        CGPathRef path = CGPathCreateWithRect(CGRectMake(0, 0, constraints.width, OC_TEXT_TALL), NULL);
        CTFrameRef frame = CTFramesetterCreateFrame(fs, CFRangeMake(0, 0), path, NULL);
        CFArrayRef lines = frame ? CTFrameGetLines(frame) : NULL;
        *out_line_count = lines ? (double)CFArrayGetCount(lines) : 0.0;
        if (frame) CFRelease(frame);
        CGPathRelease(path);
    }
    CFRelease(fs);
    return sz;
}

// Writes "name\tdisplay\n" lines into `out_buf`. Returns bytes written, or negative on error.
int64_t oc_text_font_families(uint8_t *out_buf, size_t out_cap) {
    CFArrayRef names = CTFontManagerCopyAvailableFontFamilyNames();
    if (!names) return 0;

    CFIndex count = CFArrayGetCount(names);
    oc_font_entry_t *entries = (oc_font_entry_t *)calloc((size_t)count, sizeof(oc_font_entry_t));
    if (!entries) {
        CFRelease(names);
        return -1;
    }
    size_t n = 0;
    for (CFIndex i = 0; i < count; i++) {
        CFStringRef display_cf = (CFStringRef)CFArrayGetValueAtIndex(names, i);
        char *display = cfstr_to_utf8(display_cf);
        if (is_blank_or_hidden(display)) {
            free(display);
            continue;
        }
        CFStringRef keys[1] = { kCTFontFamilyNameAttribute };
        CFTypeRef vals[1] = { display_cf };
        CFDictionaryRef attrs = CFDictionaryCreate(
            kCFAllocatorDefault, (const void **)keys, (const void **)vals, 1,
            &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks
        );
        char *name = NULL;
        if (attrs) {
            CTFontDescriptorRef desc = CTFontDescriptorCreateWithAttributes(attrs);
            if (desc) {
                CTFontRef f = CTFontCreateWithFontDescriptor(desc, 12.0, NULL);
                if (f) {
                    CFStringRef fam_name = CTFontCopyFamilyName(f);
                    name = cfstr_to_utf8(fam_name);
                    if (fam_name) CFRelease(fam_name);
                    CFRelease(f);
                }
                CFRelease(desc);
            }
            CFRelease(attrs);
        }
        if (is_blank_or_hidden(name) || strcmp(name, "system") == 0) {
            free(display);
            free(name);
            continue;
        }
        int dup = 0;
        for (size_t j = 0; j < n; j++) {
            if (strcmp(entries[j].name, name) == 0) {
                dup = 1;
                break;
            }
        }
        if (dup) {
            free(display);
            free(name);
            continue;
        }
        entries[n].name = name;
        entries[n].display = display;
        n++;
    }
    CFRelease(names);

    qsort(entries, n, sizeof(oc_font_entry_t), cmp_font_entries);

    size_t pos = 0;
    for (size_t i = 0; i < n; i++) {
        size_t nl = strlen(entries[i].name);
        size_t dl = strlen(entries[i].display);
        if (pos + nl + 1 + dl + 1 <= out_cap) {
            memcpy(out_buf + pos, entries[i].name, nl);
            pos += nl;
            out_buf[pos++] = '\t';
            memcpy(out_buf + pos, entries[i].display, dl);
            pos += dl;
            out_buf[pos++] = '\n';
        }
        free(entries[i].name);
        free(entries[i].display);
    }
    free(entries);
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

    CFStringRef text = CFStringCreateWithBytes(
        kCFAllocatorDefault, text_ptr, (CFIndex)text_len, kCFStringEncodingUTF8, false
    );
    if (!text) return 0;

    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGFloat comps[4] = { 1.0, 1.0, 1.0, 1.0 };
    CGColorRef color = CGColorCreate(cs, comps);

    double sizes[32];
    size_t n_sizes = build_try_sizes(size, sizes, 32);
    double max_h = limit > 2 * OC_TEXT_BAND_SPACE ? (double)(limit - 2 * OC_TEXT_BAND_SPACE) : 0.0;
    double best_h = max_h;

    for (size_t i = 0; i < n_sizes; i++) {
        int needs_shear = 0;
        CTFontRef font = create_font_for_style((const char *)family_ptr, family_len, sizes[i], bold, italic, &needs_shear);
        CFAttributedStringRef attr = create_attr_string(text, font, color, underline);
        if (attr) {
            CGSize sz = measure_attr_height(attr, (double)width, NULL, font, underline);
            best_h = ceil(sz.height);
            CFRelease(attr);
            CFRelease(font);
            if (sz.height <= max_h) break;
        } else {
            CFRelease(font);
        }
    }

    CGColorRelease(color);
    CGColorSpaceRelease(cs);
    CFRelease(text);

    uint32_t total = (uint32_t)best_h + 2 * OC_TEXT_BAND_SPACE;
    return total < limit ? total : limit;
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
    if (!out_rgba || out_len < need || width == 0 || height == 0) return -1;
    memset(out_rgba, 0, need);
    if (!text_ptr || text_len == 0) return 0;

    CFStringRef text = CFStringCreateWithBytes(
        kCFAllocatorDefault, text_ptr, (CFIndex)text_len, kCFStringEncodingUTF8, false
    );
    if (!text) return -1;

    CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
    CGFloat comps[4] = { (CGFloat)r / 255.0, (CGFloat)g / 255.0, (CGFloat)b / 255.0, 1.0 };
    CGColorRef color = CGColorCreate(cs, comps);

    double sizes[32];
    size_t n_sizes = build_try_sizes(size, sizes, 32);

    CTFontRef chosen_font = NULL;
    CFAttributedStringRef chosen_attr = NULL;
    CGSize chosen_size = CGSizeMake(0, 0);
    int chosen_shear = 0;

    for (size_t i = 0; i < n_sizes; i++) {
        int needs_shear = 0;
        CTFontRef font = create_font_for_style((const char *)family_ptr, family_len, sizes[i], bold, italic, &needs_shear);
        CFAttributedStringRef attr = create_attr_string(text, font, color, underline);
        if (!attr) {
            CFRelease(font);
            continue;
        }
        CGSize sz = measure_attr_height(attr, (double)width, NULL, font, underline);
        if (chosen_attr) CFRelease(chosen_attr);
        if (chosen_font) CFRelease(chosen_font);
        chosen_font = font;
        chosen_attr = attr;
        chosen_size = sz;
        chosen_shear = needs_shear;
        if (sz.height <= (double)height && sz.width <= (double)width + 0.5) {
            break;
        }
    }

    if (!chosen_attr || !chosen_font) {
        if (chosen_attr) CFRelease(chosen_attr);
        if (chosen_font) CFRelease(chosen_font);
        CGColorRelease(color);
        CGColorSpaceRelease(cs);
        CFRelease(text);
        return -1;
    }

    CGContextRef ctx = CGBitmapContextCreate(
        out_rgba,
        width,
        height,
        8,
        (size_t)width * 4,
        cs,
        kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big
    );
    if (!ctx) {
        CFRelease(chosen_attr);
        CFRelease(chosen_font);
        CGColorRelease(color);
        CGColorSpaceRelease(cs);
        CFRelease(text);
        return -1;
    }

    CGContextSetShouldAntialias(ctx, true);
    CGContextSetAllowsFontSmoothing(ctx, false);
    CGContextSetTextMatrix(ctx, CGAffineTransformIdentity);

    CTFramesetterRef fs = CTFramesetterCreateWithAttributedString(chosen_attr);
    CGPathRef path = CGPathCreateWithRect(CGRectMake(0, 0, (double)width, OC_TEXT_TALL), NULL);
    CTFrameRef frame = fs ? CTFramesetterCreateFrame(fs, CFRangeMake(0, 0), path, NULL) : NULL;
    CFArrayRef lines = frame ? CTFrameGetLines(frame) : NULL;
    CFIndex line_count = lines ? CFArrayGetCount(lines) : 0;

    if (line_count > 0) {
        double ascent = CTFontGetAscent(chosen_font);
        double descent = CTFontGetDescent(chosen_font);
        double leading = CTFontGetLeading(chosen_font);
        double line_h = ascent + descent + (leading > 0 ? leading : 0);
        double total_h = chosen_size.height;
        if (total_h < line_h) total_h = line_h;

        double top_y;
        if (align == 0) {
            top_y = (double)height;
        } else if (align == 2) {
            top_y = total_h;
            if (top_y > (double)height) top_y = (double)height;
        } else {
            top_y = ((double)height + total_h) * 0.5;
            if (top_y > (double)height) top_y = (double)height;
        }

        double max_lines = floor((double)height / (line_h > 1.0 ? line_h : 1.0));
        if (max_lines < 1.0) max_lines = 1.0;
        CFIndex draw_count = line_count;
        int truncate_last = 0;
        if ((double)draw_count > max_lines) {
            draw_count = (CFIndex)max_lines;
            truncate_last = 1;
        }

        CGPoint *origins = (CGPoint *)calloc((size_t)line_count, sizeof(CGPoint));
        if (origins) {
            CTFrameGetLineOrigins(frame, CFRangeMake(0, line_count), origins);
            double first_origin_y = origins[0].y;
            for (CFIndex i = 0; i < draw_count; i++) {
                CTLineRef line = (CTLineRef)CFArrayGetValueAtIndex(lines, i);
                CTLineRef draw_line = line;
                CTLineRef owned_trunc = NULL;
                if (truncate_last && i == draw_count - 1) {
                    CFAttributedStringRef ell_attr = create_attr_string(CFSTR("…"), chosen_font, color, underline);
                    if (ell_attr) {
                        CTLineRef ell_token = CTLineCreateWithAttributedString(ell_attr);
                        CFRelease(ell_attr);
                        if (ell_token) {
                            owned_trunc = CTLineCreateTruncatedLine(line, (double)width, kCTLineTruncationEnd, ell_token);
                            CFRelease(ell_token);
                            if (owned_trunc) draw_line = owned_trunc;
                        }
                    }
                }
                double lw = CTLineGetTypographicBounds(draw_line, NULL, NULL, NULL);
                double pen_x = ((double)width - lw) * 0.5;
                if (pen_x < 0.0) pen_x = 0.0;
                double baseline_y = (top_y - ascent) - (first_origin_y - origins[i].y);

                CGContextSaveGState(ctx);
                if (chosen_shear) {
                    CGAffineTransform tm = CGAffineTransformMake(1.0, 0.0, OC_TEXT_SLANT, 1.0, pen_x, baseline_y);
                    CGContextSetTextMatrix(ctx, tm);
                    CGContextSetTextPosition(ctx, 0.0, 0.0);
                } else {
                    CGContextSetTextMatrix(ctx, CGAffineTransformIdentity);
                    CGContextSetTextPosition(ctx, pen_x, baseline_y);
                }
                CTLineDraw(draw_line, ctx);
                CGContextRestoreGState(ctx);

                if (owned_trunc) CFRelease(owned_trunc);
            }
            free(origins);
        }
    }

    if (frame) CFRelease(frame);
    CGPathRelease(path);
    if (fs) CFRelease(fs);
    CGContextRelease(ctx);
    CFRelease(chosen_attr);
    CFRelease(chosen_font);
    CGColorRelease(color);
    CGColorSpaceRelease(cs);
    CFRelease(text);

    // Unpremultiply alpha so the output is straight RGBA8 matching oc.engine's compositor.
    size_t px_count = (size_t)width * (size_t)height;
    for (size_t i = 0; i < px_count; i++) {
        uint8_t *p = out_rgba + i * 4;
        uint32_t a = p[3];
        if (a > 0 && a < 255) {
            uint32_t rr = ((uint32_t)p[0] * 255 + a / 2) / a;
            uint32_t gg = ((uint32_t)p[1] * 255 + a / 2) / a;
            uint32_t bb = ((uint32_t)p[2] * 255 + a / 2) / a;
            p[0] = (uint8_t)(rr > 255 ? 255 : rr);
            p[1] = (uint8_t)(gg > 255 ? 255 : gg);
            p[2] = (uint8_t)(bb > 255 ? 255 : bb);
        }
    }
    return 0;
}
