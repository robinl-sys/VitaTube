#include "shape.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vita2d.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include <harfbuzz/hb.h>
#include <harfbuzz/hb-ot.h>

#define FONT_DIR "app0:assets/fonts/"

static const struct { const char *path; hb_script_t script; } s_scripts[SHAPE_COUNT] = {
    { FONT_DIR "NotoSansThai-Medium.ttf", HB_SCRIPT_THAI },
    { FONT_DIR "NotoSansArabic-Medium.ttf", HB_SCRIPT_ARABIC },
    { FONT_DIR "NotoSansHebrew-Medium.ttf", HB_SCRIPT_HEBREW },
    { FONT_DIR "NotoSansDevanagari-Medium.ttf", HB_SCRIPT_DEVANAGARI },
};

static struct {
    int tried;
    unsigned char *data;
    FT_Face face;
    hb_font_t *font;
    int units;                      /* per em */
} s_faces[SHAPE_COUNT];
static FT_Library s_freetype;

/* Laid out pieces of text, mostly words, in font units. */
typedef struct { unsigned short glyph; short x, y; } Placed;
typedef struct {
    char *text;
    Placed *glyphs;
    unsigned int count;
    int width;
    unsigned char script, rtl;
} Layout;
#define LAYOUTS 256
static Layout s_layouts[LAYOUTS];

/* Drawn glyphs, in rows from top to bottom of the texture. */
typedef struct {
    unsigned int key;               /* 0 = free */
    unsigned short x, y, w, h;
    short left, top;
} Glyph;
#define ATLAS_SIZE 512
#define GLYPHS 1024                 /* a power of two */
#define GLYPHS_USED_MAX 768
#define FRAMES_BETWEEN_RESETS 60
static vita2d_texture *s_atlas;
static Glyph s_glyphs[GLYPHS];
static unsigned int s_glyph_count, s_row_x, s_row_y, s_row_h;
static int s_full;
static unsigned int s_frame, s_reset_at;

static int load_face(int script)
{
    if (s_faces[script].tried) return s_faces[script].font != NULL;
    s_faces[script].tried = 1;
    if (!s_freetype && FT_Init_FreeType(&s_freetype)) return 0;

    long size = 0;
    unsigned char *data = NULL;
    FILE *file = fopen(s_scripts[script].path, "rb");
    if (file) {
        fseek(file, 0, SEEK_END);
        size = ftell(file);
        rewind(file);
        data = size > 0 ? malloc((size_t)size) : NULL;
        if (data && fread(data, 1, (size_t)size, file) != (size_t)size) {
            free(data);
            data = NULL;
        }
        fclose(file);
    }
    FT_Face face = NULL;
    if (data && FT_New_Memory_Face(s_freetype, data, size, 0, &face) == 0) {
        hb_blob_t *blob = hb_blob_create((const char *)data, (unsigned int)size,
                                         HB_MEMORY_MODE_READONLY, NULL, NULL);
        hb_face_t *hb_face = hb_face_create(blob, 0);
        s_faces[script].font = hb_font_create(hb_face);
        hb_ot_font_set_funcs(s_faces[script].font);
        hb_face_destroy(hb_face);
        hb_blob_destroy(blob);
        s_faces[script].face = face;
        s_faces[script].units = face->units_per_EM ? face->units_per_EM : 1000;
        s_faces[script].data = data;
    } else {
        free(data);
    }
    vt_log(VT_LOG_INFO, "[Text] script %d: %s", script, face ? "loaded" : "failed");
    return s_faces[script].font != NULL;
}

static void free_layout(Layout *l)
{
    free(l->text);
    free(l->glyphs);
    memset(l, 0, sizeof(*l));
}

static const Layout *layout_for(int script, int rtl, const char *text)
{
    unsigned int hash = 2166136261u ^ (unsigned int)(script * 2 + rtl);
    for (const char *p = text; *p; ++p) hash = (hash ^ (unsigned char)*p) * 16777619u;
    Layout *l = &s_layouts[(hash ^ hash >> 16) % LAYOUTS];
    if (l->text && l->script == script && l->rtl == rtl && strcmp(l->text, text) == 0) return l;

    free_layout(l);
    hb_buffer_t *buffer = hb_buffer_create();
    hb_buffer_add_utf8(buffer, text, -1, 0, -1);
    hb_buffer_set_direction(buffer, rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_set_script(buffer, s_scripts[script].script);
    hb_shape(s_faces[script].font, buffer, NULL, 0);

    unsigned int count = 0;
    hb_glyph_info_t *info = hb_buffer_get_glyph_infos(buffer, &count);
    hb_glyph_position_t *pos = hb_buffer_get_glyph_positions(buffer, &count);
    l->text = strdup(text);
    l->glyphs = malloc((count ? count : 1) * sizeof(*l->glyphs));
    if (!l->text || !l->glyphs || !info || !pos) {
        free_layout(l);
        hb_buffer_destroy(buffer);
        return NULL;
    }
    for (unsigned int i = 0; i < count; ++i) {
        l->glyphs[i].glyph = (unsigned short)info[i].codepoint;
        l->glyphs[i].x = (short)(l->width + pos[i].x_offset);
        l->glyphs[i].y = (short)pos[i].y_offset;
        l->width += pos[i].x_advance;
    }
    l->count = count;
    l->script = (unsigned char)script;
    l->rtl = (unsigned char)rtl;
    hb_buffer_destroy(buffer);
    return l;
}

static const Glyph *glyph_for(int script, int px, unsigned int glyph)
{
    unsigned int key = 0x80000000u | (unsigned int)script << 24 |
                       (unsigned int)(px & 0xFF) << 16 | glyph;
    unsigned int i = (key * 2654435761u) >> 22;
    while (s_glyphs[i].key) {
        if (s_glyphs[i].key == key) return &s_glyphs[i];
        i = (i + 1) % GLYPHS;
    }
    if (s_full) return NULL;
    if (!s_atlas) {
        s_atlas = vita2d_create_empty_texture_format(ATLAS_SIZE, ATLAS_SIZE,
                                                     SCE_GXM_TEXTURE_FORMAT_U8_R111);
        if (!s_atlas) return NULL;
    }

    FT_Face face = s_faces[script].face;
    if (FT_Set_Pixel_Sizes(face, 0, (FT_UInt)px) ||
        FT_Load_Glyph(face, glyph, FT_LOAD_RENDER | FT_LOAD_NO_HINTING)) return NULL;
    const FT_Bitmap *bitmap = &face->glyph->bitmap;
    unsigned int w = bitmap->width, h = bitmap->rows;
    if (w + 1 > ATLAS_SIZE || h + 1 > ATLAS_SIZE) return NULL;
    if (s_row_x + w + 1 > ATLAS_SIZE) {
        s_row_y += s_row_h;
        s_row_x = s_row_h = 0;
    }
    if (s_row_y + h + 1 > ATLAS_SIZE || s_glyph_count >= GLYPHS_USED_MAX) {
        s_full = 1;
        return NULL;
    }
    unsigned char *out = vita2d_texture_get_datap(s_atlas);
    unsigned int stride = vita2d_texture_get_stride(s_atlas);
    for (unsigned int row = 0; row < h; ++row) {
        memcpy(out + (s_row_y + row) * stride + s_row_x,
               bitmap->buffer + (int)row * bitmap->pitch, w);
    }
    Glyph *g = &s_glyphs[i];
    g->key = key;
    g->x = (unsigned short)s_row_x;
    g->y = (unsigned short)s_row_y;
    g->w = (unsigned short)w;
    g->h = (unsigned short)h;
    g->left = (short)face->glyph->bitmap_left;
    g->top = (short)face->glyph->bitmap_top;
    s_row_x += w + 1;
    if (h + 1 > s_row_h) s_row_h = h + 1;
    ++s_glyph_count;
    return g;
}

int shape_text(int draw, int script, int rtl, float x, float y,
               unsigned int color, int px, const char *text)
{
    if (!load_face(script)) return 0;
    const Layout *l = layout_for(script, rtl != 0, text);
    if (!l) return 0;
    float scale = (float)px / (float)s_faces[script].units;
    for (unsigned int i = 0; draw && i < l->count; ++i) {
        const Glyph *g = glyph_for(script, px, l->glyphs[i].glyph);
        if (!g || !g->w || !g->h) continue;
        int gx = (int)(x + (float)l->glyphs[i].x * scale + 0.5f) + g->left;
        int gy = (int)(y - (float)l->glyphs[i].y * scale + 0.5f) - g->top;
        vita2d_draw_texture_tint_part(s_atlas, (float)gx, (float)gy,
                                      g->x, g->y, g->w, g->h, color);
    }
    return (int)((float)l->width * scale + 0.5f);
}

void shape_update(void)
{
    ++s_frame;
    if (!s_full || s_frame - s_reset_at < FRAMES_BETWEEN_RESETS) return;
    vita2d_wait_rendering_done();
    memset(vita2d_texture_get_datap(s_atlas), 0,
           vita2d_texture_get_stride(s_atlas) * ATLAS_SIZE);
    memset(s_glyphs, 0, sizeof(s_glyphs));
    s_glyph_count = s_row_x = s_row_y = s_row_h = 0;
    s_full = 0;
    s_reset_at = s_frame;
}

void shape_shutdown(void)
{
    for (int i = 0; i < LAYOUTS; ++i) free_layout(&s_layouts[i]);
    for (int i = 0; i < SHAPE_COUNT; ++i) {
        if (s_faces[i].font) hb_font_destroy(s_faces[i].font);
        if (s_faces[i].face) FT_Done_Face(s_faces[i].face);
        free(s_faces[i].data);
    }
    memset(s_faces, 0, sizeof(s_faces));
    if (s_freetype) FT_Done_FreeType(s_freetype);
    s_freetype = NULL;
    if (s_atlas) vita2d_free_texture(s_atlas);
    s_atlas = NULL;
}
