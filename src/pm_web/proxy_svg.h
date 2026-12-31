/* PicoMEM secure page helper : draws SVG pictures (logos, icons, formulas) by small steps.
 * Paths, basic shapes, lines, groups, transforms, clip paths, "use", simple style sheets. A gradient is drawn as one colour.
 * Not drawn : text, pictures inside, patterns, filters. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct px_svg px_svg_t;

// Size that the file asks for. more : its start is not complete yet
bool px_svg_size(const uint8_t *b, uint32_t n, float *w, float *h, bool *more);
px_svg_t *px_svg_open(uint32_t w, uint32_t h);                       // Takes all its memory, w x h x 4 bytes and about 60 KB. NULL : not enough
uint8_t *px_svg_points(px_svg_t *s);                                 // Red, green, blue (multiplied) and alpha. Belongs to the caller after this
int  px_svg_step(px_svg_t *s, const uint8_t *file, uint32_t n);      // A few ms. 1 : working, 2 : ready, -1 : nothing to see, or too much work
void px_svg_close(px_svg_t *s);
bool px_svg_colour(const uint8_t *b, uint32_t n, uint32_t now, uint32_t *out);     // #abc, rgb(), a name. now : for currentColor. The high byte of out is the alpha

// Given by the platform
void *px_malloc(size_t n);
void *px_calloc(size_t n, size_t size);
void  px_free(void *p);
