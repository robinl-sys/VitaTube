#include "text.h"
#include "text_tables.h"
#include "shape.h"
#include "log.h"

#include <stdio.h>
#include <string.h>
#include <fribidi/fribidi.h>

#define FONT_PATH "app0:assets/fonts/NotoSans-Medium.ttf"
/* Noto Emoji, with U+1F000 to U+1FAFF moved to U+E000 */
#define EMOJI_PATH "app0:assets/fonts/NotoEmoji-VitaTube.ttf"
#define EMOJI_PX 30
/* height at scale 1 of the vector fonts of the console */
#define PVF_PX 18.0f

/* vita2d caches every glyph at the size it was first drawn with and rescales
 * it afterwards, so each pixel size needs its own font object. */
static const int s_sizes[] = { 16, 18, 20, 23, 26, 32, 38, 56 };
#define SIZE_COUNT (sizeof(s_sizes) / sizeof(s_sizes[0]))

static vita2d_font *s_fonts[SIZE_COUNT];

static unsigned int size_index(float scale)
{
    float want = scale <= 0.52f ? 16.0f : scale * 30.0f;
    unsigned int i = 0;
    while (i + 1 < SIZE_COUNT && want > (s_sizes[i] + s_sizes[i + 1]) * 0.5f) i++;
    return i;
}

int text_px(float scale)
{
    return s_sizes[size_index(scale)];
}

static unsigned int utf8_next(const char *s, unsigned int *cp)
{
    const unsigned char *p = (const unsigned char *)s;
    unsigned int n = 1, c = p[0];
    if (c >= 0xF0) { n = 4; c &= 0x07; }
    else if (c >= 0xE0) { n = 3; c &= 0x0F; }
    else if (c >= 0xC0) { n = 2; c &= 0x1F; }
    for (unsigned int i = 1; i < n; i++) {
        if ((p[i] & 0xC0) != 0x80) { *cp = '?'; return i; }
        c = (c << 6) | (p[i] & 0x3F);
    }
    *cp = c;
    return n;
}

/* The console's own fonts for what the bundled ones lack. The library keeps
 * every character it has drawn in a texture of fixed size, and leaves out what
 * no longer fits; so the font is loaded anew before that happens. */
enum { FONT_BUNDLED, FONT_EMOJI, FONT_JAPANESE, FONT_KOREAN, FONT_CHINESE, FONT_COUNT,
       FONT_SHAPED = FONT_COUNT, FONT_NONE = FONT_SHAPED + SHAPE_COUNT };
#define GLYPH_LIMIT 360
#define FRAMES_BETWEEN_LOADS 600

static struct {
    void *font;
    int wanted, failed;
    unsigned int glyphs, loaded_at;
    unsigned int seen[65536 / 32];
} s_system[FONT_COUNT];
static unsigned int s_frame;

static void load_system_font(int which)
{
    if (which == FONT_EMOJI) {
        s_system[which].font = vita2d_load_font_file(EMOJI_PATH);
    } else if (which == FONT_JAPANESE) {
        s_system[which].font = vita2d_load_default_pgf();
    } else {
        vita2d_system_pvf_config config = {
            which == FONT_KOREAN ? SCE_PVF_LANGUAGE_K : SCE_PVF_LANGUAGE_C, NULL
        };
        s_system[which].font = vita2d_load_system_pvf(1, &config);
    }
    s_system[which].failed = s_system[which].font == NULL;
    s_system[which].glyphs = 0;
    s_system[which].loaded_at = s_frame;
    memset(s_system[which].seen, 0, sizeof(s_system[which].seen));
    vt_log(VT_LOG_INFO, "[Text] font %d: %s", which, s_system[which].font ? "loaded" : "failed");
}

static void free_system_font(int which)
{
    void *font = s_system[which].font;
    if (!font) return;
    if (which == FONT_EMOJI) vita2d_free_font(font);
    else if (which == FONT_JAPANESE) vita2d_free_pgf(font);
    else vita2d_free_pvf(font);
    s_system[which].font = NULL;
}

void text_init(void)
{
    for (unsigned int i = 0; i < SIZE_COUNT; i++) {
        s_fonts[i] = vita2d_load_font_file(FONT_PATH);
    }
    load_system_font(FONT_EMOJI);
    load_system_font(FONT_JAPANESE);
}

void text_update(void)
{
    ++s_frame;
    shape_update();
    for (int i = FONT_EMOJI; i < FONT_COUNT; ++i) {
        if (!s_system[i].font) {
            if (s_system[i].wanted && !s_system[i].failed) load_system_font(i);
        } else if (s_system[i].glyphs > GLYPH_LIMIT &&
                   s_frame - s_system[i].loaded_at > FRAMES_BETWEEN_LOADS) {
            vita2d_wait_rendering_done();
            free_system_font(i);
            load_system_font(i);
        }
    }
}

void text_shutdown(void)
{
    for (unsigned int i = 0; i < SIZE_COUNT; i++) {
        if (s_fonts[i]) vita2d_free_font(s_fonts[i]);
        s_fonts[i] = NULL;
    }
    for (int i = FONT_EMOJI; i < FONT_COUNT; ++i) free_system_font(i);
    shape_shutdown();
}

static int is_ideograph(unsigned int cp)
{
    return (cp >= 0x4E00 && cp < 0xA000) || (cp >= 0x3400 && cp < 0x4DC0) ||
           (cp >= 0xF900 && cp < 0xFB00);
}

static int japanese_has(unsigned int cp)
{
    if (cp < 0x4E00 || cp >= 0xA000) return cp >= 0xF900;
    return s_japanese_han[(cp - 0x4E00) / 32] >> ((cp - 0x4E00) % 32) & 1;
}

/* Text with ideographs that the Japanese font lacks, and without kana, is
 * Chinese; it is then drawn in one font as a whole. */
static int is_chinese(const char *s)
{
    int foreign = 0;
    unsigned int cp;
    while (*s) {
        s += utf8_next(s, &cp);
        if (cp >= 0x3041 && cp < 0x3100) return 0;
        if (is_ideograph(cp) && !japanese_has(cp)) foreign = 1;
    }
    return foreign;
}

/* Letters in a decorative style, as used in titles, become plain ones. */
static unsigned int plain_letter(unsigned int cp)
{
    if (cp >= 0x1D400 && cp < 0x1D6A4) {
        unsigned int n = (cp - 0x1D400) % 52;
        return n < 26 ? 'A' + n : 'a' + n - 26;
    }
    if (cp >= 0x1D7CE && cp < 0x1D800) return '0' + (cp - 0x1D7CE) % 10;
    if (cp >= 0x1F1E6 && cp < 0x1F200) return 'A' + cp - 0x1F1E6;          /* flags */
    if (cp >= 0x1F130 && cp < 0x1F14A) return 'A' + cp - 0x1F130;
    if (cp >= 0x1F150 && cp < 0x1F16A) return 'A' + cp - 0x1F150;
    if (cp >= 0x1F170 && cp < 0x1F18A && cp != 0x1F17F) return 'A' + cp - 0x1F170;
    if (cp >= 0x24B6 && cp < 0x24D0) return 'A' + cp - 0x24B6;
    if (cp >= 0x24D0 && cp < 0x24EA) return 'a' + cp - 0x24D0;
    if (cp >= 0x2100 && cp < 0x2150) {
        for (unsigned int i = 0; i < sizeof(s_styled) / sizeof(s_styled[0]); ++i) {
            if (s_styled[i].sign == cp) return (unsigned char)s_styled[i].plain;
        }
    }
    return cp;
}

static int shaped_script(unsigned int c)
{
    if (c >= 0x0590 && c < 0x0600) return SHAPE_HEBREW;
    if (c >= 0x0600 && c < 0x0700) return SHAPE_ARABIC;
    if ((c >= 0x0750 && c < 0x0780) || (c >= 0x08A0 && c < 0x0900)) return SHAPE_ARABIC;
    if (c >= 0x0900 && c < 0x0980) return SHAPE_DEVANAGARI;
    if (c >= 0x0E00 && c < 0x0E80) return SHAPE_THAI;
    if (c >= 0x1CD0 && c < 0x1D00) return SHAPE_DEVANAGARI;
    if (c >= 0xA8E0 && c < 0xA900) return SHAPE_DEVANAGARI;
    if (c >= 0xFB1D && c < 0xFB50) return SHAPE_HEBREW;
    if ((c >= 0xFB50 && c < 0xFE00) || (c >= 0xFE70 && c < 0xFEFF)) return SHAPE_ARABIC;
    return -1;
}

/* The font for a character, which may be replaced by another one. */
static int font_for(unsigned int *cp, int chinese)
{
    unsigned int c = *cp = plain_letter(*cp);
    if ((c >= 0x200B && c < 0x2010) || c == 0x2060 || (c >= 0xFE00 && c < 0xFE10) ||
        c == 0xFEFF || c == 0x20E3 || (c >= 0x1F3FB && c < 0x1F400) || c >= 0xE0000) {
        return FONT_NONE;       /* joiners, variants and skin tones */
    }
    int script = shaped_script(c);
    if (script >= 0) return FONT_SHAPED + script;
    if (c < 0x2070 || (c >= 0x20A0 && c < 0x20D0)) return FONT_BUNDLED;
    if (c >= 0x2000 && c < 0x3300 &&
        (s_emoji_signs[(c - 0x2000) / 32] >> ((c - 0x2000) % 32) & 1)) return FONT_EMOJI;
    if (c >= 0x1F000 && c < 0x1FB00) {
        *cp = c - 0x1F000 + 0xE000;     /* the library knows 16 bits only */
        return FONT_EMOJI;
    }
    if (c > 0xFFFF) {
        *cp = '?';
        return FONT_BUNDLED;
    }
    if ((c >= 0xAC00 && c < 0xD7B0) || (c >= 0x1100 && c < 0x1200) ||
        (c >= 0x3130 && c < 0x3190)) return FONT_KOREAN;
    if (c >= 0x3100 && c < 0x3130) return FONT_CHINESE;
    if (is_ideograph(c) && (chinese || !japanese_has(c))) return FONT_CHINESE;
    return FONT_JAPANESE;
}

static unsigned int put_utf8(char *out, unsigned int cp)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | cp >> 6);
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    out[0] = (char)(0xE0 | cp >> 12);
    out[1] = (char)(0x80 | (cp >> 6 & 0x3F));
    out[2] = (char)(0x80 | (cp & 0x3F));
    return 3;
}

static int draw_run(int draw, int which, int rtl, float x, float y, unsigned int color,
                    unsigned int size, const char *run)
{
    int px = s_sizes[size];
    if (which >= FONT_SHAPED) {
        return shape_text(draw, which - FONT_SHAPED, rtl, x, y, color, px, run);
    }
    if (which != FONT_BUNDLED && !s_system[which].font) {
        s_system[which].wanted = 1;
        which = FONT_JAPANESE;      /* for this frame, or if there is no such font */
    }
    void *font = which == FONT_BUNDLED ? s_fonts[size] : s_system[which].font;
    if (!font) return 0;

    if (which == FONT_BUNDLED) {
        if (draw) vita2d_font_draw_text(font, (int)x, (int)y, color, px, run);
        return vita2d_font_text_width(font, px, run);
    }
    if (which == FONT_EMOJI) {
        /* drawn from one size, which has to be the first one asked for */
        vita2d_font_text_width(font, EMOJI_PX, run);
        if (draw) vita2d_font_draw_text(font, (int)x, (int)(y + px * 0.08f), color, px, run);
        return vita2d_font_text_width(font, px, run);
    }
    if (which == FONT_JAPANESE) {
        float scale = (float)px / 22.0f;
        if (draw) vita2d_pgf_draw_text(font, (int)x, (int)y, color, scale, run);
        return vita2d_pgf_text_width(font, scale, run);
    }
    float scale = (float)px / PVF_PX;
    /* these sit a little lower than the others */
    if (draw) vita2d_pvf_draw_text(font, (int)x, (int)(y - px * 0.06f), color, scale, run);
    return vita2d_pvf_text_width(font, scale, run);
}

typedef struct {
    int font, joined, chinese;
} Reader;

/* The next character to draw and its font; FONT_NONE at the end. */
static int next_char(const char **s, Reader *r, unsigned int *cp)
{
    while (**s) {
        *s += utf8_next(*s, cp);
        /* joiners decide on the form of letters in these scripts */
        if ((*cp == 0x200C || *cp == 0x200D) && r->font >= FONT_SHAPED) return r->font;
        int joiner = *cp == 0x200D;
        int which = font_for(cp, r->chinese);
        /* of several emoji joined into one, the first has to do */
        int leave_out = which == FONT_NONE || (r->joined && which == FONT_EMOJI);
        if (joiner || which != FONT_NONE) r->joined = joiner;
        if (leave_out) continue;
        r->font = which;
        if (which < FONT_COUNT && which != FONT_BUNDLED &&
            !(s_system[which].seen[*cp / 32] >> (*cp % 32) & 1)) {
            s_system[which].seen[*cp / 32] |= 1u << (*cp % 32);
            ++s_system[which].glyphs;
        }
        return which;
    }
    return FONT_NONE;
}

typedef struct {
    int draw;
    float x, y;
    unsigned int color, size, len;
    int font, rtl;
    char run[256];
} Pen;

static void pen_flush(Pen *p)
{
    if (!p->len) return;
    p->run[p->len] = '\0';
    p->x += (float)draw_run(p->draw, p->font, p->rtl, p->x, p->y, p->color, p->size, p->run);
    p->len = 0;
}

static void pen_put(Pen *p, int font, int rtl, unsigned int cp)
{
    if (font != p->font || rtl != p->rtl || p->len + 4 > sizeof(p->run)) pen_flush(p);
    p->font = font;
    p->rtl = rtl;
    p->len += put_utf8(p->run + p->len, cp);
}

static int is_right_to_left(const char *s)
{
    unsigned int cp;
    while (*s) {
        s += utf8_next(s, &cp);
        int script = shaped_script(cp);
        if (script == SHAPE_ARABIC || script == SHAPE_HEBREW) return 1;
    }
    return 0;
}

/* Text with Arabic or Hebrew in it: pieces of one direction and font, put into
 * the order in which they are seen from left to right. */
#define BIDI_MAX 400
static void draw_bidi(Pen *pen, Reader *reader, const char *s)
{
    static FriBidiChar text[BIDI_MAX];
    static FriBidiCharType types[BIDI_MAX];
    static FriBidiBracketType brackets[BIDI_MAX];
    static FriBidiLevel levels[BIDI_MAX];
    static unsigned char fonts[BIDI_MAX];
    static struct { short start, end; } runs[BIDI_MAX];
    int n = 0, count = 0;
    unsigned int cp;

    while (n < BIDI_MAX) {
        int which = next_char(&s, reader, &cp);
        if (which == FONT_NONE) break;
        text[n] = cp;
        fonts[n++] = (unsigned char)which;
    }
    if (!n) return;
    FriBidiParType base = FRIBIDI_PAR_ON;
    fribidi_get_bidi_types(text, n, types);
    fribidi_get_bracket_types(text, n, types, brackets);
    int top = fribidi_get_par_embedding_levels_ex(types, brackets, n, &base, levels) - 1;
    if (top < 0) memset(levels, 0, sizeof(levels));

    for (int i = 0; i < n; ++i) {
        if (!i || levels[i] != levels[i - 1] || fonts[i] != fonts[i - 1]) {
            runs[count++].start = (short)i;
        }
        runs[count - 1].end = (short)(i + 1);
    }
    for (int level = top; level > 0; --level) {
        for (int i = 0; i < count; ++i) {
            int j = i;
            while (j < count && levels[runs[j].start] >= level) ++j;
            for (int a = i, b = j - 1; a < b; ++a, --b) {
                short start = runs[a].start, end = runs[a].end;
                runs[a] = runs[b];
                runs[b].start = start;
                runs[b].end = end;
            }
            if (j > i) i = j - 1;
        }
    }
    for (int i = 0; i < count; ++i) {
        int start = runs[i].start, end = runs[i].end;
        int rtl = levels[start] & 1, font = fonts[start];
        pen_flush(pen);
        for (int k = 0; k < end - start; ++k) {
            /* the layout of these scripts turns the letters around itself */
            if (!rtl || font >= FONT_SHAPED) {
                pen_put(pen, font, rtl, text[start + k]);
            } else {
                FriBidiChar mirrored = text[end - 1 - k];
                fribidi_get_mirror_char(mirrored, &mirrored);
                pen_put(pen, font, rtl, mirrored);
            }
        }
    }
}

static int draw_runs(int draw, float x, float y, unsigned int color,
                     float scale, const char *s)
{
    if (!s || !s[0]) return 0;
    Reader reader = { FONT_BUNDLED, 0, is_chinese(s) };
    Pen pen;
    pen.draw = draw;
    pen.x = x;
    pen.y = y;
    pen.color = color;
    pen.size = size_index(scale);
    pen.len = 0;
    pen.font = FONT_BUNDLED;
    pen.rtl = 0;

    if (is_right_to_left(s)) {
        draw_bidi(&pen, &reader, s);
    } else {
        unsigned int cp;
        int which;
        while ((which = next_char(&s, &reader, &cp)) != FONT_NONE) pen_put(&pen, which, 0, cp);
    }
    pen_flush(&pen);
    return (int)(pen.x - x);
}

/* The library's projection, which every one of its draw calls uses. */
extern float _vita2d_ortho_matrix[16];

void text_begin_portrait(int clockwise)
{
    float *m = _vita2d_ortho_matrix;
    float sx = 2.0f / 960.0f, sy = -2.0f / 544.0f;
    m[0] = m[5] = 0.0f;
    m[4] = clockwise ? -sx : sx;
    m[12] = clockwise ? 1.0f : -1.0f;
    m[1] = clockwise ? sy : -sy;
    m[13] = clockwise ? 1.0f : -1.0f;
}

void text_end_portrait(void)
{
    float *m = _vita2d_ortho_matrix;
    m[0] = 2.0f / 960.0f;
    m[5] = -2.0f / 544.0f;
    m[4] = m[1] = 0.0f;
    m[12] = -1.0f;
    m[13] = 1.0f;
}

void text_draw(float x, float y, unsigned int color, float scale, const char *s)
{
    draw_runs(1, x, y, color, scale, s);
}

int text_width(float scale, const char *s)
{
    return draw_runs(0, 0.0f, 0.0f, 0, scale, s);
}

unsigned int text_fit(float scale, const char *src, float max_w,
                      char *out, unsigned int out_size)
{
    if (!out || out_size < 4) return 0;
    if (!src) src = "";
    snprintf(out, out_size, "%s", src);
    if (strlen(src) < out_size && text_width(scale, out) <= max_w) {
        return (unsigned int)strlen(src);
    }

    unsigned int keep = 0, cp;
    while (src[keep]) {
        unsigned int n = utf8_next(src + keep, &cp);
        if (keep + n + 4 > out_size) break;
        memcpy(out, src, keep + n);
        strcpy(out + keep + n, "...");
        if (text_width(scale, out) > max_w) break;
        keep += n;
    }
    memcpy(out, src, keep);
    strcpy(out + keep, "...");
    return keep;
}
