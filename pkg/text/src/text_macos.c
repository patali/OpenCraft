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
#define OC_TEXT_MAX_SIZE 80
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

    // The bold face first, and then its italic face. A family with a bold face and no italic face
    // keeps its bold face, and the drawing slants it.
    if (bold) {
        CTFontRef heavy = CTFontCreateCopyWithSymbolicTraits(base, size, NULL, kCTFontTraitBold, kCTFontTraitBold);
        if (heavy) {
            CFRelease(base);
            base = heavy;
        }
    }
    if (italic) {
        CTFontRef slanted = CTFontCreateCopyWithSymbolicTraits(base, size, NULL, kCTFontTraitItalic, kCTFontTraitItalic);
        if (slanted) {
            CFRelease(base);
            base = slanted;
        } else {
            *needs_shear = 1;
        }
    }
    return base;
}

static size_t build_try_sizes(uint8_t requested, double *out, size_t max_out) {
    static const uint8_t presets[] = { 10, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 48, 56, 64, 72, 80 };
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

// What a label looks like, with its base font at the first size.
typedef struct {
    CTFontRef base;
    int shears;
    int underline;
    CGColorRef color;
} oc_label_t;

// The lines of a text at one font size, wrapped to a width. The lines belong to `frame`.
typedef struct {
    CTFrameRef frame;
    CFIndex count;
    double width;
    double height;
    // Room on the right for the slant of an italic with no face of its own.
    double shear;
} oc_layout_t;

static void layout_release(oc_layout_t *l) {
    if (l->frame) CFRelease(l->frame);
    l->frame = NULL;
}

static oc_layout_t layout_text(CFStringRef text, const oc_label_t *label, double size, uint32_t width) {
    oc_layout_t out = { NULL, 0, 0.0, 0.0, 0.0 };
    // A copy of the font at a different size needs no new search for the family.
    CTFontRef face = CTFontCreateCopyWithAttributes(label->base, size, NULL, NULL);
    if (!face) return out;
    out.shear = label->shears ? OC_TEXT_SLANT * CTFontGetAscent(face) : 0.0;
    double limit = fmax((double)width - out.shear, 1.0);
    CFAttributedStringRef attr = create_attr_string(text, face, label->color, label->underline);
    CTFramesetterRef setter = attr ? CTFramesetterCreateWithAttributedString(attr) : NULL;
    if (setter) {
        CGPathRef path = CGPathCreateWithRect(CGRectMake(0, 0, limit, OC_TEXT_TALL), NULL);
        out.frame = CTFramesetterCreateFrame(setter, CFRangeMake(0, 0), path, NULL);
        CGPathRelease(path);
        CFRelease(setter);
    }
    if (attr) CFRelease(attr);
    CFRelease(face);
    if (!out.frame) return out;

    CFArrayRef lines = CTFrameGetLines(out.frame);
    out.count = CFArrayGetCount(lines);
    double top = 0.0, bottom = 0.0;
    for (CFIndex i = 0; i < out.count; i++) {
        CGPoint origin;
        double ascent = 0.0, descent = 0.0;
        CTFrameGetLineOrigins(out.frame, CFRangeMake(i, 1), &origin);
        double w = CTLineGetTypographicBounds(CFArrayGetValueAtIndex(lines, i), &ascent, &descent, NULL);
        // The origins are from the bottom of the frame, and y goes up.
        if (i == 0) top = origin.y + ascent;
        bottom = origin.y - descent;
        out.width = fmax(out.width, w);
    }
    out.width += out.shear;
    // The underline draws below the descent.
    out.height = top - bottom + (label->underline ? OC_TEXT_UNDERLINE_PART * size : 0.0);
    return out;
}

static int layout_fits(const oc_layout_t *l, uint32_t width, uint32_t height) {
    return l->width <= (double)width + 0.5 && l->height <= (double)height + 0.5;
}

static int is_space(UniChar c) {
    return CFCharacterSetIsCharacterMember(CFCharacterSetGetPredefined(kCFCharacterSetWhitespaceAndNewline), c);
}

// The first `n` characters of the text and "…", with no space between them.
static CFStringRef cut_text(CFStringRef text, CFIndex n) {
    if (n > 0 && n < CFStringGetLength(text)) {
        // Do not divide a sign that has more than one code.
        n = CFStringGetRangeOfComposedCharactersAtIndex(text, n).location;
    }
    while (n > 0 && is_space(CFStringGetCharacterAtIndex(text, n - 1))) n--;
    CFMutableStringRef out = CFStringCreateMutable(kCFAllocatorDefault, 0);
    CFStringRef head = CFStringCreateWithSubstring(kCFAllocatorDefault, text, CFRangeMake(0, n));
    CFStringAppend(out, head);
    CFStringAppend(out, CFSTR("\u2026"));
    CFRelease(head);
    return out;
}

// The layout at the first size at which the text fits, or at the smallest size with the end of the
// text cut.
static oc_layout_t fit_text(CFStringRef text, const oc_label_t *label, uint8_t size, uint32_t width, uint32_t height) {
    double sizes[32];
    size_t count = build_try_sizes(size, sizes, 32);
    for (size_t i = 0; i < count; i++) {
        oc_layout_t l = layout_text(text, label, sizes[i], width);
        if (l.frame && layout_fits(&l, width, height)) return l;
        layout_release(&l);
    }
    double smallest = sizes[count - 1];
    CFIndex low = 0, high = CFStringGetLength(text) - 1;
    while (low < high) {
        CFIndex middle = (low + high + 1) / 2;
        CFStringRef cut = cut_text(text, middle);
        oc_layout_t l = layout_text(cut, label, smallest, width);
        CFRelease(cut);
        if (l.frame && layout_fits(&l, width, height)) low = middle;
        else high = middle - 1;
        layout_release(&l);
    }
    CFStringRef cut = cut_text(text, low);
    oc_layout_t l = layout_text(cut, label, smallest, width);
    CFRelease(cut);
    return l;
}

static oc_label_t make_label(const uint8_t *family, size_t family_len, uint8_t size, int bold, int italic,
                             int underline, uint8_t r, uint8_t g, uint8_t b) {
    CGFloat parts[4] = { r / 255.0, g / 255.0, b / 255.0, 1.0 };
    CGColorSpaceRef space = CGColorSpaceCreateDeviceRGB();
    oc_label_t label = { NULL, 0, underline, CGColorCreate(space, parts) };
    CGColorSpaceRelease(space);
    label.base = create_font_for_style((const char *)family, family_len, size, bold, italic, &label.shears);
    return label;
}

static void label_release(oc_label_t *label) {
    CGColorRelease(label->color);
    CFRelease(label->base);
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

    uint32_t space = 2 * OC_TEXT_BAND_SPACE;
    uint32_t room = limit > space ? limit - space : 0;
    double text_height = room;
    if (room > 0) {
        oc_label_t label = make_label(family_ptr, family_len, size, bold, italic, underline, 255, 255, 255);
        oc_layout_t l = fit_text(text, &label, size, width, room);
        text_height = fmin(ceil(l.height), room);
        layout_release(&l);
        label_release(&label);
    }
    CFRelease(text);

    uint32_t total = (uint32_t)text_height + space;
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
    CGContextRef ctx = CGBitmapContextCreate(out_rgba, width, height, 8, (size_t)width * 4, cs,
                                             kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(cs);
    if (!ctx) {
        CFRelease(text);
        return -1;
    }
    CGContextSetShouldAntialias(ctx, true);
    CGContextSetShouldSmoothFonts(ctx, false);

    oc_label_t label = make_label(family_ptr, family_len, size, bold, italic, underline, r, g, b);
    oc_layout_t l = fit_text(text, &label, size, width, height);
    CFRelease(text);
    double space = fmax((double)height - l.height, 0.0);
    double top = align == 0 ? 0.0 : align == 2 ? space : space / 2.0;
    CGContextSetTextMatrix(ctx, CGAffineTransformMake(1.0, 0.0, l.shear > 0.0 ? OC_TEXT_SLANT : 0.0, 1.0, 0.0, 0.0));
    CFArrayRef lines = l.frame ? CTFrameGetLines(l.frame) : NULL;
    double block_top = 0.0;
    for (CFIndex i = 0; i < l.count; i++) {
        CTLineRef line = CFArrayGetValueAtIndex(lines, i);
        CGPoint origin;
        double ascent = 0.0;
        CTFrameGetLineOrigins(l.frame, CFRangeMake(i, 1), &origin);
        double w = CTLineGetTypographicBounds(line, &ascent, NULL, NULL);
        if (i == 0) block_top = origin.y + ascent;
        // Whole pixels give sharp text. The slanted line moves left by half of the room of its slant.
        CGContextSetTextPosition(ctx, round(((double)width - w - l.shear) / 2.0),
                                 round((double)height - top - (block_top - origin.y)));
        CTLineDraw(line, ctx);
    }
    layout_release(&l);
    label_release(&label);
    CGContextRelease(ctx);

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
