#ifndef VITATUBE_UI_TEXT_H
#define VITATUBE_UI_TEXT_H

#include <vita2d.h>

/* UI text. TrueType rendered at its native pixel size (the system PGF bitmap
 * font is unreadable when scaled down); Japanese, Korean and Chinese come from
 * the console's own fonts, emoji from a second bundled one. `scale` keeps the old PGF-style unit;
 * text_px() maps it to a pixel size. y is the baseline. */
void text_init(void);
/* Once per frame, before drawing starts: loads fonts that are needed. */
void text_update(void);
void text_shutdown(void);
int text_px(float scale);
void text_draw(float x, float y, unsigned int color, float scale, const char *s);
int text_width(float scale, const char *s);
/* Copy src to out, shortened with "..." so that it is at most max_w wide.
 * Returns the number of source bytes that were kept. */
unsigned int text_fit(float scale, const char *src, float max_w,
                      char *out, unsigned int out_size);

#endif
