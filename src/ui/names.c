#include "names.h"

#include <string.h>

/* The next character of UTF-8 text, 0 at the end. */
static unsigned int next_character(const unsigned char **text)
{
    const unsigned char *p = *text;
    unsigned int c = *p;
    int more = 0;
    if (!c) return 0;
    if (c >= 0xF0) { c &= 0x07; more = 3; }
    else if (c >= 0xE0) { c &= 0x0F; more = 2; }
    else if (c >= 0xC0) { c &= 0x1F; more = 1; }
    ++p;
    while (more-- > 0 && (*p & 0xC0) == 0x80) c = c << 6 | (*p++ & 0x3F);
    *text = p;
    return c;
}

/* Without case and accents; 0 for what does not count, such as punctuation. */
static unsigned int fold(unsigned int c)
{
    /* U+00C0 to U+017F */
    static const char latin[] =
        "aaaaaaaceeeeiiiidnooooo\0ouuuuytsaaaaaaaceeeeiiiidnooooo\0ouuuuy"
        "tyaaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkklllll"
        "lllllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzz"
        "zs";
    if (c >= 'A' && c <= 'Z') return c + 32;
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) return c;
    if (c < 0xC0) return 0;
    if (c < 0x180) return (unsigned char)latin[c - 0xC0];
    if (c >= 0x391 && c <= 0x3A9) return c + 32;                  /* Greek */
    if (c == 0x401 || c == 0x451) return 0x435;                   /* Ё as Е */
    if (c >= 0x400 && c <= 0x40F) return c + 80;                  /* Cyrillic */
    if (c >= 0x410 && c <= 0x42F) return c + 32;
    if (c >= 0xFF21 && c <= 0xFF3A) return c - 0xFF21 + 'a';      /* full width */
    if (c >= 0xFF41 && c <= 0xFF5A) return c - 0xFF41 + 'a';
    if (c >= 0x1D400 && c < 0x1D6A4) return (c - 0x1D400) % 26 + 'a';   /* bold etc. */
    if ((c >= 0x2000 && c < 0x2C00) || (c >= 0x3000 && c < 0x3040) ||
        (c >= 0xFE00 && c < 0xFE10) || c >= 0x1F000) return 0;    /* signs, emoji */
    return c;
}

static unsigned int next_letter(const unsigned char **text)
{
    unsigned int c, folded = 0;
    while (!folded && (c = next_character(text)) != 0) folded = fold(c);
    return folded;
}

int names_compare(const char *a, const char *b)
{
    const unsigned char *p = (const unsigned char *)a, *q = (const unsigned char *)b;
    unsigned int x, y;
    do {
        x = next_letter(&p);
        y = next_letter(&q);
    } while (x == y && x);
    if (x != y) return x < y ? -1 : 1;
    return strcmp(a, b);
}

void names_letter(const char *name, char out[5])
{
    const unsigned char *p = (const unsigned char *)name;
    unsigned int c = next_letter(&p);
    if (c < 0x80) {
        out[0] = c >= 'a' ? (char)(c - 32) : '#';
        out[1] = '\0';
        return;
    }
    if (c >= 0x430 && c <= 0x44F) c -= 32;
    else if (c >= 0x450 && c <= 0x45F) c -= 80;
    else if (c >= 0x3B1 && c <= 0x3C9 && c != 0x3C2) c -= 32;
    unsigned int n = 0;
    if (c < 0x800) {
        out[n++] = (char)(0xC0 | c >> 6);
    } else {
        if (c < 0x10000) {
            out[n++] = (char)(0xE0 | c >> 12);
        } else {
            out[n++] = (char)(0xF0 | c >> 18);
            out[n++] = (char)(0x80 | (c >> 12 & 0x3F));
        }
        out[n++] = (char)(0x80 | (c >> 6 & 0x3F));
    }
    out[n++] = (char)(0x80 | (c & 0x3F));
    out[n] = '\0';
}
