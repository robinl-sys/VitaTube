#ifndef VITATUBE_UI_SHAPE_H
#define VITATUBE_UI_SHAPE_H

/* Scripts whose letters change with their neighbours or carry marks: laid out
 * by HarfBuzz, drawn from one texture of our own. */
enum { SHAPE_THAI, SHAPE_ARABIC, SHAPE_HEBREW, SHAPE_DEVANAGARI, SHAPE_COUNT };

/* Lays out `text`, which is all in one script, and draws it if `draw` is set.
 * x is the left edge, y the baseline. Returns the width in pixels. */
int shape_text(int draw, int script, int rtl, float x, float y,
               unsigned int color, int px, const char *text);
/* Once per frame, before drawing starts: empties the texture when it is full. */
void shape_update(void);
void shape_shutdown(void);

#endif
