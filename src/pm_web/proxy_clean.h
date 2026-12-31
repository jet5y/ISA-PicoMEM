/* PicoMEM secure page helper : removes from a page what MicroWeb can not use (scripts, styles, unknown tags and attributes).
 * As a reader (px_clean_t.store is set) also what a normal browser hides, the menus and the buttons without a use :
 * the menus come again at the end of the page, as one block of links.
 * With the colours of the site (px_clean_t.look is set) : background, text, links, titles, tables, and the drawings inside of the page. */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "proxy_letters.h"
#include "proxy_style.h"

#define PX_HOLD  448u                    // MicroWeb copies the addresses in 512 bytes without a check : the longer ones are removed
#define PX_TAG   1024u                   // A tag waits here until all its attributes are known. MicroWeb reads 1024 bytes of them
#define PX_PEND  512u                    // Tags that wait for their content : the empty ones are never sent
#define PX_DEEP  120u                    // Open blocks
#define PX_BACKS 12u                     // Open blocks with a colour
#define PX_CLEAN_OUT(n) (7u * (n) + PX_HOLD + PX_TAG + PX_PEND + 600u)
#define PX_STORE_MIN 12288u              // Smaller : no reader

typedef struct {
    uint8_t  state, name_n, match, quote, tag, attr, block, pre;
    bool     close, keep, opened, space, slash, stream;
    uint16_t hold_n;
    char     name[16], skip[16], hold[PX_HOLD];
    uint32_t in, out;
    // The reader. Set store and store_max after the zeros to use it
    uint8_t  *store;                     // What was taken out : parts with a head of 4 bytes
    uint32_t store_max, store_n, start;  // start : of the open part
    uint32_t flags, skipped;             // Hints of the attributes of this tag. Bytes since the start of the open part
    uint32_t shown, plain, linked;       // Letters that are visible on the page. In the open part : outside and inside of links
    uint32_t drain, drain_end;           // Part that goes back to the page
    uint16_t tag_n, pend_n, pend_base_n, alt_at, alt_n, hint, deep, root, sub;
    uint8_t  drop, pends, pend_base, jump, end_state;
    bool     direct, lost, purged, cut, undo, in_link, in_form, in_title, fresh, line, brk, empty,
             old_space, old_pre, old_line, old_brk, old_link, tail, sep, any, end_link, searched;
    // The coloured bar with the logo at the top of a page. band : its colour, 0 for none. The first menu after it goes into it too
    uint32_t band, band_shown; bool band_label, band_run, end_skip;
    uint32_t img_last; bool in_noscript, img_noscript, in_note;      // The last picture : the same one is often there again for browsers without scripts
    uint16_t open[PX_DEEP], pend_at[24], pend_id[24];
    uint8_t  open_flags[PX_DEEP];
    char     tagb[PX_TAG], pend[PX_PEND];
    bool     plain_letters;              // Set it too : only letters that MicroWeb can show
    px_letters_t letters;
    struct { uint32_t menus, hidden, buttons, pictures, back, bytes; } count;     // For the report and the tests
    // The colours. Set look, with the functions and svg, after the zeros. All of it needs the reader
    px_look_t *look;                     // The style sheets : they are asked for with sheet(), then wait is set at the start of the body
    bool     wait;                       // Nothing more is read until the caller clears it
    void    *arg;
    void   (*sheet)(void *arg, const char *link, size_t n);                                       // A style sheet is needed. The link is as in the page
    bool   (*picture)(void *arg, const char *b, uint32_t n, uint32_t back, bool solid, char *to, size_t size);        // Keeps a drawing, to : its address
    px_css_t *css;                       // The styles inside of the page. Belongs to the caller, also after the end
    char    *svg; uint32_t svg_max, svg_n;
    uint32_t at, logo_at, label_at;
    uint8_t  pics, backs, body_n;
    bool     waited, body_seen, body_wait, made, rec, feed;                                       // made : there was no body tag
    px_colours_t page;                   // As sent
    uint32_t wrap_back, wrap_text, row_back, ink_a, ink_span;
    struct { uint32_t back, text; uint16_t deep; } backs_at[PX_BACKS];
    uint16_t url_n;
    uint16_t go_n;                       // Where the page only wants to go on to
    char     go[PX_HOLD];
    char     id[40], names[200], label[64], html_id[40], html_names[200], body_id[40], body_names[200], body[120], url[1000];
#ifdef PX_CLEAN_TRACE
    void   (*trace)(void *arg, int why, const char *what);
    void    *trace_arg;
    char     what[80];
#endif
} px_clean_t;                            // Starts with zeros

// Any cut of the page gives the same result. out : PX_CLEAN_OUT(n) bytes
size_t px_clean(px_clean_t *s, const uint8_t *in, size_t n, uint8_t *out);
// The same for the reader. used can be less than n, also 0 : call it again with the rest
size_t px_reader(px_clean_t *s, const uint8_t *in, size_t n, size_t *used, uint8_t *out);
// After the last byte, until it returns 0. out : PX_CLEAN_OUT(0) bytes
size_t px_reader_end(px_clean_t *s, uint8_t *out);
