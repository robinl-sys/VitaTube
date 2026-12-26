#ifndef VITATUBE_UI_SVG_H
#define VITATUBE_UI_SVG_H

#include <vita2d.h>

/* Draws an SVG file into a new texture, `width` pixels wide and as high as its
 * proportions ask for. NULL if the file is missing or is not usable. */
vita2d_texture *svg_load(const char *path, int width);

#endif
