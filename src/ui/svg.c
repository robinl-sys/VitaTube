#include "svg.h"
#include "log.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NANOSVG_IMPLEMENTATION
#include "nanosvg/nanosvg.h"
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvg/nanosvgrast.h"

#define SIZE_MAX_PX 960

vita2d_texture *svg_load(const char *path, int width)
{
    vita2d_texture *texture = NULL;
    NSVGrasterizer *rasterizer = NULL;
    NSVGimage *image = nsvgParseFromFile(path, "px", 96.0f);
    if (image && image->shapes && image->width > 0.0f && image->height > 0.0f &&
        width > 0 && width <= SIZE_MAX_PX) {
        float scale = (float)width / image->width;
        float height = ceilf(image->height * scale - 0.01f);
        if (height >= 1.0f && height <= (float)SIZE_MAX_PX) rasterizer = nsvgCreateRasterizer();
        if (rasterizer) texture = vita2d_create_empty_texture((unsigned int)width, (unsigned int)height);
        if (texture) {
            nsvgRasterize(rasterizer, image, 0.0f, 0.0f, scale,
                          vita2d_texture_get_datap(texture), width, (int)height,
                          (int)vita2d_texture_get_stride(texture));
        }
    }
    nsvgDeleteRasterizer(rasterizer);
    nsvgDelete(image);
    if (!texture) vt_log(VT_LOG_WARN, "[UI] SVG not usable: %s", path);
    return texture;
}
