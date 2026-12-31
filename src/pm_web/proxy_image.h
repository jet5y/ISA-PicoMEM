/* PicoMEM secure page helper : JPEG, PNG and SVG pictures become GIF, the only kind that MicroWeb can draw */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct px_img px_img_t;

px_img_t *px_img_open(int64_t length);                               // length of the file, -1 : not known. NULL : no memory
bool   px_img_data(px_img_t *p, const uint8_t *b, size_t n);         // False : too big
void   px_img_back(px_img_t *p, uint32_t back, bool solid);          // SVG only : colour behind it on the page (rrggbb). solid : drawn, not transparent. Also done if it could not be seen
void   px_img_points(px_img_t *p);                                   // The browser knows pictures without the compression of GIF : a 486 needs seconds for that
void   px_img_fit(px_img_t *p, uint32_t w, uint32_t h, bool exact);      // With px_img_points : of this size, or not larger, and in the 216 colours of MicroWeb
bool px_img_full(const px_img_t *p);                                   // Large files : call px_img_step before more data
void   px_img_end(px_img_t *p);                                      // The file is complete
int    px_img_step(px_img_t *p);                                     // A few ms at most. 1 : working, 0 : waits for data or for px_img_read, 2 : no memory now, -1 : it can not be done
size_t px_img_read(px_img_t *p, uint8_t *out, size_t max);           // max : 600 or more. The size comes long before the rest
bool   px_img_works(const px_img_t *p);                              // It has its memory for all points : there is only room for one
size_t px_img_size(const px_img_t *p);                               // Of the file, until now
bool   px_img_done(const px_img_t *p);                               // All was read
bool   px_img_blank(px_img_t *p);                            // It can't be done, but its size was already read : the rest becomes transparent. False : not needed, nothing was read
void   px_img_close(px_img_t *p);

#define PX_BLANK 43
extern const uint8_t px_blank[PX_BLANK];                             // GIF of one transparent point

// Given by the platform
void *px_malloc(size_t n);
void *px_calloc(size_t n, size_t size);
void  px_free(void *p);
