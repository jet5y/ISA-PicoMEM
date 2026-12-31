/* PicoMEM secure page helper : page clean up, see proxy_clean.h */
#include "proxy_clean.h"
#include "proxy_svg.h"
#include <string.h>

enum { T_TEXT, T_OPEN, T_NAME, T_BANG, T_DECL, T_COMMENT, T_SKIP, T_SKIP_END, T_SPACE, T_ATTR, T_AFTER, T_BEFORE, T_VALUE };

// Attributes that MicroWeb reads
enum { A_HREF, A_SRC, A_ALT, A_WIDTH, A_HEIGHT, A_NAME, A_TYPE, A_VALUE, A_CHECKED, A_SELECTED, A_ACTION, A_METHOD, A_COLSPAN, A_ALIGN, A_BGCOLOR,
       A_BORDER, A_PADDING, A_SPACING, A_SIZE, A_COLOR, A_TEXT, A_LINK, A_CHARSET, A_CONTENT, A_ISMAP, A_ID, A_DATASRC, A_NONE };
static const char *const attrs[A_NONE] = { "href", "src", "alt", "width", "height", "name", "type", "value", "checked", "selected", "action", "method", "colspan",
    "align", "bgcolor", "border", "cellpadding", "cellspacing", "size", "color", "text", "link", "charset", "content", "ismap", "id", "data-src" };
#define B(x) (1u << (x))
#define ALL  (B(A_NAME) | B(A_ALIGN))
#define URLS (B(A_HREF) | B(A_SRC) | B(A_DATASRC) | B(A_ACTION))

enum { K_DROP, K_KEEP, K_BLOCK, K_PRE, K_SKIP, K_SKIP_XML, K_LAZY };      // Lazy : only with one of its attributes
// For the reader. I : in the text, V : without an end, T : parts of a table (the others can't close across them), N : never taken out,
// H : title, W : not sent without content, Q : a new one closes the one before
enum { I = 1, V = 2, T = 4, N = 8, H = 16, W = 32, Q = 128 };
typedef struct { const char *name, *as; uint8_t kind; uint32_t attrs; uint8_t cls; } tag_t;
static const tag_t tags[] = {
    { "", "", K_DROP, 0, 0 },
    { "a", 0, K_KEEP, ALL | B(A_HREF) | B(A_ID), I | W }, { "img", 0, K_KEEP, ALL | B(A_SRC) | B(A_DATASRC) | B(A_ALT) | B(A_WIDTH) | B(A_HEIGHT) | B(A_ISMAP), V },
    { "div", 0, K_BLOCK, ALL, W }, { "p", 0, K_BLOCK, ALL, I | W }, { "br", 0, K_BLOCK, 0, V }, { "li", 0, K_BLOCK, ALL, W | Q }, { "ul", 0, K_BLOCK, ALL, W }, { "ol", 0, K_BLOCK, ALL, W },
    { "td", 0, K_BLOCK, ALL | B(A_BGCOLOR) | B(A_COLSPAN) | B(A_WIDTH), T | N | Q }, { "th", 0, K_BLOCK, ALL | B(A_BGCOLOR) | B(A_COLSPAN) | B(A_WIDTH), T | N | Q }, { "tr", 0, K_BLOCK, ALL, T | Q },
    { "table", 0, K_BLOCK, ALL | B(A_BORDER) | B(A_PADDING) | B(A_SPACING) | B(A_BGCOLOR) | B(A_WIDTH), T },
    { "b", 0, K_KEEP, 0, I | W }, { "strong", 0, K_KEEP, 0, I | W }, { "i", 0, K_KEEP, 0, I | W }, { "em", 0, K_KEEP, 0, I | W }, { "u", 0, K_KEEP, 0, I | W }, { "cite", 0, K_KEEP, 0, I | W }, { "var", 0, K_KEEP, 0, I | W },
    { "code", 0, K_KEEP, 0, I | W }, { "small", 0, K_KEEP, 0, I | W }, { "font", 0, K_KEEP, B(A_SIZE) | B(A_COLOR), I | W }, { "center", 0, K_BLOCK, 0, W },
    { "h1", 0, K_BLOCK, ALL | B(A_ID), W | H }, { "h2", 0, K_BLOCK, ALL | B(A_ID), W | H }, { "h3", 0, K_BLOCK, ALL | B(A_ID), W | H }, { "h4", 0, K_BLOCK, ALL | B(A_ID), W | H },
    { "h5", 0, K_BLOCK, ALL | B(A_ID), W | H }, { "h6", 0, K_BLOCK, ALL | B(A_ID), W | H }, { "section", 0, K_BLOCK, ALL | B(A_ID), W }, { "blockquote", 0, K_BLOCK, ALL, W },
    { "dt", 0, K_BLOCK, ALL, W | Q }, { "dd", 0, K_BLOCK, ALL, W | Q }, { "hr", 0, K_BLOCK, 0, V }, { "menu", 0, K_BLOCK, ALL, W }, { "pre", 0, K_PRE, ALL, N }, { "textarea", 0, K_PRE, B(A_NAME) | B(A_WIDTH), N },
    { "form", 0, K_BLOCK, ALL | B(A_ACTION) | B(A_METHOD), 0 }, { "input", 0, K_KEEP, B(A_NAME) | B(A_TYPE) | B(A_VALUE) | B(A_WIDTH) | B(A_CHECKED), V }, { "button", 0, K_KEEP, B(A_NAME), I },
    { "select", 0, K_KEEP, B(A_NAME), I }, { "option", 0, K_BLOCK, B(A_SELECTED) | B(A_VALUE), I | N },
    { "html", 0, K_BLOCK, 0, N }, { "head", 0, K_BLOCK, 0, N }, { "title", 0, K_BLOCK, 0, I | N }, { "body", 0, K_BLOCK, B(A_BGCOLOR) | B(A_TEXT) | B(A_LINK), N },
    { "meta", 0, K_LAZY, B(A_CHARSET) | B(A_CONTENT), V },
    // Blocks of the newer pages : without them, the text of the parts sticks together
    { "article", "div", K_BLOCK, ALL, W | N }, { "header", "div", K_BLOCK, ALL, W }, { "footer", "div", K_BLOCK, ALL, W }, { "nav", "div", K_BLOCK, ALL, W }, { "main", "div", K_BLOCK, ALL, W | N },
    { "aside", "div", K_BLOCK, ALL, W }, { "figure", "div", K_BLOCK, ALL, W }, { "figcaption", "div", K_BLOCK, ALL, W }, { "details", "div", K_BLOCK, ALL, W | N }, { "summary", "div", K_BLOCK, ALL, W | N },
    { "address", "div", K_BLOCK, ALL, W }, { "fieldset", "div", K_BLOCK, ALL, W }, { "legend", "div", K_BLOCK, ALL, W }, { "tt", "code", K_KEEP, 0, I | W }, { "kbd", "code", K_KEEP, 0, I | W }, { "samp", "code", K_KEEP, 0, I | W },
    // Not for MicroWeb, but the reader must know them
    { "span", 0, K_DROP, 0, I }, { "label", 0, K_DROP, 0, I }, { "sup", 0, K_DROP, 0, I }, { "sub", 0, K_DROP, 0, I }, { "abbr", 0, K_DROP, 0, I }, { "time", 0, K_DROP, 0, I },
    { "s", 0, K_DROP, 0, I }, { "del", 0, K_DROP, 0, I }, { "ins", 0, K_DROP, 0, I }, { "q", 0, K_DROP, 0, I }, { "big", 0, K_DROP, 0, I }, { "nobr", 0, K_DROP, 0, I },
    { "tbody", 0, K_DROP, 0, T | N }, { "thead", 0, K_DROP, 0, T | N }, { "tfoot", 0, K_DROP, 0, T | N }, { "caption", 0, K_DROP, 0, T },
    { "wbr", 0, K_DROP, 0, V }, { "link", 0, K_DROP, 0, V }, { "source", 0, K_DROP, 0, V }, { "base", 0, K_DROP, 0, V }, { "col", 0, K_DROP, 0, V }, { "area", 0, K_DROP, 0, V },
    { "track", 0, K_DROP, 0, V }, { "embed", 0, K_DROP, 0, V }, { "param", 0, K_DROP, 0, V }, { "frame", 0, K_DROP, 0, V },
    // With their content
    { "script", 0, K_SKIP, 0, 0 }, { "style", 0, K_SKIP, 0, 0 }, { "template", 0, K_SKIP, 0, 0 }, { "iframe", 0, K_SKIP, 0, 0 }, { "canvas", 0, K_SKIP, 0, 0 }, { "video", 0, K_SKIP, 0, 0 },
    { "audio", 0, K_SKIP, 0, 0 }, { "dialog", 0, K_SKIP, 0, 0 }, { "svg", 0, K_SKIP_XML, 0, 0 }, { "math", 0, K_SKIP_XML, 0, 0 },
};

static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static bool is_space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f'; }
static bool is_letter(char c) { c = low(c); return c >= 'a' && c <= 'z'; }

typedef struct { uint8_t *b; size_t n; } dst_t;
static void put(dst_t *o, const char *s, size_t n) { memcpy(o->b + o->n, s, n); o->n += n; }
static void puts0(dst_t *o, const char *s) { put(o, s, strlen(s)); }
static void putch(dst_t *o, char c) { o->b[o->n++] = (uint8_t)c; }

static void add_name(px_clean_t *s, char c) { if (s->name_n < sizeof s->name) s->name[s->name_n++] = low(c); }     // Full : too long to be known
static bool name_is(const px_clean_t *s, const char *w) { return s->name_n < sizeof s->name && strlen(w) == s->name_n && !memcmp(s->name, w, s->name_n); }
static bool tag_is(uint32_t i, const char *w) { return !strcmp(tags[i].name, w); }

// ---- The reader. What is taken out goes to the store : from there it comes back if it was not a menu, or at the end of the page ----

enum { D_NONE, D_MENU, D_JUMP, D_ARIA, D_BUTTON, D_HIDDEN, D_KNOWN };     // Why it is taken out. Known : parts of Wikipedia
enum { F_KNOWN = 1, F_MENU = 2, F_HIDDEN = 4, F_ARIA = 8, F_BUTTON = 16, F_SKIP = 32, F_TOGGLE = 64, F_MAIN = 128, F_LINK = 256, F_LOCAL = 512, F_SRC = 1024,
       F_BAD_SRC = 2048, F_NAME = 4096, F_CHECK = 8192, F_NOT_SEEN = 16384, F_W1 = 32768, F_H1 = 65536, F_SEARCH = 131072, F_SHEET = 262144, F_OTHER = 524288, F_NOTE = 1048576, F_OVER = 2097152 };      // Other : not for this screen
enum { P_CLASS = 1, P_ID, P_ROLE, P_STYLE, P_HIDDEN, P_ARIA, P_FOR, P_TYPE, P_HREF, P_SRC, P_WIDTH, P_HEIGHT, P_NAME, P_ALT, P_LANG, P_REL, P_MEDIA, P_LABEL, P_END };
static const char *const hints[P_END] = { "", "class", "id", "role", "style", "hidden", "aria-hidden", "for", "type", "href", "src", "width", "height", "name", "alt", "lang", "rel", "media", "aria-label" };

static const char known[] = " mw-editsection navbox navbox-styles vector-user-links vector-appearance-landmark vector-page-tools-landmark vector-toc-landmark mw-portlet-lang p-lang-btn"
    " vector-column-end vector-sticky-header-container vector-settings vector-page-titlebar-toc search-toggle vector-dropdown-label mw-jump-link ";
static const char menus[] = " navbar navigation nav-menu navmenu main-nav mainnav main-menu mainmenu site-nav site-menu site-navigation main-navigation primary-menu primary-nav mobile-menu mobile-nav"
    " mega-menu megamenu menu-toggle dropdown-menu mw-panel mw-head ";
static const char mains[] = " main content main-content maincontent ";

#define PAGE_MIN   100u                  // Less letters : the page is nearly empty, all that is in the store will be shown
#define MENU_TEXT  600u                  // More letters outside of the links : not a menu
#define ARIA_TEXT  24u                   // More than an icon or a short sign : it stays
#define BUTTON_TEXT 40u                  // More, or a picture : a part of the page that can be clicked
#define HIDDEN_TEXT 1500u                // Before anything else on the page : it waits for a script, but it is the page
#define SKIP_MAX   262144u               // An end that never comes
#define UNIT       (PX_HOLD + PX_TAG + PX_PEND)

static bool reader(const px_clean_t *s) { return s->store != NULL; }
static void body_out(px_clean_t *s, dst_t *o);

static void sink(px_clean_t *s, dst_t *o, const char *b, size_t n)
{
    if (!s->drop) { if (s->body_wait) body_out(s, o); put(o, b, n); return; }
    if (s->sub || s->cut) return;
    if (s->store_n + n > s->store_max) { s->undo = true; return; }           // Can't happen : see check()
    memcpy(s->store + s->store_n, b, n);
    s->store_n += (uint32_t)n;
}

static uint16_t tag_id(const px_clean_t *s)                                   // The unknown ones by a number made of the name
{
    if (s->tag) return s->tag;
    uint32_t h = 2166136261u;
    for (int i = 0; i < s->name_n; i++) h = (h ^ (uint8_t)s->name[i]) * 16777619u;
    return (uint16_t)(0x8000u | (h ^ h >> 15));
}
static uint8_t cls(uint32_t id) { return id & 0x8000u ? 0 : tags[id].cls; }
static bool is_block(uint32_t id) { return !(id & 0x8000u) && (tags[id].kind == K_BLOCK || tags[id].kind == K_PRE); }
static bool is_div(uint32_t id) { return !(id & 0x8000u) && (tag_is(id, "div") || (tags[id].as && !strcmp(tags[id].as, "div"))); }

static void before(px_clean_t *s, dst_t *o, bool block)                       // Something visible comes : send the tags that waited for it
{
    const uint32_t b = s->pend_base;
    if (s->brk && !(s->pends > b ? is_block(s->pend_id[b]) : block)) { sink(s, o, "<br>", 4); s->line = true; }
    s->brk = false;
    if (s->pends > b) {
        for (uint32_t i = b; i < s->pends; i++) if (is_block(s->pend_id[i])) s->line = true;
        sink(s, o, s->pend + s->pend_at[b], s->pend_n - s->pend_at[b]);
        s->pend_n = s->pend_at[b]; s->pends = (uint8_t)b;
    }
    s->fresh = false;
}

static bool pend_drop(px_clean_t *s, uint32_t id)                             // The end of a tag that still waits : both are not needed
{
    for (uint32_t i = s->pends; i > s->pend_base; i--) if (s->pend_id[i - 1] == id) {
        for (uint32_t k = i - 1; k < s->pends; k++) if (is_block(s->pend_id[k]) && !s->line) s->brk = true;
        s->pends = (uint8_t)(i - 1); s->pend_n = s->pend_at[i - 1];
        return true;
    }
    return false;
}

static void part_begin(px_clean_t *s, uint32_t kind)                          // The tag that begins it is already in open[]
{
    const uint32_t limit = s->store_max - (kind == D_MENU ? 5000u : 2 * UNIT);
    s->drop = (uint8_t)kind; s->root = s->deep; s->sub = 0; s->jump = 0;
    s->start = s->store_n; s->plain = s->linked = s->skipped = 0;
    s->old_space = s->space; s->old_pre = s->pre; s->old_line = s->line; s->old_brk = s->brk; s->old_link = s->in_link;
    s->pend_base = s->pends; s->pend_base_n = s->pend_n; s->fresh = false; s->undo = false;
    s->line = true; s->brk = false;
    s->cut = s->store_n > limit || (kind >= D_HIDDEN && s->purged);
    if (!s->cut) { s->store[s->store_n] = (uint8_t)kind; s->store_n += 4; }
}

static void part_head(px_clean_t *s)
{
    const uint32_t n = s->store_n - s->start - 4;
    s->store[s->start + 1] = (uint8_t)n; s->store[s->start + 2] = (uint8_t)(n >> 8);
}

// Is it the menu of the coloured bar ? Not a very long one : the text of the page would be far away
static bool band_menu(const px_clean_t *s)
{
    if (!s->band || s->band_run || s->cut || s->drop != D_MENU || s->old_link || s->shown > s->band_shown + 8 || s->plain > s->linked + 40) return false;
    uint32_t links = 0;
    for (uint32_t i = s->start + 4; i + 3 < s->store_n; i++) if (s->store[i] == '<' && s->store[i + 1] == 'a' && s->store[i + 2] == ' ') links++;
    for (uint32_t i = 0; i + 1 < s->root; i++) if (cls(s->open[i]) & (T | Q | H)) return false;
    return links > 1 && links <= 32;
}

static void part_end(px_clean_t *s)
{
    const bool text = s->plain + s->linked > 0, band = text && band_menu(s);
    if (s->drop == D_MENU) s->count.menus++; else if (s->drop >= D_HIDDEN) s->count.hidden++; else s->count.buttons++;
    if (s->drop != D_MENU && s->cut) s->store_n = s->start;
    else if (s->store_n > s->start) {
        if (text && (s->drop == D_MENU || (!s->purged && s->drop != D_JUMP))) part_head(s); else s->store_n = s->start;
    }
    s->pends = s->pend_base; s->pend_n = s->pend_base_n;
    s->space = s->old_space; s->pre = s->old_pre; s->line = s->old_line; s->brk = s->old_brk; s->in_link = s->old_link;
    s->drop = D_NONE; s->pend_base = 0; s->root = s->sub = 0; s->cut = s->undo = s->fresh = false;
    if (band) { s->band_run = true; s->drain = s->start + 4; s->drain_end = s->store_n; s->sep = s->any = false; }        // See clean()
}

static void part_back(px_clean_t *s, dst_t *o)                                // It goes back to its place
{
    const uint32_t b = s->pend_base, k = s->pend_base_n, more = s->pends - b;
    char keep[PX_PEND];
    uint16_t at[24], id[24];
    memcpy(keep, s->pend + k, s->pend_n - k);                                 // The waiting tags of the part itself still wait
    for (uint32_t i = 0; i < more; i++) { at[i] = (uint16_t)(s->pend_at[b + i] - k); id[i] = s->pend_id[b + i]; }
    const uint32_t n = s->pend_n - k;
    const bool line = s->line, brk = s->brk;
    s->drop = D_NONE; s->root = s->sub = 0; s->undo = false; s->pend_base = 0;
    if (s->store_n > s->start + 4) {
        if (s->body_wait) body_out(s, o);
        s->pends = (uint8_t)b; s->pend_n = (uint16_t)k;
        s->line = s->old_line; s->brk = s->old_brk;
        before(s, o, true);
        memcpy(s->pend, keep, n); s->pend_n = (uint16_t)n; s->pends = (uint8_t)more;
        for (uint32_t i = 0; i < more; i++) { s->pend_at[i] = at[i]; s->pend_id[i] = id[i]; }
        s->line = line; s->brk = brk;
        s->drain = s->start + 4; s->drain_end = s->store_n;
    } else { s->store_n = s->start; s->line = s->old_line; s->brk = s->old_brk; }
    s->shown += s->plain + s->linked;
    s->count.back++;
}

static void check(px_clean_t *s)              // After each letter or tag of an open part
{
    const uint32_t text = s->plain + s->linked;
    bool back = false, full = s->store_n > s->store_max - (s->drop == D_MENU ? 2 * UNIT + 200u : UNIT);
    if (s->drop == D_MENU) {
        if (s->plain > MENU_TEXT) back = true;
        else if (full && !s->cut) { if (s->plain * 4 < s->linked) s->cut = true; else back = true; }          // Only links : the first ones are enough
    } else if (s->drop == D_ARIA) back = full || text > ARIA_TEXT;
    else if (s->drop == D_BUTTON) back = full || text > BUTTON_TEXT;
    else if (s->drop == D_JUMP) back = full;
    else if (!s->cut) { if (s->plain > HIDDEN_TEXT) back = true; else if (full) s->cut = true; }
    if (s->skipped > SKIP_MAX) back = true;
    if (!back) return;
    if (s->cut) part_end(s); else s->undo = true;
}

static void purge(px_clean_t *s)              // The page has text : only the menus are kept
{
    uint32_t at = 0, to = 0;
    while (at + 4 <= s->store_n) {
        const uint32_t n = 4u + s->store[at + 1] + ((uint32_t)s->store[at + 2] << 8);
        if (s->store[at] == D_MENU) { memmove(s->store + to, s->store + at, n); to += n; }
        at += n;
    }
    s->store_n = to;
    s->purged = true;
}

// ---- The colours of the site ----

static void copy(char *to, size_t size, const char *b, size_t n)              // Never a part of a word
{
    if (n >= size) { n = size - 1; while (n && !is_space(b[n])) n--; }
    memcpy(to, b, n);
    to[n] = 0;
}

static bool part_of(const char *t, const char *w)                             // Without a difference between A and a
{
    for (; *t; t++) { size_t k = 0; while (w[k] && low(t[k]) == w[k]) k++; if (!w[k]) return true; }
    return false;
}

static void names_keep(px_clean_t *s)         // The value is in hold
{
    char *to = s->hint == P_ID ? s->id : s->names;
    copy(to, s->hint == P_ID ? sizeof s->id : sizeof s->names, s->hold, s->hold_n);
    if (part_of(to, "logo") || part_of(to, "brand")) s->logo_at = s->at;
}

static char *hex(char *to, uint32_t c) { static const char d[] = "0123456789abcdef"; *to++ = '#'; for (int i = 20; i >= 0; i -= 4) *to++ = d[c >> i & 15]; *to = 0; return to; }
static char *add_text(char *to, const char *w) { while (*w) *to++ = *w++; *to = 0; return to; }

static uint32_t look(const px_clean_t *s, int what)                           // Of this tag
{
    const px_who_t w = { tags[s->tag].name, s->id, s->names };
    return px_look(s->look, &w, what);
}

static void page_colours(const px_clean_t *s, px_colours_t *c)
{
    if (!s->body_wait) { *c = s->page; return; }
    const px_who_t html = { "html", s->html_id, s->html_names }, body = { "body", s->body_id, s->body_names };
    px_colours(s->look, &html, &body, s->wrap_back, s->wrap_text, c);
}

static uint32_t own(const char *b, const char *w)                             // The colour that the page itself gives : bgcolor="..."
{
    const char *p = strstr(b, w);
    uint32_t c = 0;
    if (!p) return 0;
    p += strlen(w);
    size_t n = 0;
    while (p[n] && p[n] != '"' && p[n] != '\'') n++;
    return px_svg_colour((const uint8_t *)p, (uint32_t)n, 0, &c) && c >= PX_SOLID ? c : 0;
}

static void body_out(px_clean_t *s, dst_t *o)                                 // Something visible comes : now the colours are known
{
    char b[80], *e = b;
    px_colours_t c;
    page_colours(s, &c);
    s->body_wait = false;
    if (c.page) {
        e = add_text(e, "<body bgcolor=\""); e = hex(e, c.back); e = add_text(e, "\" text=\""); e = hex(e, c.text);
        e = add_text(e, "\" link=\""); e = hex(e, c.link); add_text(e, "\">");
        puts0(o, b);
    } else {
        const uint32_t back = own(s->body, "bgcolor=\""), text = own(s->body, "text=\""), link = own(s->body, "link=\"");
        if (!s->made) put(o, s->body, s->body_n);
        if (c.linked && !link && px_contrast(back ? back : 0xFFFFFFFFu, c.link) >= 300) { e = add_text(e, s->made ? "<body link=\"" : " link=\""); e = hex(e, c.link); add_text(e, s->made ? "\">" : "\""); puts0(o, b); }
        if (!s->made) putch(o, '>');
        if (back) c.back = back;
        if (text) c.text = text;
        if (link) c.link = link;
    }
    s->page = c;
}

static bool word_in(const char *list, const char *w, size_t n)
{
    char b[40];
    if (!n || n + 3 > sizeof b) return false;
    b[0] = ' ';
    for (size_t i = 0; i < n; i++) b[i + 1] = low(w[i]);
    b[n + 1] = ' '; b[n + 2] = 0;
    return strstr(list, b) != NULL;
}

static bool value_starts(const px_clean_t *s, const char *w)
{
    size_t i = 0, k = 0;
    while (i < s->hold_n && is_space(s->hold[i])) i++;
    for (; w[k]; k++) if (i + k >= s->hold_n || low(s->hold[i + k]) != w[k]) return false;
    return true;
}
static bool value_has(const px_clean_t *s, const char *w)
{
    const size_t n = strlen(w);
    for (size_t i = 0; i + n <= s->hold_n; i++) { size_t k = 0; while (k < n && low(s->hold[i + k]) == w[k]) k++; if (k == n) return true; }
    return false;
}

static bool type_bad(const px_clean_t *s)     // Pictures that nobody here can draw, or that only count the visitors
{
    static const char *const spies[] = { "scorecardresearch.com", "google-analytics.com", "facebook.com/tr?", "doubleclick.net" };
    for (size_t i = 0; i < sizeof spies / sizeof *spies; i++) if (value_has(s, spies[i])) return true;
    size_t n = 0;
    while (n < s->hold_n && s->hold[n] != '?' && s->hold[n] != '#') n++;
    return n > 5 && s->hold[n - 5] == '.' && (!memcmp(s->hold + n - 4, "webp", 4) || !memcmp(s->hold + n - 4, "avif", 4));
}

// A window over the page that a script opens, mostly to ask for an email address. A longer text comes back, see check()
static bool over_page(const px_clean_t *s)
{
    if (value_has(s, "newsletter") && (value_has(s, "modal") || value_has(s, "popup") || value_has(s, "capture"))) return true;
    bool fixed = false, away = false;
    for (size_t i = 0; i < s->hold_n; ) {
        while (i < s->hold_n && is_space(s->hold[i])) i++;
        size_t k = i;
        while (k < s->hold_n && !is_space(s->hold[k])) k++;
        const char *w = s->hold + i;
        const size_t n = k - i;
        if (n == 5 && !memcmp(w, "fixed", 5)) fixed = true;
        if ((n >= 7 && !memcmp(w, "inset-0", 7)) || (n > 7 && !memcmp(w, "bottom-", 7)) || (n == 9 && (!memcmp(w, "opacity-0", 9) || !memcmp(w, "invisible", 9)))
            || (n == 17 && !memcmp(w, "-translate-", 11) && !memcmp(w + 13, "full", 4)) || (n == 16 && !memcmp(w, "translate-", 10) && !memcmp(w + 12, "full", 4))
            || (n == 18 && !memcmp(w, "translate-x-[100%]", 18))) away = true;
        i = k;
    }
    return fixed && away;
}

static void hint_read(px_clean_t *s)          // The value is in hold
{
    const char *h = s->hold;
    const size_t n = s->hold_n;
    switch (s->hint) {
    case P_CLASS: case P_ID:
        if (s->look) names_keep(s);
        for (size_t i = 0; i < n; ) {
            while (i < n && is_space(h[i])) i++;
            size_t k = i;
            while (k < n && !is_space(h[k])) k++;
            if (word_in(known, h + i, k - i)) s->flags |= F_KNOWN;
            if (word_in(menus, h + i, k - i)) s->flags |= F_MENU;
            if (s->hint == P_ID && word_in(mains, h + i, k - i)) s->flags |= F_MAIN;
            i = k;
        }
        if (value_has(s, "skip") || value_has(s, "jump-link")) s->flags |= F_SKIP;
        if ((is_div(s->tag) || tag_is(s->tag, "aside") || tag_is(s->tag, "form")) && over_page(s)) s->flags |= F_OVER;
        break;
    case P_ROLE:
        if (value_starts(s, "navigation")) s->flags |= F_MENU;
        if (value_starts(s, "button")) s->flags |= F_BUTTON;
        if (value_starts(s, "main")) s->flags |= F_MAIN;
        if (value_starts(s, "search")) s->flags |= F_SEARCH;
        break;
    case P_STYLE: {
        static const char want[] = "display:none";
        uint32_t m = 0;
        for (size_t i = 0; i < n && want[m]; i++) { if (is_space(h[i])) continue; m = low(h[i]) == want[m] ? m + 1 : low(h[i]) == 'd'; }
        if (!want[m]) s->flags |= F_HIDDEN;
        break; }
    case P_HIDDEN: if (!value_starts(s, "until-found")) s->flags |= F_HIDDEN; break;
    case P_ARIA: if (value_starts(s, "true")) s->flags |= F_ARIA; break;
    case P_FOR: if (value_has(s, "toggle") || value_has(s, "hamburger")) s->flags |= F_TOGGLE; break;
    case P_TYPE:
        if (value_starts(s, "checkbox") || value_starts(s, "radio")) s->flags |= F_CHECK;
        if (value_starts(s, "hidden")) s->flags |= F_NOT_SEEN;
        break;
    // Wikipedia : the signs of the footnotes stay as text, without the links back from them. There are hundreds, each needs memory in the PC
    case P_HREF: if (value_starts(s, "#cite_note")) s->flags |= F_NOTE; else if (value_starts(s, "#cite_ref")) s->flags |= F_KNOWN;
        if (s->attr != A_NONE) s->flags |= value_starts(s, "#") ? F_LINK | F_LOCAL : F_LINK; break;
    case P_SRC: if (s->attr != A_NONE) s->flags = (s->flags & ~F_BAD_SRC) | (n ? F_SRC : 0) | (type_bad(s) ? F_BAD_SRC : 0); break;
    case P_WIDTH: case P_HEIGHT:
        if (n && (h[0] == '0' || h[0] == '1') && (n == 1 || (n == 3 && low(h[1]) == 'p'))) s->flags |= s->hint == P_WIDTH ? F_W1 : F_H1;
        break;
    case P_NAME: if (n) s->flags |= F_NAME; break;
    case P_LANG:
        s->letters.lang = n > 1 ? (uint16_t)((uint8_t)low(h[0]) << 8 | (uint8_t)low(h[1])) : 0;
        if (tag_is(s->tag, "html")) { s->letters.page_lang = s->letters.lang; s->letters.lang = 0; }
        break;
    case P_REL: if (value_has(s, "stylesheet") && !value_has(s, "alternate")) s->flags |= F_SHEET; break;
    case P_MEDIA: if (!px_css_media(h, n)) s->flags |= F_OTHER; break;
    case P_LABEL: if (s->look && n) { copy(s->label, sizeof s->label, h, n); s->label_at = s->at; if (value_has(s, "logo")) s->logo_at = s->at; } break;
    }
}

static int find(const px_clean_t *s, uint32_t id)                             // Open block that this end closes, -1 : none
{
    const bool table = cls(id) & T;
    for (int i = s->deep - 1; i >= 0; i--) {
        if (s->open[i] == id) return i;
        if (!table && (cls(s->open[i]) & T)) return -1;
    }
    return -1;
}

static bool pop_to(px_clean_t *s, int i)      // Closes the blocks from i. True : the tag of i was not sent
{
    const bool quiet = s->open_flags[i];
    s->deep = (uint16_t)i;
    return quiet;
}

static bool in_title(const px_clean_t *s) { for (int i = s->deep - 1; i >= 0; i--) if (cls(s->open[i]) & H) return true; return false; }

static void close_same(px_clean_t *s)         // <li>, <td> and others without an end
{
    const uint32_t id = s->tag;
    for (int i = s->deep - 1; i >= 0; i--) {
        const uint32_t k = s->open[i];
        const bool cell = tag_is(id, "td") || tag_is(id, "th");
        if (k == id || (cell && !(k & 0x8000u) && (tag_is(k, "td") || tag_is(k, "th")))) {
            if (s->drop && i < s->root) part_end(s);
            pend_drop(s, k);
            pop_to(s, i);
            return;
        }
        if (k & 0x8000u) continue;
        if (tag_is(k, "ul") || tag_is(k, "ol") || tag_is(k, "menu") || tag_is(k, "table") || (cell && tag_is(k, "tr")) || (!(cls(id) & T) && (cls(k) & T))) return;
    }
}

static bool nested(uint32_t id) { return tag_is(id, "template") || tag_is(id, "dialog"); }           // Taken out by the reader : they can be inside each other

static uint32_t why(const px_clean_t *s)      // Must this tag go, with all its content ?
{
    const uint32_t f = s->flags, id = s->tag;
    const uint8_t c = cls(id);
    if ((c & (N | V)) || (f & F_MAIN)) return D_NONE;
    if (f & F_KNOWN) return D_KNOWN;
    if ((f & (F_HIDDEN | F_OVER)) || nested(id)) return D_HIDDEN;
    if (tag_is(id, "a")) {
        if ((f & F_LOCAL) && (f & F_SKIP)) return D_KNOWN;
        if ((f & F_LOCAL) && !(f & F_NOTE) && s->shown < 1000 && !s->in_title) return D_JUMP;
    }
    if (tag_is(id, "nav") || ((f & F_MENU) && !(c & (I | Q | H | T)) && !tag_is(id, "form"))) return D_MENU;
    if (tag_is(id, "form") && (f & F_SEARCH) && s->searched) return D_BUTTON;  // One is enough
    if (!s->in_form) {
        const bool inside = tag_is(id, "div") || tag_is(id, "span") || tag_is(id, "label") || tag_is(id, "i");
        if ((tag_is(id, "button") && !in_title(s)) || tag_is(id, "select") || ((f & F_BUTTON) && inside) || ((f & F_TOGGLE) && tag_is(id, "label"))) return D_BUTTON;
    }
    if (s->band_label && s->in_link && (strstr(s->names, "visually-hidden") || strstr(s->names, "visuallyhidden") || strstr(s->names, "sr-only"))) return D_HIDDEN;      // The logo says it
    if ((f & F_ARIA) && !(c & (Q | T)) && !tag_is(id, "figure")) return D_ARIA;
    return D_NONE;
}

static bool void_goes(const px_clean_t *s)    // Fields and pictures without a use
{
    const uint32_t f = s->flags;
    if (tag_is(s->tag, "input")) return (f & (F_HIDDEN | F_NOT_SEEN | F_KNOWN)) || !s->in_form || ((f & F_CHECK) && ((f & F_BUTTON) || !(f & F_NAME)));
    if (tag_is(s->tag, "img")) return (f & (F_HIDDEN | F_BAD_SRC)) || !(f & F_SRC) || ((f & F_W1) && (f & F_H1));
    return false;
}

static void text(px_clean_t *s, dst_t *o, char c);

static void trace(px_clean_t *s, uint32_t reason)
{
#ifdef PX_CLEAN_TRACE
    char b[100]; int n = 0;
    for (int i = 0; i < s->name_n && n < 20; i++) b[n++] = s->name[i];
    b[n++] = ' ';
    for (int i = 0; i < (int)sizeof s->what && s->what[i] && n < 99; i++) b[n++] = s->what[i];
    b[n] = 0;
    if (s->trace) s->trace(s->trace_arg, (int)reason, b);
#else
    (void)s; (void)reason;
#endif
}

static bool wraps(const char *t)              // Is it the name of a block around all of the page ?
{
    static const char *const yes[] = { "root", "wrap", "page", "contain", "main", "content", "app", "site", "layout", "outer" }, *const no[] = { "head", "nav", "foot", "menu", "bar", "banner", "cookie", "modal", "popup", "side", "hero", "promo", "alert", "notice", "overlay" };
    bool ok = false;
    for (size_t i = 0; i < sizeof no / sizeof *no; i++) if (part_of(t, no[i])) return false;
    for (size_t i = 0; i < sizeof yes / sizeof *yes; i++) if (part_of(t, yes[i])) ok = true;
    return ok;
}

static void back_open(px_clean_t *s)          // A new block : its colours count for the drawings in it, and maybe for the page
{
    while (s->backs && s->backs_at[s->backs - 1].deep >= s->deep) s->backs--;  // These are closed
    if (tag_is(s->tag, "html") || tag_is(s->tag, "body") || (!s->names[0] && !s->id[0] && s->tag == 0)) return;
    const uint32_t back = look(s, PX_BACK), text = look(s, PX_TEXT);
    if (back < PX_SOLID && text < PX_SOLID) return;
    if (s->body_wait && !s->drop && back >= PX_SOLID && !tag_is(s->tag, "header") && !tag_is(s->tag, "footer") && (wraps(s->names) || (!s->names[0] && wraps(s->id)) || tag_is(s->tag, "main"))) {
        s->wrap_back = back;
        if (text >= PX_SOLID) s->wrap_text = text;
    }
    if (s->backs >= PX_BACKS) return;
    const uint32_t up_back = s->backs ? s->backs_at[s->backs - 1].back : 0, up_text = s->backs ? s->backs_at[s->backs - 1].text : 0;
    s->backs_at[s->backs].back = back >= PX_SOLID ? back : up_back;
    s->backs_at[s->backs].text = text >= PX_SOLID ? text : up_text;
    s->backs_at[s->backs++].deep = s->deep;
}

static bool open_block(px_clean_t *s, uint32_t id, bool quiet);

static bool body_keep(px_clean_t *s, uint32_t id)                             // The body tag waits for its colours. False : not this one
{
    if (s->body_seen) return false;
    s->body_seen = true;
    if (!s->waited) s->wait = s->waited = true;
    if (s->direct || s->tag_n >= sizeof s->body || s->drop) return false;
    memcpy(s->body, s->tagb, s->tag_n); s->body[s->tag_n] = 0; s->body_n = (uint8_t)s->tag_n;
    memcpy(s->body_id, s->id, sizeof s->id); memcpy(s->body_names, s->names, sizeof s->names);
    open_block(s, id, false);
    s->body_wait = true; s->keep = false; s->line = s->space = true;
    return true;
}

static void tag_colour(px_clean_t *s)         // Before the tag is sent : colours of tables and titles
{
    if (tag_is(s->tag, "html")) { memcpy(s->html_id, s->id, sizeof s->id); memcpy(s->html_names, s->names, sizeof s->names); return; }
    if (tag_is(s->tag, "a")) { s->ink_a = look(s, PX_TEXT); return; }
    if (tag_is(s->tag, "span")) { const uint32_t c = s->names[0] ? look(s, PX_TEXT) : 0; if (c) s->ink_span = c; return; }
    const bool cell = tag_is(s->tag, "td") || tag_is(s->tag, "th"), title = tag_is(s->tag, "h1") || tag_is(s->tag, "h2") || tag_is(s->tag, "h3");
    if (tag_is(s->tag, "tr")) { s->row_back = look(s, PX_BACK); return; }
    if ((!cell && !title && !tag_is(s->tag, "table")) || s->direct || !s->opened || s->tag_n + 40u > PX_TAG) return;
    if (tag_is(s->tag, "table")) s->row_back = 0;
    px_colours_t p;
    page_colours(s, &p);
    s->tagb[s->tag_n] = 0;
    uint32_t c = look(s, title ? PX_TEXT : PX_BACK);
    char *e = s->tagb + s->tag_n;
    if (title) {
        if (c < PX_SOLID || c == p.text || px_contrast(c, p.back) < 300 || (!p.page && px_contrast(c, p.text) < 180)) return;       // Nearly the text : MicroWeb has its own colour for titles
        e = add_text(e, "><font color=\"");
    } else {
        if (cell && c < PX_SOLID) c = s->row_back;
        if (c < PX_SOLID || c == p.back || strstr(s->tagb, " bgcolor=") || px_contrast(c, p.text) < 400 || px_contrast(c, p.link) < 250) return;
        e = add_text(e, " bgcolor=\"");
    }
    e = hex(e, c);
    e = add_text(e, "\"");
    s->tag_n = (uint16_t)(e - s->tagb);
}

static bool open_block(px_clean_t *s, uint32_t id, bool quiet)
{
    if (s->deep >= PX_DEEP) { s->lost = true; return false; }
    if (s->look) back_open(s);
    s->open[s->deep] = (uint16_t)id; s->open_flags[s->deep++] = quiet;
    return true;
}

// Lazy pictures are there twice : for the script, and in <noscript>. One is enough
static bool img_twice(px_clean_t *s)
{
    const bool back = s->drop == D_ARIA || s->drop == D_JUMP || s->drop == D_BUTTON;       // A picture brings these parts back
    if (!reader(s) || (s->drop && (!back || s->sub)) || !s->opened) { s->img_last = 0; return false; }
    s->tagb[s->tag_n] = 0;
    const char *p = strstr(s->tagb, " src=\"");
    uint32_t h = 2166136261u;
    if (p) for (p += 6; *p && *p != '"'; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    if (!p || !*p) { s->img_last = 0; return false; }                      // None, or cut
    const bool twice = s->img_last == h && s->img_noscript != s->in_noscript;
    s->img_last = twice ? 0 : h; s->img_noscript = s->in_noscript;
    return twice;
}

static void tag_open(px_clean_t *s, dst_t *o, bool more)                      // more : its attributes are too long to wait for the end
{
    const uint32_t id = tag_id(s);
    const tag_t *t = &tags[s->tag];
    const uint8_t c = t->cls;
    if (name_is(s, "noscript")) s->in_noscript = true;
    if ((t->kind == K_SKIP || t->kind == K_SKIP_XML) && !nested(s->tag)) return;                      // T_SKIP does it
    if ((c & Q) && !s->sub) close_same(s);
    if (s->drop && s->root && tag_is(s->open[s->root - 1] & 0x8000u ? 0 : s->open[s->root - 1], "p") && is_block(s->tag)) { s->deep = (uint16_t)(s->root - 1); if (s->drop == D_JUMP) s->undo = true; else part_end(s); }
    if (c & V) {
        if (void_goes(s)) {
            if (tag_is(s->tag, "img")) {
                s->count.pictures++;
                trace(s, 100);
                // A link with only this picture would have nothing to click on
                if (s->pends > s->pend_base && tag_is(s->pend_id[s->pends - 1], "a") && s->alt_n && !(s->flags & (F_HIDDEN | F_W1))) {
                    const uint32_t at = s->alt_at, n = s->alt_n;
                    for (uint32_t i = 0; i < n; i++) text(s, o, s->tagb[at + i]);
                }
            } else trace(s, 101);
            s->keep = false;
            return;
        }
        if (tag_is(s->tag, "img") && !more && img_twice(s)) { trace(s, 102); s->keep = false; return; }
        if (s->opened) {
            const bool block = t->kind == K_BLOCK;
            if (block && s->pends == s->pend_base && s->brk) s->brk = false;
            before(s, o, block);
            sink(s, o, s->tagb, s->tag_n);
            s->line = block;
            if (t->kind != K_LAZY) s->space = block;
            if (tag_is(s->tag, "input") && s->drop && !s->sub) s->linked++;    // Worth to keep
            if (tag_is(s->tag, "img") && (s->drop == D_ARIA || s->drop == D_JUMP || s->drop == D_BUTTON) && !s->sub) s->undo = true;
        }
        return;
    }
    if (s->look) {
        if (tag_is(s->tag, "body") && body_keep(s, id)) return;
        tag_colour(s);
    }
    if (s->drop && s->drop < D_HIDDEN && (tag_is(s->tag, "main") || tag_is(s->tag, "article") || (s->drop == D_BUTTON && (c & H)))) s->undo = true;
    const uint32_t w = why(s);
    if (w && s->deep < PX_DEEP - 8) {
        if (!s->drop) {
            trace(s, w);
            open_block(s, id, false);
            part_begin(s, w);
        } else if (!s->sub && s->drop < D_HIDDEN && (w == D_BUTTON || (w == D_ARIA && (c & I)) || nested(s->tag) || (w == D_KNOWN && s->drop != D_MENU))) {
            open_block(s, id, false);
            s->sub = s->deep;
        } else if (!(c & I) || (s->root && s->open[s->root - 1] == id) || (s->sub && s->open[s->sub - 1] == id)) open_block(s, id, false);
    } else {
        const bool quiet = is_div(s->tag ? s->tag : 0x8000u) && s->tag_n == 4 && s->fresh && !more;       // <div><div>
        if (!(c & I) || (s->root && s->open[s->root - 1] == id) || (s->sub && s->open[s->sub - 1] == id)) if (open_block(s, id, quiet) && quiet) { s->keep = false; return; }
    }
    if (tag_is(s->tag, "form")) { s->in_form = true; if (!s->drop && (s->flags & F_SEARCH)) s->searched = true; }
    if (tag_is(s->tag, "title")) s->in_title = true;
    if (tag_is(s->tag, "a")) {
        s->in_link = s->flags & F_LINK; s->in_note = false;
        if ((s->flags & F_NOTE) && !s->drop) { s->in_link = false; s->in_note = true; s->keep = false; return; }        // Only its text
    }
    if (tag_is(s->tag, "button") && !s->in_form) { s->keep = false; return; }  // In a title : only its text
    if (!s->opened) return;
    if ((c & W) && !more && !(s->flags & F_NAME) && s->pends < sizeof s->pend_at / 2 && s->pend_n + s->tag_n + 1u <= PX_PEND) {
        s->pend_at[s->pends] = s->pend_n; s->pend_id[s->pends++] = (uint16_t)id;
        memcpy(s->pend + s->pend_n, s->tagb, s->tag_n); s->pend_n += s->tag_n;
        s->pend[s->pend_n++] = '>';
        s->keep = false;
        s->fresh = is_div(s->tag) && s->tag_n == 4;
    } else {
        before(s, o, t->kind != K_KEEP);
        sink(s, o, s->tagb, s->tag_n);
        if (t->kind != K_KEEP) s->line = true;
    }
    if (t->kind != K_KEEP) s->space = true;
}

static void tag_close(px_clean_t *s, dst_t *o)
{
    const uint32_t id = tag_id(s);
    const tag_t *t = &tags[s->tag];
    bool quiet = false;
    if (name_is(s, "noscript")) s->in_noscript = false;
    if (tag_is(s->tag, "form")) s->in_form = false;
    if (tag_is(s->tag, "title")) s->in_title = false;
    if (t->cls & V) return;
    const int i = find(s, id);
    if (s->drop && i >= 0 && i < s->root) {
        if (i == s->root - 1) s->deep = (uint16_t)i;
        if (s->drop == D_JUMP && s->jump < 250) { s->undo = true; s->root = 0; }                    // Not such a link : back, with this end
        else { part_end(s); if (i == s->deep) return; }
    }
    if (s->sub && i >= 0 && i < s->sub) {
        const bool all = i == s->sub - 1;
        s->sub = 0;
        if (all) { s->deep = (uint16_t)i; return; }
    }
    if (i >= 0 && i < s->deep) quiet = pop_to(s, i);
    if (tag_is(s->tag, "a")) {
        s->in_link = s->band_label = false; s->ink_a = 0;
        if (s->in_note) { s->in_note = false; if (!s->drop) return; }
    }
    else if (tag_is(s->tag, "span")) s->ink_span = 0;
    else if (tag_is(s->tag, "tr")) s->row_back = 0;
    else if (tag_is(s->tag, "head") && s->look && !s->waited) s->wait = s->waited = true;
    if (tag_is(s->tag, "body") || tag_is(s->tag, "html")) { s->tail = true; return; }               // Comes after the menus
    if (quiet) { if (!s->line) s->brk = true; s->fresh = false; s->space = true; return; }
    if (tag_is(s->tag, "button") && !s->in_form) { if (!s->line) s->brk = true; s->fresh = false; return; }
    if (!s->opened) return;
    s->fresh = false;
    if (pend_drop(s, id)) { if (is_block(s->tag)) s->space = true; return; }
    if (i < 0 && !(t->cls & I) && !s->lost) return;                                                  // The end of nothing
    before(s, o, is_block(s->tag));
    sink(s, o, s->tagb, s->tag_n);
    sink(s, o, ">", 1);
    if (is_block(s->tag)) { s->line = true; s->space = true; }
}

static void emit(px_clean_t *s, dst_t *o, const char *b, size_t n)            // A part of a tag
{
    if (!reader(s)) { put(o, b, n); return; }
    if (!s->direct && s->tag_n + n > PX_TAG) { s->direct = true; tag_open(s, o, true); }
    if (s->direct) { if (s->keep) sink(s, o, b, n); return; }
    memcpy(s->tagb + s->tag_n, b, n); s->tag_n += (uint16_t)n;
}
static void emits(px_clean_t *s, dst_t *o, const char *b) { emit(s, o, b, strlen(b)); }
static void emitc(px_clean_t *s, dst_t *o, char c) { emit(s, o, &c, 1); }

// ---- Tags ----

static void open_tag(px_clean_t *s, dst_t *o)
{
    if (s->opened) return;
    const tag_t *t = &tags[s->tag];
    s->opened = true;
    emits(s, o, s->close ? "</" : "<");
    emits(s, o, t->as ? t->as : t->name);
}

static void name_end(px_clean_t *s, dst_t *o)
{
    s->tag = 0;
    for (uint8_t i = 1; i < sizeof tags / sizeof *tags; i++) if (name_is(s, tags[i].name)) { s->tag = i; break; }
    const uint8_t k = tags[s->tag].kind;
    s->keep = k == K_KEEP || k == K_BLOCK || k == K_PRE;
    s->opened = false;
    s->flags = 0; s->tag_n = s->alt_n = 0; s->direct = false;
    if (s->look) {
        s->id[0] = s->names[0] = 0; s->url_n = 0;
        if (!s->close && s->svg && tag_is(s->tag, "svg")) { s->rec = true; memcpy(s->svg, "<svg", 4); s->svg_n = 4; }
    }
#ifdef PX_CLEAN_TRACE
    s->what[0] = 0;
#endif
    if (s->keep) open_tag(s, o);
}

static void tag_end(px_clean_t *s, dst_t *o)
{
    const tag_t *t = &tags[s->tag];
    s->state = T_TEXT;
    if (!reader(s)) {
        if (s->opened) { putch(o, '>'); s->space = t->kind == K_BLOCK; }
        if (t->kind == K_PRE) s->pre = !s->close;
    } else {
        if (s->close) tag_close(s, o);
        else {
            if (t->kind == K_LAZY) s->keep = true;
            if (!s->direct) tag_open(s, o, false);
            if (s->look && (s->flags & F_SHEET) && !(s->flags & F_OTHER) && tag_is(s->tag, "link") && s->url_n && s->url_n < sizeof s->url && !s->waited) s->sheet(s->arg, s->url, s->url_n);
            if (s->keep && s->opened) sink(s, o, ">", 1);
        }
        if (t->kind == K_PRE) s->pre = !s->close;
        if (nested(s->tag)) return;
    }
    if (!s->close && (t->kind == K_SKIP || (t->kind == K_SKIP_XML && !s->slash))) {
        strcpy(s->skip, t->name);
        s->feed = s->css && !s->waited && !(s->flags & F_OTHER) && tag_is(s->tag, "style");
        s->match = 0; s->skipped = 0;
        s->state = T_SKIP;
    } else s->rec = false;
}

static void attr_end(px_clean_t *s)          // The name is complete
{
    s->attr = A_NONE; s->hint = 0;
    if (s->close) return;
    for (uint8_t i = 0; i < A_NONE; i++) if ((tags[s->tag].attrs & B(i)) && name_is(s, attrs[i])) { s->attr = i; break; }
    if (!reader(s)) return;
    if (s->attr == A_DATASRC) s->hint = P_SRC;
    for (uint8_t i = 1; i < P_END; i++) if (name_is(s, hints[i])) { s->hint = i; break; }
}

static void attr_open(px_clean_t *s, dst_t *o)
{
    const char *n = attrs[s->attr == A_ID ? A_NAME : s->attr == A_DATASRC ? A_SRC : s->attr];
    open_tag(s, o);
    emitc(s, o, ' '); emits(s, o, n);
}

static void alt_letters(px_clean_t *s)        // The same for the text of a picture
{
    char b[PX_HOLD], w[PX_LETTERS_OUT];
    px_letters_t l;
    size_t n = 0;
    memset(&l, 0, sizeof l);
    l.lang = s->letters.lang; l.page_lang = s->letters.page_lang; l.other = s->letters.other;
    for (size_t i = 0; i <= s->hold_n; i++) {
        const bool own = i < s->hold_n && (s->hold[i] == '"' || s->hold[i] == '\'');
        const size_t k = i < s->hold_n ? px_letters(&l, s->hold[i], w) : px_letters_flush(&l, w);
        if (n + k > sizeof b) break;
        for (size_t j = 0; j < k; j++) b[n++] = own && j == k - 1 ? w[j] : w[j] == '"' ? '\'' : w[j] == '\'' && s->quote == '\'' ? '`' : w[j];     // Not the end of the value
    }
    memcpy(s->hold, b, n);
    s->hold_n = (uint16_t)n;
}

static void value_open(px_clean_t *s, dst_t *o)
{
    if (s->attr == A_ALT && s->plain_letters) alt_letters(s);
    attr_open(s, o);
    emitc(s, o, '='); emitc(s, o, s->quote == '\'' ? '\'' : '"');
    if (s->attr == A_ALT) { s->alt_at = s->tag_n; s->alt_n = s->hold_n; }
    emit(s, o, s->hold, s->hold_n);
    if (s->direct) s->alt_n = 0;
    s->hold_n = 0;
}

static void value_char(px_clean_t *s, dst_t *o, char c)
{
    if (s->look && s->hint == P_HREF && s->attr == A_NONE) { if (c != '"' || s->quote) { if (s->url_n < sizeof s->url) s->url[s->url_n++] = c; } return; }
    if (s->attr == A_NONE && !s->hint) return;
    if (!s->quote && c == '"') return;
    if (s->stream) { emitc(s, o, c); return; }
    if (s->hold_n < PX_HOLD) { s->hold[s->hold_n++] = c; return; }
    if (s->attr == A_NONE) return;                           // A hint : its start is enough
    if ((B(s->attr) & (URLS | B(A_CONTENT)))) { s->attr = A_NONE; return; }
    if (s->hint) hint_read(s);
    value_open(s, o);
    s->stream = true;
    emitc(s, o, c);
}

static int hex_of(char c) { c = low(c); return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static size_t find_in(const px_clean_t *s, const char *w)                       // Behind w in hold, 0 : not there
{
    const size_t n = strlen(w);
    for (size_t i = 0; i + n <= s->hold_n; i++) { size_t k = 0; while (k < n && low(s->hold[i + k]) == w[k]) k++; if (k == n) return i + n; }
    return 0;
}

// The results of DuckDuckGo go to a page of its own, with only a script and the real address. The link gets that address
static void direct_link(px_clean_t *s)
{
    if (!find_in(s, "duckduckgo.com/l/?")) return;
    size_t i = find_in(s, "uddg="), n = 0;
    if (!i) return;
    char b[PX_HOLD];
    while (i < s->hold_n && s->hold[i] != '&') {
        char c = s->hold[i++];
        if (c == '%' && i + 1 < s->hold_n && hex_of(s->hold[i]) >= 0 && hex_of(s->hold[i + 1]) >= 0) {
            const int v = hex_of(s->hold[i]) << 4 | hex_of(s->hold[i + 1]);
            if (v > ' ' && v < 127 && v != '"' && v != '\'' && v != '<' && v != '>' && v != '%') { c = (char)v; i += 2; }
        }
        if (n + 5 > sizeof b) return;
        if (c == '&') { memcpy(b + n, "&amp;", 5); n += 5; } else b[n++] = c;
        if (n == 8 && !memcmp(b, "https://", 8)) { memcpy(b, "http://", 7); n = 7; }
    }
    if (n < 10 || memcmp(b, "http://", 7)) return;
    memcpy(s->hold, b, n);
    s->hold_n = (uint16_t)n;
}

static void go_on(px_clean_t *s)              // <meta http-equiv=refresh content="0;URL=...">
{
    size_t i = 0, e = s->hold_n;
    while (i < e && (is_space(s->hold[i]) || s->hold[i] == '.' || (s->hold[i] >= '0' && s->hold[i] <= '9'))) i++;
    if (!i || i >= e || (s->hold[i] != ';' && s->hold[i] != ',')) return;
    i++;
    while (i < e && is_space(s->hold[i])) i++;
    if (find_in(s, "url=") != i + 4) return;
    i += 4;
    while (i < e && (is_space(s->hold[i]) || s->hold[i] == '\'' || s->hold[i] == '"')) i++;
    while (e > i && (is_space(s->hold[e - 1]) || s->hold[e - 1] == '\'' || s->hold[e - 1] == '"')) e--;
    size_t n = 0;
    for (; i < e; i++) { const char c = s->hold[i]; if (c == '"' || c == '<' || c == '>') return; s->go[n++] = c; if (n == 8 && !memcmp(s->go, "https://", 8)) { memcpy(s->go, "http://", 7); n = 7; } }
    if (n > 10 && !memcmp(s->go, "javascript:", 11)) n = 0;
    s->go_n = (uint16_t)n;
}

static void value_end(px_clean_t *s, dst_t *o)
{
    if (s->attr == A_HREF && !s->stream) direct_link(s);
    if (s->attr == A_CONTENT && !s->stream && !s->close && tag_is(s->tag, "meta")) go_on(s);
    if (s->attr != A_NONE && !s->stream) {
        bool ok = true;
        if (B(s->attr) & URLS) ok = !value_starts(s, "data:") && !value_starts(s, "javascript:");
        if (s->attr == A_CONTENT) ok = value_has(s, "charset=");
        if (s->attr == A_ID && s->hold_n < 9 && value_starts(s, "mw") && reader(s)) ok = false;        // Wikipedia numbers all its parts
        if (!ok) s->attr = A_NONE;
        if ((s->attr == A_CHARSET && !value_starts(s, "utf")) || (s->attr == A_CONTENT && !value_has(s, "charset=utf"))) s->letters.other = true;
    }
    if (s->hint && !s->stream) {
        hint_read(s);
#ifdef PX_CLEAN_TRACE
        if (s->hint <= P_ROLE && !s->close) { size_t k = strlen(s->what), m = 0; while (m < s->hold_n && k < sizeof s->what - 3) s->what[k++] = s->hold[m++]; if (k < sizeof s->what - 1) s->what[k++] = ' '; s->what[k] = 0; }
#endif
    }
    if (s->attr != A_NONE) {
        if (!s->stream) value_open(s, o);
        emitc(s, o, s->quote == '\'' ? '\'' : '"');
    }
    s->hold_n = 0; s->stream = false;
}

static void alone(px_clean_t *s, dst_t *o)   // Attribute without a value
{
    if (s->attr == A_CHECKED || s->attr == A_SELECTED || s->attr == A_ISMAP) attr_open(s, o);
    if (s->hint == P_HIDDEN) s->flags |= F_HIDDEN;
}

static void letter(px_clean_t *s, char c)    // Counts it : is this a menu, is this an empty page ?
{
    if (!s->drop) {
        if (!s->in_title) s->shown++;
        return;
    }
    if (s->sub) return;
    if (s->in_link) s->linked++; else s->plain++;
    if (s->drop == D_JUMP && s->jump < 250) {
        static const char a[] = "skip", b[] = "jumpto";
        const char l = low(c);
        if (s->jump < 4 && l == a[s->jump]) s->jump = s->jump == 3 ? 100 : (uint8_t)(s->jump + 1);
        else if (!s->jump && l == 'j') s->jump = 101;
        else if (s->jump > 100 && l == b[s->jump - 100]) s->jump = s->jump == 105 ? 255 : (uint8_t)(s->jump + 1);
        else s->undo = true;
    }
}

static void text(px_clean_t *s, dst_t *o, char c)
{
    const bool space = is_space(c) && !s->pre;
    if (!reader(s)) {
        if (space) { if (!s->space) { putch(o, ' '); s->space = true; } return; }
        s->space = false;
        putch(o, c);
        return;
    }
    if (space) {
        if (s->drop == D_JUMP && s->jump == 100) s->jump = 255;               // "Skip ..."
        if (s->space || s->brk) return;
        before(s, o, false);
        sink(s, o, " ", 1);
        s->space = true;
        return;
    }
    if (s->look && !s->body_seen && s->waited && !s->in_title && !s->drop) { s->body_seen = s->body_wait = s->made = true; }
    before(s, o, false);
    s->space = false; s->line = false;
    sink(s, o, &c, 1);
    if (!is_space(c)) letter(s, c);
}

static void letters(px_clean_t *s, dst_t *o, int c)          // -1 : the text ends here
{
    char w[PX_LETTERS_OUT];
    const size_t n = c < 0 ? px_letters_flush(&s->letters, w) : px_letters(&s->letters, (char)c, w);
    for (size_t i = 0; i < n; i++) text(s, o, w[i]);
}

static bool in_tag(const char *b, uint32_t n, const char *w, const char **v, uint32_t *vn)          // Attribute of the tag at b, w : " name="
{
    const uint32_t k = (uint32_t)strlen(w);
    char q = 0;
    for (uint32_t i = 0; i + k < n && (q || b[i] != '>'); i++) {
        if (q) { if (b[i] == q) q = 0; continue; }
        if (b[i] == '"' || b[i] == '\'') { q = b[i]; continue; }
        if (!is_space(b[i])) continue;
        uint32_t m = 0;
        while (m < k && low(is_space(b[i + m]) ? ' ' : b[i + m]) == w[m]) m++;
        if (m < k) continue;
        i += k;
        if (b[i] == '"' || b[i] == '\'') { q = b[i++]; const char *e = memchr(b + i, q, n - i); if (!e) return false; *v = b + i; *vn = (uint32_t)(e - b) - i; }
        else { *v = b + i; for (*vn = 0; i + *vn < n && !is_space(b[i + *vn]) && b[i + *vn] != '>'; ) ++*vn; }
        return true;
    }
    return false;
}

static uint32_t svg_styles(px_clean_t *s, char *to, uint32_t max)             // The rules of the site for the names in this drawing
{
    uint32_t n = 0, seen[24], seen_n = 0;
    for (uint32_t i = 0; i + 8 < s->svg_n && seen_n < 24; i++) {
        if (s->svg[i] != ' ' || memcmp(s->svg + i, " class=", 7) || (s->svg[i + 7] != '"' && s->svg[i + 7] != '\'')) continue;
        const char q = s->svg[i + 7];
        for (i += 8; i < s->svg_n && s->svg[i] != q && seen_n < 24; ) {
            char w[80];
            uint32_t k = 0, h = 2166136261u;
            while (i < s->svg_n && is_space(s->svg[i])) i++;
            for (; i < s->svg_n && !is_space(s->svg[i]) && s->svg[i] != q; i++) { if (k < sizeof w - 1) w[k++] = s->svg[i]; h = (h ^ (uint8_t)s->svg[i]) * 16777619u; }
            w[k] = 0;
            bool old = !k || k >= sizeof w - 1;
            for (uint32_t m = 0; m < seen_n; m++) if (seen[m] == h) old = true;
            for (uint32_t m = 0; m < k; m++) if (!is_letter(w[m]) && !(w[m] >= '0' && w[m] <= '9') && w[m] != '-' && w[m] != '_') old = true;
            if (old) continue;
            seen[seen_n++] = h;
            const px_who_t who = { "", "", w };
            static const struct { int what; const char *name; } p[] = { { PX_TEXT, "color:" }, { PX_FILL, "fill:" }, { PX_STROKE, "stroke:" } };
            char b[160], *e = b;
            for (int m = 0; m < 3; m++) {
                const uint32_t c = px_look(s->look, &who, p[m].what);
                if (!c || (c == PX_SAME && !m)) continue;
                e = add_text(e, p[m].name);
                e = c >= PX_SOLID ? hex(e, c) : add_text(e, c == PX_SAME ? "currentColor" : "none");
                e = add_text(e, ";");
            }
            if (e == b || n + k + (uint32_t)(e - b) + 24 > max) continue;
            if (!n) n = (uint32_t)(add_text(to, "<style>") - to);
            to[n++] = '.'; memcpy(to + n, w, k); n += k;
            to[n++] = '{'; memcpy(to + n, b, (size_t)(e - b)); n += (uint32_t)(e - b);
            to[n++] = '}';
        }
    }
    if (n) n = (uint32_t)(add_text(to + n, "</style>") - to);
    return n;
}

#define BAND_END "</td></tr></table></font>"
static void band_open(const px_clean_t *s, dst_t *o)
{
    char b[24], *e = hex(b, s->band);
    *e = 0;
    puts0(o, "<font color=\""); puts0(o, px_contrast(s->band, 0xFFFFFFFFu) >= px_contrast(s->band, PX_SOLID) ? "#ffffff" : "#000000");
    puts0(o, "\"><table width=\"100%\" cellspacing=\"0\" cellpadding=\"5\" bgcolor=\""); puts0(o, b); puts0(o, "\"><tr><td>");
}
static void drawing(px_clean_t *s, dst_t *o)  // <svg>...</svg> is in s->svg : a logo becomes a picture, the small signs of the buttons do not
{
    const char *b = s->svg, *v;
    uint32_t n = s->svg_n, vn, end = 0;
    const bool menu = (s->drop == D_MENU || s->drop == D_ARIA) && !s->sub && s->shown < PAGE_MIN;      // The logo is often in the first menu
    const bool logo = s->logo_at && s->at - s->logo_at < n + 700;
    float w, h;
    bool more;
    char q = 0;
    if ((s->drop && !(menu && s->pics == 0)) || s->pics >= 8 || !s->waited || (s->flags & F_HIDDEN)) return;
    if (in_tag(b, n, " width=", &v, &vn) && v[-1] == '=') return;        // Without the signs around it it is not for the drawing code
    if (!px_svg_size((const uint8_t *)b, n, &w, &h, &more)) return;
    while (end < n && (q || b[end] != '>')) { if (q) { if (b[end] == q) q = 0; } else if (b[end] == '"' || b[end] == '\'') q = b[end]; end++; }
    if (++end >= n) return;
    const bool sized = (in_tag(b, end, " width=", &v, &vn) && vn && v[vn - 1] != '%') || (in_tag(b, end, " height=", &v, &vn) && vn && v[vn - 1] != '%');
    const bool title = in_tag(b, end, " aria-label=", &v, &vn) && vn;
    if (!sized && w > (logo ? 160.0f : 120.0f)) { const float k = (logo ? 160.0f : 120.0f) / w; w *= k; h *= k; }
    if (!sized && h > 60) { w *= 60 / h; h = 60; }
    if (w > 600) { h *= 600 / w; w = 600; }
    if (h > 400) { w *= 400 / h; h = 400; }
    const bool wide = w >= h * 1.6f && w >= 60 && h >= 12;
    if (!logo && !wide && (!sized || menu || (s->flags & F_ARIA) || w < (title ? 40 : 64) || h < 12)) return;
    if (logo && (w < 24 || h < 8)) return;
    bool shape = false;                                      // Only a <use> of something that is somewhere else : nothing to draw
    static const char *const draws[] = { "<path", "<rect", "<circle", "<polygon", "<ellipse", "<polyline", "<line" };
    for (uint32_t i = end; i + 9 < n && !shape; i++) if (b[i] == '<') for (size_t k = 0; k < sizeof draws / sizeof *draws; k++) if (!memcmp(b + i, draws[k], strlen(draws[k]))) shape = true;
    if (!shape) return;

    // The words for it
    char alt[64] = "";
    if (title) copy(alt, sizeof alt, v, vn);
    else {
        static const char *const words[] = { "<title", "<desc" };
        for (int k = 0; k < 2 && !alt[0]; k++) for (uint32_t i = end; i + 8 < n; i++) if (b[i] == '<' && !memcmp(b + i, words[k], strlen(words[k]))) {
            while (i < n && b[i] != '>') i++;
            uint32_t e = ++i;
            while (e < n && b[e] != '<') e++;
            if (e < n) copy(alt, sizeof alt, b + i, e - i);
            break;
        }
        if (!alt[0] && s->label[0] && s->at - s->label_at < n + 700) copy(alt, sizeof alt, s->label, strlen(s->label));
    }
    for (char *c = alt; *c; c++) if (*c == '"' || *c == '<' || *c == '>' || (uint8_t)*c < ' ') *c = ' ';
    if (s->plain_letters) { s->hold_n = (uint16_t)strlen(alt); memcpy(s->hold, alt, s->hold_n); s->quote = '"'; alt_letters(s); if (s->hold_n < sizeof alt) { memcpy(alt, s->hold, s->hold_n); alt[s->hold_n] = 0; } s->hold_n = 0; }

    // Its own colour, the rules for its names, and what is behind it
    px_colours_t p;
    page_colours(s, &p);
    while (s->backs && s->backs_at[s->backs - 1].deep >= s->deep) s->backs--;
    const uint32_t up = s->backs ? s->backs_at[s->backs - 1].text : 0, under = s->backs && s->backs_at[s->backs - 1].back ? s->backs_at[s->backs - 1].back : p.back;
    const uint32_t ink = s->ink_span >= PX_SOLID ? s->ink_span : s->ink_a >= PX_SOLID ? s->ink_a : up ? up : p.text;
    char head[32], *e = add_text(head, " color=\""), add[700], to[64];
    e = hex(e, ink); e = add_text(e, "\"");
    const uint32_t hn = (uint32_t)(e - head), an = svg_styles(s, add, sizeof add);
    const uint32_t from = end - (b[end - 2] == '/');
    if (n + hn + an + 6 > s->svg_max || from != end) return;
    memmove(s->svg + end + hn + an, s->svg + end, n - end); memcpy(s->svg + end + hn, add, an);
    memmove(s->svg + 4 + hn, s->svg + 4, end - 4); memcpy(s->svg + 4, head, hn);
    n += hn + an;
    if (s->svg[n - 1] != '>') s->svg[n++] = '>';
    bool band = !s->band && !s->band_shown && !s->drop && under >= PX_SOLID && under != p.back && s->shown < PAGE_MIN && px_contrast(under, p.back) >= 130;
    for (uint32_t i = 0; i < s->deep && band; i++) if (cls(s->open[i]) & (T | Q | H)) band = false;           // Only between the blocks
    uint32_t floor = under;
    if (band) { floor = PX_SOLID; for (int k = 0; k < 24; k += 8) floor |= ((under >> k & 255) + 25) / 51 * 51 << k; }       // One of the colours that MicroWeb has : the same in the picture and around it
    if (!s->picture(s->arg, s->svg, n, floor, floor != p.back, to, sizeof to)) return;
    s->pics++;
    char t[240], *z = add_text(t, "<img src=\"");
    z = add_text(z, to); z = add_text(z, "\" width=\"");
    for (int k = 0; k < 2; k++) {
        uint32_t x = (uint32_t)((k ? h : w) + 0.5f);
        if (x >= 100) *z++ = (char)('0' + x / 100);
        if (x >= 10) *z++ = (char)('0' + x / 10 % 10);
        *z++ = (char)('0' + x % 10);
        z = add_text(z, k ? "\" alt=\"" : "\" height=\"");
    }
    z = add_text(z, alt); z = add_text(z, "\">");
    if (s->drop) { if (s->body_wait) body_out(s, o); puts0(o, t); puts0(o, "<br>"); return; }         // Before the menu
    before(s, o, band);
    if (band) { s->band = floor; s->band_shown = s->shown + 1; s->band_label = s->in_link; band_open(s, o); }
    sink(s, o, t, (size_t)(z - t));
    if (band) puts0(o, BAND_END);
    s->line = s->space = band;
}

static bool links_out(px_clean_t *s, dst_t *o, uint32_t end);

static size_t clean(px_clean_t *s, const uint8_t *in, size_t n, size_t *used, uint8_t *out)
{
    dst_t o = { out, 0 };
    size_t i = 0;
    if (s->band_run) {                                         // The menu as a line of links, in the colour of the bar
        if (s->drain == s->start + 4) band_open(s, &o);
        while (s->drain < s->drain_end && o.n + 1300 < PX_CLEAN_OUT(0)) links_out(s, &o, s->drain_end);
        if (s->drain >= s->drain_end) {
            if (s->end_link) puts0(&o, "</a>");
            puts0(&o, BAND_END);
            s->band_run = s->end_link = s->end_skip = s->sep = s->any = s->brk = false; s->line = s->space = true;
            s->store_n = s->start; s->drain = s->drain_end = 0; s->band = 0; s->band_shown = 0xFFFFFFFFu;
        }
        s->out += (uint32_t)o.n;
        *used = 0;
        return o.n;
    }
    if (s->drain < s->drain_end) {                             // First what goes back to its place
        size_t k = s->drain_end - s->drain;
        if (k > PX_TAG) k = PX_TAG;
        memcpy(out, s->store + s->drain, k);
        s->drain += (uint32_t)k;
        if (s->drain == s->drain_end) s->store_n = s->start;
        s->out += (uint32_t)k;
        *used = 0;
        return k;
    }
    if (s->wait) { *used = 0; return 0; }
    for (; i < n; i++) {
        const char c = (char)in[i];
        s->at++;
        if (s->rec) { if (s->svg_n < s->svg_max) s->svg[s->svg_n] = c; s->svg_n++; }
        switch (s->state) {
        case T_TEXT:
            if (c == '<') { if (s->plain_letters) letters(s, &o, -1); s->state = T_OPEN; s->close = false; }
            else if (s->plain_letters) letters(s, &o, (uint8_t)c);
            else text(s, &o, c);
            break;
        case T_OPEN:
            if (c == '/' && !s->close) { s->close = true; break; }
            if (is_letter(c)) { s->name_n = 0; s->slash = false; add_name(s, c); s->state = T_NAME; break; }
            if (!s->close && c == '!') { s->state = T_BANG; s->match = 0; break; }
            if (c == '?' || s->close) { s->state = c == '>' ? T_TEXT : T_DECL; break; }
            if (reader(s)) for (const char *e = "&lt;"; *e; e++) text(s, &o, *e); else puts0(&o, "&lt;");      // Only a sign in the text
            s->space = false;
            s->state = T_TEXT;
            i--;
            break;
        case T_BANG:
            if (c == '-' && ++s->match == 2) { s->state = T_COMMENT; }    // These two also count for the end : <!-->
            else if (c != '-') s->state = c == '>' ? T_TEXT : T_DECL;
            break;
        case T_DECL: if (c == '>') s->state = T_TEXT; break;
        case T_COMMENT:
            if (c == '-') { if (s->match < 2) s->match++; }
            else if (c == '>' && s->match == 2) s->state = T_TEXT;
            else s->match = 0;
            break;
        case T_SKIP: {                                          // Until </name
            if (reader(s) && ++s->skipped > 2 * SKIP_MAX && strcmp(s->skip, "script") && strcmp(s->skip, "style")) { s->state = T_TEXT; break; }
            const size_t w = strlen(s->skip) + 2;
            if (s->match == w && (is_space(c) || c == '>' || c == '/')) {
                s->state = c == '>' ? T_TEXT : T_SKIP_END;
                if (s->feed) { px_css_break(s->css); s->feed = false; }
                if (s->rec) { s->rec = false; if (s->svg_n <= s->svg_max) drawing(s, &o); }
                break;
            }
            const uint8_t old = s->match;
            const char want = s->match == 0 ? '<' : s->match == 1 ? '/' : s->match < w ? s->skip[s->match - 2] : 0;
            if (want && low(c) == want) s->match++;
            else s->match = c == '<';
            if (s->feed && s->match <= old) {                   // What looked like the end is a part of it
                if (old) px_css_data(s->css, (const uint8_t *)"</style", old);
                if (!s->match) px_css_data(s->css, (const uint8_t *)&c, 1);
            }
            break; }
        case T_SKIP_END: if (c == '>') s->state = T_TEXT; break;
        case T_NAME:
            if (is_space(c) || c == '/' || c == '>') {
                name_end(s, &o);
                if (s->rec) { s->svg[s->svg_n++] = c; }
                s->slash = c == '/';
                if (c == '>') tag_end(s, &o); else s->state = T_SPACE;
            } else add_name(s, c);
            break;
        case T_SPACE:                                           // Before an attribute
            if (c == '>') { tag_end(s, &o); break; }
            if (is_space(c)) break;
            s->slash = c == '/';
            if (c == '/') break;
            s->name_n = 0; add_name(s, c);
            s->state = T_ATTR;
            break;
        case T_ATTR:
            if (c == '=') { attr_end(s); s->state = T_BEFORE; break; }
            if (is_space(c)) { attr_end(s); s->state = T_AFTER; break; }
            if (c == '>' || c == '/') { attr_end(s); alone(s, &o); s->slash = c == '/'; if (c == '>') tag_end(s, &o); else s->state = T_SPACE; break; }
            add_name(s, c);
            break;
        case T_AFTER:
            if (is_space(c)) break;
            if (c == '=') { s->state = T_BEFORE; break; }
            alone(s, &o);
            s->state = T_SPACE;
            i--;
            break;
        case T_BEFORE:
            if (is_space(c)) break;
            s->hold_n = 0; s->stream = false; s->quote = 0;
            if (c == '>') { tag_end(s, &o); break; }
            s->state = T_VALUE;
            if (c == '"' || c == '\'') s->quote = (uint8_t)c; else value_char(s, &o, c);
            break;
        case T_VALUE:
            if (s->quote ? c == (char)s->quote : is_space(c) || c == '>') {
                value_end(s, &o);
                s->slash = false;
                if (c == '>' && !s->quote) tag_end(s, &o); else s->state = T_SPACE;
            } else value_char(s, &o, c);
            break;
        }
        if (!reader(s)) continue;
        if (s->wait && !s->undo) { i++; break; }
        if (s->drop) { s->skipped++; s->count.bytes++; if (s->state == T_TEXT && !s->undo) check(s); }
        if (s->undo) { part_back(s, &o); i++; break; }
        if (s->band_run) { i++; break; }
        if (!s->purged && !s->drop && s->shown >= PAGE_MIN) purge(s);
    }
    *used = i;
    s->in += (uint32_t)i; s->out += (uint32_t)o.n;
    return o.n;
}

size_t px_clean(px_clean_t *s, const uint8_t *in, size_t n, uint8_t *out) { size_t used; return clean(s, in, n, &used, out); }

size_t px_reader(px_clean_t *s, const uint8_t *in, size_t n, size_t *used, uint8_t *out)
{
    if (s->store_max < PX_STORE_MIN) s->store = NULL;
    return clean(s, in, n, used, out);
}

// ---- The end : the menus as a few lines of links ----

static size_t tag_length(const uint8_t *b, size_t n)                          // 0 : cut
{
    char q = 0;
    for (size_t i = 1; i < n; i++) {
        const char c = (char)b[i];
        if (q) { if (c == q) q = 0; } else if (c == '"' || c == '\'') q = c; else if (c == '>') return i + 1;
    }
    return 0;
}

static bool tag_starts(const uint8_t *b, size_t n, const char *w)
{
    const size_t k = strlen(w);
    return n > k + 1 && !memcmp(b + 1, w, k) && (b[k + 1] == '>' || b[k + 1] == ' ');
}

static bool in_tag_text(const uint8_t *b, size_t n, const char *w)
{
    const size_t k = strlen(w);
    for (size_t i = 0; i + k <= n; i++) if (!memcmp(b + i, w, k)) return true;
    return false;
}

static void end_text(px_clean_t *s, dst_t *o)
{
    if (s->sep && s->any) puts0(o, s->end_link ? " " : " | ");
    s->sep = false; s->any = true;
}

static bool links_out(px_clean_t *s, dst_t *o, uint32_t end)                  // One tag or some text of the store. False : no room
{
    const uint8_t *b = s->store + s->drain;
    const size_t n = end - s->drain;
    if (s->end_skip) {                                          // To a place on this page : in the bar it is only for its scripts
        size_t k = 0;
        if (tag_starts(b, n, "/a")) { s->end_skip = false; s->sep = true; k = tag_length(b, n); }
        else do k++; while (k < n && b[k] != '<');
        s->drain = k ? s->drain + (uint32_t)k : end;
        return true;
    }
    if (b[0] != '<') {
        size_t k = 0;
        while (k < n && k < 500 && b[k] != '<') k++;
        size_t a = 0;
        while (a < k && is_space((char)b[a])) a++;
        if (a < k) { end_text(s, o); put(o, (const char *)b + a, k - a); }
        s->drain += (uint32_t)k;
        return true;
    }
    size_t k = tag_length(b, n);
    if (!k) { s->drain = end; return true; }
    static const char *const same[] = { "form", "/form", "input", "button", "/button", "select", "/select", "option", "/option" };
    bool copy = false;
    for (size_t i = 0; i < sizeof same / sizeof *same; i++) if (tag_starts(b, n, same[i])) copy = true;
    if (k > 1200) copy = false;
    else if (s->band_run && tag_starts(b, n, "a") && in_tag_text(b, k, "href=\"#")) s->end_skip = true;
    else if (tag_starts(b, n, "a")) { if (!s->end_link) { end_text(s, o); copy = s->end_link = true; } }
    else if (tag_starts(b, n, "/a")) { copy = s->end_link; s->end_link = false; s->sep = true; }
    else if (copy) end_text(s, o);
    else if (!tag_starts(b, n, "b") && !tag_starts(b, n, "/b") && !tag_starts(b, n, "i") && !tag_starts(b, n, "/i")) s->sep = true;
    if (copy) put(o, (const char *)b, k);
    s->drain += (uint32_t)k;
    return true;
}

enum { E_START, E_PARTS, E_PART, E_CLOSE, E_DONE };

size_t px_reader_end(px_clean_t *s, uint8_t *out)
{
    dst_t o = { out, 0 };
    if (!reader(s) || s->end_state == E_DONE) return 0;
    const size_t max = PX_CLEAN_OUT(0);
    if (s->end_state == E_START) {
        size_t used;
        if (s->drain < s->drain_end) return clean(s, NULL, 0, &used, out);
        if (s->plain_letters && !s->drop) letters(s, &o, -1);
        if (s->drop) {                                         // Its end never came
            if (s->drop == D_JUMP && s->jump < 250) { part_back(s, &o); if (o.n) return o.n; if (s->drain < s->drain_end) return clean(s, NULL, 0, &used, out); }
            else part_end(s);
        }
        if (s->body_wait) body_out(s, &o);
        s->empty = s->shown < PAGE_MIN;
        s->drain = s->start = 0; s->drain_end = 0;
        s->end_state = E_PARTS;
        if (s->go_n && s->shown < 60) { puts0(&o, "<p>This page goes on to: <a href=\""); put(&o, s->go, s->go_n); puts0(&o, "\">"); put(&o, s->go, s->go_n); puts0(&o, "</a></p>"); }
        if (!s->empty && s->store_n) puts0(&o, "<hr><p>Menus of this page:</p><p>");
    }
    while (o.n + 1300 < max && s->end_state < E_CLOSE) {
        if (s->end_state == E_PARTS) {
            if (s->start + 4 > s->store_n) { s->end_state = E_CLOSE; break; }
            const uint32_t n = s->store[s->start + 1] + ((uint32_t)s->store[s->start + 2] << 8);
            s->drain = s->start + 4; s->start = s->drain_end = s->drain + n;
            s->sep = true; s->name_n = 0;
            if (n && s->store[s->drain] == '<') for (uint32_t i = s->drain + 1; i < s->drain_end && is_letter((char)s->store[i]) && s->name_n < 12; i++) add_name(s, (char)s->store[i]);
            s->end_state = E_PART;
        }
        if (s->drain >= s->drain_end) {
            if (s->end_link) { puts0(&o, "</a>"); s->end_link = false; }
            if (s->empty && s->name_n) { puts0(&o, "</"); put(&o, s->name, s->name_n); putch(&o, '>'); }       // Its own end was not kept
            s->end_state = E_PARTS;
            continue;
        }
        if (!s->empty) { links_out(s, &o, s->drain_end); continue; }
        size_t k = s->drain_end - s->drain;                    // Nearly nothing else is on the page : as it was
        if (k > 1000) k = 1000;
        put(&o, (const char *)s->store + s->drain, k);
        s->drain += (uint32_t)k;
    }
    if (s->end_state == E_CLOSE) {
        if (!s->empty && s->store_n) puts0(&o, "</p>");
        if (s->tail) puts0(&o, "</body></html>");
        s->end_state = E_DONE;
    }
    s->out += (uint32_t)o.n;
    return o.n;
}
