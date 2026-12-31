/* PicoMEM secure page helper : the colours of a site. A style sheet is read as a stream, only a small table stays :
 * text and background colours (and those of drawings) of the page, links, titles, tables and of single classes and names.
 * Colours by name (--x), @media as for a light screen of 800 x 600. Rules that depend on more than one tag are left out. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct px_css px_css_t;          // While it is read, about 13 KB
typedef struct px_sheet px_sheet_t;      // What stays, up to 13 KB
enum { PX_BACK, PX_TEXT, PX_FILL, PX_STROKE };
#define PX_SOLID 0xFF000000u             // A colour : 0xFFrrggbb. 0 : not given
#define PX_CLEAR 0x01000000u             // Transparent, none
#define PX_SAME  0x02000000u             // Inherited, currentColor
#define PX_LOOKS 8u

px_css_t   *px_css_open(void);                                       // NULL : no memory
void        px_css_data(px_css_t *s, const uint8_t *b, size_t n);
void        px_css_break(px_css_t *s);                               // End of one <style> : an open part is closed
px_sheet_t *px_css_end(px_css_t *s);                                 // Frees s. NULL : there is nothing in it
void        px_css_close(px_css_t *s);                               // Without a result
bool        px_css_media(const char *b, size_t n);                   // Is this for us ?

void        px_sheet_free(px_sheet_t *t);
uint32_t    px_sheet_size(const px_sheet_t *t);

typedef struct { const px_sheet_t *sheet[PX_LOOKS]; uint8_t n; } px_look_t;                       // The later ones win
typedef struct { const char *tag, *id, *names; } px_who_t;           // names : the classes. "" : none
uint32_t    px_look(const px_look_t *l, const px_who_t *w, int what);

typedef struct { uint32_t back, text, link; bool page, linked; } px_colours_t;                    // page : not the usual black on white. linked : the link has a colour
// wrap : colours of a block around all of the page, 0 : none. The result can always be read
void        px_colours(const px_look_t *l, const px_who_t *html, const px_who_t *body, uint32_t wrap_back, uint32_t wrap_text, px_colours_t *c);
uint32_t    px_contrast(uint32_t a, uint32_t b);                     // 100 : the same, 2100 : black and white

// Given by the platform
void *px_malloc(size_t n);
void *px_calloc(size_t n, size_t size);
void  px_free(void *p);
