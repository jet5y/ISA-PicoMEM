/* PicoMEM secure page helper : the colours of a site, see proxy_style.h */
#include "proxy_style.h"
#include "proxy_svg.h"
#ifdef __GNUC__
#pragma GCC optimize("Os")
#endif
#include <string.h>

#define RULES     900u
#define VARS      500u
#define REFS      160u
#define PRELUDE   200u                   // Selector or @media
#define VALUE     160u
#define KEYS      24u                    // Selectors of one rule that are kept
#define SCREEN_W  800.0f
#define SCREEN_H  600.0f
#define REF       0x03000000u            // The colour is in a name (--x) : place in refs
#define START     2166136261u

// key : made of the selector, its last 3 bits are the property and "important"
typedef struct { uint32_t key, value; } pair_t;

struct px_sheet { uint16_t rules, vars, refs, spare; pair_t p[]; };   // Rules (sorted), names, uses of the names (key : the name, value : if it is not known)

enum { M_SELECTOR, M_NAME, M_VALUE, M_SKIP };
struct px_css {
    pair_t   rule[RULES], var[VARS], ref[REFS];
    uint32_t rules, vars, refs;
    uint32_t key[KEYS], keys, nest, depth;
    uint8_t  mode, back, quote, slash;   // back : mode after a part that is skipped. slash : 1 after /, 2 in a comment, 3 after its *
    bool     escape, odd, root, full;    // odd : the selector has letters that are not read. root : it is for the whole page
    uint16_t paren;
    uint32_t n, name_n, name_hash;
    char     b[PRELUDE + 4], name[20];
};

// ---- Letters ----

static bool space(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f'; }
static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
static bool digit(char c) { return c >= '0' && c <= '9'; }
static bool word(char c) { return (low(c) >= 'a' && low(c) <= 'z') || digit(c) || c == '-' || c == '_' || (uint8_t)c >= 128; }
static uint32_t mix(uint32_t h, char c) { return (h ^ (uint8_t)c) * 16777619u; }
static bool begins(const char *b, size_t n, const char *w) { for (size_t i = 0; w[i]; i++) if (i >= n || low(b[i]) != w[i]) return false; return true; }
static bool same(const char *b, size_t n, const char *w) { return strlen(w) == n && begins(b, n, w); }
static bool has(const char *b, size_t n, const char *w) { for (size_t i = 0; i < n; i++) if (begins(b + i, n - i, w)) return true; return false; }
static void trim(const char **b, size_t *n) { while (*n && space(**b)) { (*b)++; (*n)--; } while (*n && space((*b)[*n - 1])) (*n)--; }

static bool number(const char *b, size_t n, size_t *at, float *out)
{
    size_t i = *at, digits = 0;
    float v = 0, k = 1;
    bool minus = false;
    while (i < n && space(b[i])) i++;
    if (i < n && (b[i] == '-' || b[i] == '+')) minus = b[i++] == '-';
    for (; i < n && digit(b[i]); i++, digits++) if (v < 1e7f) v = v * 10 + (float)(b[i] - '0');
    if (i < n && b[i] == '.') for (i++; i < n && digit(b[i]); i++, digits++) if (k > 1e-6f) { k *= 0.1f; v += k * (float)(b[i] - '0'); }
    if (!digits) return false;
    *out = minus ? -v : v;
    *at = i;
    return true;
}

// ---- @media ----

static bool size_of(const char *b, size_t n, float *out)                      // "48rem", in points
{
    size_t i = 0;
    trim(&b, &n);
    if (!number(b, n, &i, out)) return false;
    if (same(b + i, n - i, "em") || same(b + i, n - i, "rem")) *out *= 16;
    else if (i != n && !same(b + i, n - i, "px")) return false;
    return true;
}

static bool compare(float a, bool less, bool equal, float b) { return (equal && a == b) || (less ? a < b : a > b); }

static bool feature(const char *b, size_t n)                                  // The part inside of the ( )
{
    trim(&b, &n);
    while (n > 2 && *b == '(' && b[n - 1] == ')') { b++; n -= 2; trim(&b, &n); }
    const char *colon = memchr(b, ':', n);
    float v;
    if (!colon) {
        if (same(b, n, "color") || same(b, n, "hover") || same(b, n, "width")) return true;
        const float mine = has(b, n, "width") ? SCREEN_W : has(b, n, "height") ? SCREEN_H : 0;      // 600px <= width < 900px
        bool any = false;
        if (mine == 0) return false;
        for (size_t i = 0, from = 0; i < n; i++) {
            if (b[i] != '<' && b[i] != '>') continue;
            const bool less = b[i] == '<', equal = i + 1 < n && b[i + 1] == '=';
            const size_t r = i + (equal ? 2u : 1u);
            size_t e = r;
            while (e < n && b[e] != '<' && b[e] != '>') e++;
            if (size_of(b + from, i - from, &v)) { if (!compare(v, less, equal, mine)) return false; }
            else if (!size_of(b + r, e - r, &v) || !compare(mine, less, equal, v)) return false;
            any = true;
            from = r; i = r - 1;
        }
        return any;
    }
    size_t k = (size_t)(colon - b), vn = n - k - 1;
    const char *w = colon + 1;
    while (k && space(b[k - 1])) k--;
    trim(&w, &vn);
    if (same(b, k, "min-width")) return size_of(w, vn, &v) && v <= SCREEN_W;
    if (same(b, k, "max-width")) return size_of(w, vn, &v) && v >= SCREEN_W;
    if (same(b, k, "min-height")) return size_of(w, vn, &v) && v <= SCREEN_H;
    if (same(b, k, "max-height")) return size_of(w, vn, &v) && v >= SCREEN_H;
    if (same(b, k, "prefers-color-scheme")) return same(w, vn, "light");
    if (same(b, k, "orientation")) return same(w, vn, "landscape");
    if (same(b, k, "hover") || same(b, k, "any-hover")) return same(w, vn, "hover");
    if (same(b, k, "pointer") || same(b, k, "any-pointer")) return same(w, vn, "fine");
    if (begins(b, k, "prefers-")) return same(w, vn, "no-preference");
    if (same(b, k, "forced-colors") || same(b, k, "inverted-colors")) return same(w, vn, "none");
    return false;
}

static bool query(const char *b, size_t n)                                    // Without the commas
{
    bool yes = true, turn = false, first = true;
    for (size_t i = 0; i < n; ) {
        if (space(b[i])) { i++; continue; }
        bool v;
        if (b[i] == '(') {
            const size_t a = i++;
            int deep = 1;
            for (; i < n && deep; i++) if (b[i] == '(') deep++; else if (b[i] == ')') deep--;
            v = !deep && feature(b + a + 1, i - a - 2);
        } else {
            const size_t a = i;
            while (i < n && !space(b[i]) && b[i] != '(') i++;
            const char *w = b + a;
            const size_t k = i - a;
            if (same(w, k, "and") || same(w, k, "only")) continue;
            if (same(w, k, "not")) { if (!first) return false; turn = true; continue; }
            if (same(w, k, "or")) { if (yes) return !turn; yes = true; continue; }
            v = same(w, k, "screen") || same(w, k, "all");
        }
        first = false;
        if (!v) yes = false;
    }
    return yes != turn;
}

bool px_css_media(const char *b, size_t n)
{
    trim(&b, &n);
    if (!n) return true;
    for (size_t i = 0, a = 0; i <= n; i++) if (i == n || b[i] == ',') { if (query(b + a, i - a)) return true; a = i + 1; }
    return false;
}

// ---- Selectors ----

static bool page_word(const char *b, size_t n) { return same(b, n, "html") || same(b, n, "body") || same(b, n, ":root") || same(b, n, "*"); }

static uint32_t key_of(const char *tag, size_t tag_n, char kind, const char *w, size_t n)          // tag, .name or #name
{
    uint32_t h = START;
    for (size_t i = 0; i < tag_n; i++) h = mix(h, low(tag[i]));
    if (kind) for (h = mix(h, kind); n; n--) h = mix(h, *w++);
    return (h ^ h >> 15) & ~7u;
}

static bool wanted(const char *b, size_t n)   // The tags that can have a colour
{
    static const char *const tags[] = { "html", "body", ":root", "a", "h1", "h2", "h3", "table", "tr", "td", "th", "main", "svg" };
    for (size_t i = 0; i < sizeof tags / sizeof *tags; i++) if (same(b, n, tags[i])) return true;
    return false;
}

static void selector_end(px_css_t *s)
{
    const char *b = s->b;
    size_t n = s->n, t = 0, w, e;
    const bool good = !s->odd && !s->full && !s->paren;
    s->n = 0; s->odd = s->full = false; s->paren = 0;
    trim(&b, &n);
    if (!good || !n || s->keys >= KEYS) return;
    size_t at = 0;
    for (size_t i = 0; i < n; i++) if (space(b[i]) || b[i] == '>') {           // Before the last part : only words for the whole page
        if (i > at && !page_word(b + at, i - at)) return;
        at = i + 1;
    }
    b += at; n -= at;
    while (t < n && word(b[t])) t++;
    if (!t && n && *b == '*') { b++; n--; if (!n) { s->root = !at; return; } }
    size_t tag_n = t;
    if (begins(b + t, n - t, ":root") && (!t || same(b, t, "html"))) {
        b += t; n -= t; t = tag_n = 5;
    }
    const bool page = page_word(b, tag_n);
    if (t < n && (page || !tag_n)) {                                           // html[data-theme=light], :root:not(.dark) : the usual look of the page
        const bool dark = has(b + t, n - t, "dark");
        if ((b[t] == '[' && b[n - 1] == ']' && !dark && has(b + t, n - t, "light")) || (begins(b + t, n - t, ":not(") && b[n - 1] == ')' && dark)) {
            if (!tag_n) { b = ":root"; tag_n = 5; }
            t = n = tag_n;
        }
    }
    if (t == n) {
        if (page_word(b, tag_n)) s->root = true;
        if (tag_n && wanted(b, tag_n)) s->key[s->keys++] = key_of(b, tag_n, 0, NULL, 0);
        return;
    }
    if (same(b + t, n - t, ":link") || same(b + t, n - t, ":any-link")) {
        if (!tag_n || same(b, tag_n, "a")) s->key[s->keys++] = key_of(b, tag_n, ':', NULL, 0);
        return;
    }
    if (b[t] != '.' && b[t] != '#') return;
    for (w = e = t + 1; e < n && word(b[e]); ) e++;
    if (e == w) return;
    if (e != n && !same(b + e, n - e, ":link") && !same(b + e, n - e, ":any-link")) return;           // More than one name, :hover, ::before
    s->key[s->keys++] = key_of(page && *b == ':' ? "html" : b, page && *b == ':' ? 4 : tag_n, b[t], b + w, e - w);
}

// ---- Values ----

static bool hsl(const char *b, size_t n, uint32_t *out)
{
    float v[4] = { 0, 0, 0, 1 };
    size_t i = 0;
    while (i < n && b[i] != '(') i++;
    i++;
    for (int k = 0; k < 4; k++) {
        while (i < n && (space(b[i]) || b[i] == ',' || b[i] == '/')) i++;
        if (i >= n || !number(b, n, &i, &v[k])) { if (k < 3) return false; break; }
        if (i < n && b[i] == '%') { v[k] /= 100; i++; } else if (k == 0) while (i < n && low(b[i]) >= 'a' && low(b[i]) <= 'z') i++;
    }
    float h = v[0] - 360.0f * (float)(int)(v[0] / 360.0f);
    if (h < 0) h += 360;
    const float l = v[2] < 0 ? 0 : v[2] > 1 ? 1 : v[2], s = v[1] < 0 ? 0 : v[1] > 1 ? 1 : v[1], a = s * (l < 0.5f ? l : 1 - l);
    uint32_t c = 0;
    for (int k = 0; k < 3; k++) {                                              // Red, green, blue : 0, 8, 4
        float q = (float)(k == 0 ? 0 : k == 1 ? 8 : 4) + h / 30;
        if (q >= 12) q -= 12;
        float m = q - 3 < 9 - q ? q - 3 : 9 - q;
        m = m < -1 ? -1 : m > 1 ? 1 : m;
        c = c << 8 | (uint32_t)((l - a * m) * 255 + 0.5f);
    }
    *out = (uint32_t)((v[3] < 0 ? 0 : v[3] > 1 ? 1 : v[3]) * 255) << 24 | c;
    return true;
}

static uint32_t mix_name(const char *b, size_t n) { uint32_t h = START; while (n--) h = mix(h, *b++); return h; }

static uint32_t one_colour(px_css_t *s, const char *b, size_t n, int deep)    // 0 : not a colour
{
    uint32_t c;
    trim(&b, &n);
    if (!n) return 0;
    if (begins(b, n, "var(") && b[n - 1] == ')') {
        b += 4; n -= 5;
        const char *comma = memchr(b, ',', n);
        size_t k = comma ? (size_t)(comma - b) : n;
        const uint32_t other = comma && deep < 3 ? one_colour(s, comma + 1, n - k - 1, deep + 1) : 0;
        trim(&b, &k);
        const uint32_t h = mix_name(b, k);
        for (uint32_t i = 0; i < s->refs; i++) if (s->ref[i].key == h && s->ref[i].value == other) return REF | i;
        if (s->refs >= REFS) return other;
        s->ref[s->refs].key = h; s->ref[s->refs].value = other;
        return REF | s->refs++;
    }
    if (begins(b, n, "light-dark(")) { const char *e = memchr(b, ',', n); return e && deep < 3 ? one_colour(s, b + 11, (size_t)(e - b) - 11, deep + 1) : 0; }
    if (same(b, n, "inherit") || same(b, n, "currentcolor")) return PX_SAME;
    if (same(b, n, "initial") || same(b, n, "unset") || same(b, n, "revert")) return PX_CLEAR;
    if (begins(b, n, "hsl")) { if (!hsl(b, n, &c)) return 0; }
    else if (!word(*b) && *b != '#') return 0;
    else if (begins(b, n, "rgb") ? !!memchr(b + 3, 'v', n - 3) : !!memchr(b, '(', n)) return 0;    // rgb(var(--x)), other functions
    else if (!px_svg_colour((const uint8_t *)b, (uint32_t)n, 0, &c)) return 0;
    return c >> 24 < 100 ? PX_CLEAR : c | PX_SOLID;
}

static uint32_t colour_in(px_css_t *s, const char *b, size_t n, bool all)     // all : can have more than the colour ("background")
{
    trim(&b, &n);
    if (!all) return one_colour(s, b, n, 0);
    bool picture = false;
    for (size_t i = 0; i < n; ) {
        while (i < n && (space(b[i]) || b[i] == ',')) i++;
        const size_t a = i;
        int deep = 0;
        for (; i < n && (deep || !(space(b[i]) || b[i] == ',')); i++) if (b[i] == '(') deep++; else if (b[i] == ')' && deep) deep--;
        const uint32_t c = one_colour(s, b + a, i - a, 0);
        if (c) return c;
        if (memchr(b + a, '(', i - a)) picture = true;
    }
    return picture ? 0 : PX_CLEAR;
}

static void rule_set(px_css_t *s, uint32_t key, int what, bool important, uint32_t value)
{
    const uint32_t k = key | (uint32_t)what;
    for (uint32_t i = 0; i < s->rules; i++) if ((s->rule[i].key & ~4u) == k) {
        if (important || !(s->rule[i].key & 4)) { s->rule[i].value = value; if (important) s->rule[i].key |= 4; }
        return;
    }
    if (s->rules >= RULES) return;
    s->rule[s->rules].key = k | (important ? 4u : 0); s->rule[s->rules++].value = value;
}

static void value_end(px_css_t *s)
{
    const char *b = s->b;
    size_t n = s->n;
    const bool full = s->full;
    s->n = 0; s->full = false; s->paren = 0; s->mode = M_NAME;
    const size_t k = s->name_n;
    s->name_n = 0;
    if (full || !k) return;
    bool important = false;
    trim(&b, &n);
    for (size_t i = n; i-- > 0; ) if (b[i] == '!') { important = true; n = i; break; }
    if (k > 2 && s->name[0] == '-' && s->name[1] == '-') {
        if (!s->root) return;
        const uint32_t v = one_colour(s, b, n, 0);
        if (!v) return;
        for (uint32_t i = 0; i < s->vars; i++) if (s->var[i].key == s->name_hash) { s->var[i].value = v; return; }
        if (s->vars < VARS) { s->var[s->vars].key = s->name_hash; s->var[s->vars++].value = v; }
        return;
    }
    if (k >= sizeof s->name) return;
    const bool all = same(s->name, k, "background");
    const int what = all || same(s->name, k, "background-color") ? PX_BACK : same(s->name, k, "color") ? PX_TEXT : same(s->name, k, "fill") ? PX_FILL : same(s->name, k, "stroke") ? PX_STROKE : -1;
    if (what < 0) return;
    const uint32_t v = colour_in(s, b, n, all);
    if (v) for (uint32_t i = 0; i < s->keys; i++) rule_set(s, s->key[i], what, important, v);
}

// ---- The stream ----

static void begin_skip(px_css_t *s, uint32_t back) { s->back = (uint8_t)back; s->depth = 1; s->mode = M_SKIP; }

static void block_open(px_css_t *s)          // {  after a selector or an @ word
{
    const char *b = s->b;
    size_t n = s->n;
    trim(&b, &n);
    if (!n || *b != '@') {
        selector_end(s);
        if (!s->keys && !s->root) begin_skip(s, M_SELECTOR); else { s->mode = M_NAME; s->name_n = 0; }
        s->n = 0;
        return;
    }
    const bool good = !s->full && ((begins(b, n, "@media") && px_css_media(b + 6, n - 6)) || (begins(b, n, "@supports") && !has(b, n, "not")) || begins(b, n, "@layer"));
    s->n = 0; s->odd = s->full = false; s->paren = 0; s->keys = 0; s->root = false;
    if (good) s->nest++; else begin_skip(s, M_SELECTOR);
}

static void add(px_css_t *s, char c, uint32_t max)
{
    if (space(c)) { if (!s->n || s->b[s->n - 1] == ' ') return; c = ' '; }
    if (s->n < max) s->b[s->n++] = c; else s->full = true;
}

static void letter(px_css_t *s, char c, bool text)                            // text : in quotes, or after a backslash
{
    switch (s->mode) {
    case M_SKIP:
        if (text) break;
        if (c == '{') s->depth++;
        else if (c == '}' && !--s->depth) { s->mode = s->back; s->n = s->name_n = 0; if (s->mode == M_SELECTOR) { s->keys = 0; s->root = false; } }
        break;
    case M_SELECTOR:
        if (!text) {
            if (c == '{') { block_open(s); break; }
            if (c == '}') { if (s->nest) s->nest--; s->n = s->keys = 0; s->root = s->odd = s->full = false; s->paren = 0; break; }
            if (c == ';') { s->n = s->keys = 0; s->root = s->odd = s->full = false; s->paren = 0; break; }
            if (c == '(') s->paren++;
            else if (c == ')') { if (s->paren) s->paren--; else s->odd = true; }
            else if ((c == '+' || c == '~') && !s->paren) s->odd = true;
            else if (c == ',' && !s->paren && !(s->n && s->b[0] == '@')) { selector_end(s); break; }
        } else if (!s->n || s->b[0] != '@') { if (!word(c)) s->odd = true; }
        add(s, c, PRELUDE);
        if (s->n == 4 && !memcmp(s->b, "<!--", 4)) s->n = 0;
        else if (s->n == 3 && !memcmp(s->b, "-->", 3)) s->n = 0;
        break;
    case M_NAME:
        if (c == '}' && !text) { s->mode = M_SELECTOR; s->n = s->keys = 0; s->root = false; break; }
        if (c == '{' && !text) { begin_skip(s, M_NAME); break; }              // A rule in a rule
        if (c == ';') { s->name_n = 0; break; }
        if (c == ':' && !text) { while (s->name_n && s->name_n < sizeof s->name && space(s->name[s->name_n - 1])) s->name_n--; s->mode = M_VALUE; s->n = 0; s->paren = 0; s->full = false; break; }
        if (!s->name_n) { if (space(c)) break; s->name_hash = START; }
        if (!space(c)) s->name_hash = mix(s->name_hash, c);
        if (s->name_n < sizeof s->name) s->name[s->name_n] = s->name[0] == '-' && s->name_n ? c : low(c);
        if (s->name_n < 1000) s->name_n++;
        break;
    case M_VALUE:
        if (!text) {
            if (c == '{') { begin_skip(s, M_NAME); break; }                   // It was "a:hover {"
            if (c == '}') { value_end(s); letter(s, c, false); break; }
            if (c == ';' && !s->paren) { value_end(s); break; }
            if (c == '(') s->paren++; else if (c == ')' && s->paren) s->paren--;
        }
        add(s, c, VALUE);
        break;
    }
}

void px_css_data(px_css_t *s, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        const char c = (char)b[i];
        if (s->slash >= 2) {                                                   // A comment
            if (c == '*') s->slash = 3;
            else if (c == '/' && s->slash == 3) s->slash = 0;
            else s->slash = 2;
            continue;
        }
        if (s->escape) { s->escape = false; letter(s, c, true); continue; }
        if (s->quote) {
            if (c == '\\') s->escape = true;
            else if (c == (char)s->quote || c == '\n') s->quote = 0;
            else letter(s, c, true);
            continue;
        }
        if (s->slash) {
            s->slash = 0;
            if (c == '*' && !(s->mode == M_VALUE && s->paren)) { s->slash = 2; continue; }
            letter(s, '/', false);
        }
        if (c == '/') s->slash = 1;
        else if (c == '\\') s->escape = true;
        else if (c == '"' || c == '\'') s->quote = (uint8_t)c;
        else letter(s, c, false);
    }
}

px_css_t *px_css_open(void)
{
    px_css_t *s = px_malloc(sizeof *s);
    if (s) memset(&s->rules, 0, sizeof *s - offsetof(px_css_t, rules));
    return s;
}

void px_css_break(px_css_t *s)
{
    if (s->mode == M_VALUE && s->slash < 2 && !s->quote) value_end(s);
    memset(&s->key, 0, sizeof *s - offsetof(px_css_t, key));
}

void px_css_close(px_css_t *s) { px_free(s); }

px_sheet_t *px_css_end(px_css_t *s)
{
    px_css_break(s);
    px_sheet_t *t = NULL;
    if (s->rules || s->vars) t = px_malloc(sizeof *t + (s->rules + s->vars + s->refs) * sizeof(pair_t));
    if (t) {
        for (uint32_t gap = s->rules / 2; gap; gap /= 2) for (uint32_t i = gap; i < s->rules; i++) {
            const pair_t p = s->rule[i];
            uint32_t k = i;
            for (; k >= gap && s->rule[k - gap].key > p.key; k -= gap) s->rule[k] = s->rule[k - gap];
            s->rule[k] = p;
        }
        t->rules = (uint16_t)s->rules; t->vars = (uint16_t)s->vars; t->refs = (uint16_t)s->refs; t->spare = 0;
        memcpy(t->p, s->rule, s->rules * sizeof(pair_t));
        memcpy(t->p + s->rules, s->var, s->vars * sizeof(pair_t));
        memcpy(t->p + s->rules + s->vars, s->ref, s->refs * sizeof(pair_t));
    }
    px_free(s);
    return t;
}

void px_sheet_free(px_sheet_t *t) { px_free(t); }
uint32_t px_sheet_size(const px_sheet_t *t) { return t ? (uint32_t)(sizeof *t + (t->rules + t->vars + t->refs) * sizeof(pair_t)) : 0; }

// ---- Questions ----

static uint32_t real(const px_look_t *l, const px_sheet_t *t, uint32_t v)     // The colour behind a name
{
    for (int hop = 0; hop < 8; hop++) {
        if (!v || v >> 24 != REF >> 24) return v;
        const pair_t *r = &t->p[t->rules + t->vars + (v & 0xFFFFu)];
        const px_sheet_t *from = t;
        uint32_t found = 0;
        for (int i = l->n; i-- > 0 && !found; ) {
            const px_sheet_t *q = l->sheet[i];
            if (q) for (uint32_t k = 0; k < q->vars; k++) if (q->p[q->rules + k].key == r->key) { found = q->p[q->rules + k].value; from = q; break; }
        }
        v = found ? found : r->value;
        if (found) t = from;
    }
    return 0;
}

typedef struct { const px_look_t *l; int what; bool important; uint32_t v; } ask_t;
static void ask(ask_t *a, uint32_t key)       // The later questions are the more exact ones
{
    key |= (uint32_t)a->what;
    for (int i = 0; i < a->l->n; i++) {
        const px_sheet_t *t = a->l->sheet[i];
        if (!t) continue;
        for (uint32_t k = 0; k < 2; k++) {
            const uint32_t want = key | (k ? 4u : 0);
            uint32_t x = 0, y = t->rules;
            while (x < y) { const uint32_t m = (x + y) / 2; if (t->p[m].key < want) x = m + 1; else y = m; }
            if (x >= t->rules || t->p[x].key != want || (a->important && !k)) continue;
            const uint32_t v = real(a->l, t, t->p[x].value);
            if (v) { a->v = v; if (k) a->important = true; }
        }
    }
}

uint32_t px_look(const px_look_t *l, const px_who_t *w, int what)
{
    ask_t a = { l, what, false, 0 };
    if (!l->n) return 0;
    const size_t tn = strlen(w->tag);
    if (tn) ask(&a, key_of(w->tag, tn, 0, NULL, 0));
    if (!strcmp(w->tag, "html")) ask(&a, key_of(":root", 5, 0, NULL, 0));
    if (!strcmp(w->tag, "a")) { ask(&a, key_of("", 0, ':', NULL, 0)); ask(&a, key_of("a", 1, ':', NULL, 0)); }
    for (int tag = 0; tag < (tn ? 2 : 1); tag++) for (const char *c = w->names; *c; ) {
        while (space(*c)) c++;
        const char *e = c;
        while (*e && !space(*e)) e++;
        if (e > c) ask(&a, key_of(w->tag, tag ? tn : 0, '.', c, (size_t)(e - c)));
        c = e;
    }
    if (*w->id) for (int tag = 0; tag < (tn ? 2 : 1); tag++) ask(&a, key_of(w->tag, tag ? tn : 0, '#', w->id, strlen(w->id)));
    return a.v;
}

static uint32_t bright(uint32_t c)            // 0 to 10000
{
    const uint32_t r = c >> 16 & 255, g = c >> 8 & 255, b = c & 255;
    return (2126u * r * r + 7152u * g * g + 722u * b * b) / 65025u;
}
uint32_t px_contrast(uint32_t a, uint32_t b)
{
    const uint32_t x = bright(a) + 500u, y = bright(b) + 500u;
    return x > y ? x * 100u / y : y * 100u / x;
}

void px_colours(const px_look_t *l, const px_who_t *html, const px_who_t *body, uint32_t wrap_back, uint32_t wrap_text, px_colours_t *c)
{
    const px_who_t a = { "a", "", "" };
    uint32_t back = px_look(l, body, PX_BACK), text = px_look(l, body, PX_TEXT), link = px_look(l, &a, PX_TEXT);
    if (back < PX_SOLID) back = px_look(l, html, PX_BACK);
    if (text < PX_SOLID) text = px_look(l, html, PX_TEXT);
    if (wrap_back >= PX_SOLID) back = wrap_back;
    if (wrap_text >= PX_SOLID) text = wrap_text;
    if (back < PX_SOLID) back = 0xFFFFFFFFu;
    if (text < PX_SOLID) text = PX_SOLID;
    if (px_contrast(back, text) < 400) text = px_contrast(back, PX_SOLID) > px_contrast(back, 0xFFFFFFFFu) ? PX_SOLID : 0xFFFFFFFFu;
    if (link == PX_SAME) link = text;
    c->linked = link >= PX_SOLID && px_contrast(back, link) >= 300;
    c->page = bright(back) < 9000 || bright(text) > 1500;
    if (!c->linked) link = px_contrast(back, 0xFF0000EEu) >= 300 ? 0xFF0000EEu : px_contrast(back, 0xFF99CCFFu) >= 300 ? 0xFF99CCFFu : text;
    c->back = back; c->text = text; c->link = link;
}
