/* PicoMEM secure page helper : SVG pictures, see proxy_svg.h
   Each shape becomes lines (edges), then the part of each point that they cover is added up line by line. */
#include "proxy_svg.h"
#ifdef __GNUC__
#pragma GCC optimize("Os")                  // O3 makes it twice as large
#endif
#include <math.h>
#include <string.h>

#define EDGES_FIRST 2048u
#define EDGES_MAX   16384u
#define IDS_MAX     4096u
#define DEEP        28
#define FRAMES      8
#define STEP_WORK   600000u              // About clock cycles, with slow memory
#define TOTAL_STEPS 4000u
#define FAR         1.0e7f
#define CSS_MAX     24000u               // Read again for each tag
#define NONE        0xFFFFu
#define NO_PAINT    0u                   // Colours : alpha in the high byte
#define SUB         32.0f                // Positions of the edges : 1/32 point

typedef struct { float a, b, c, d, e, f; } mat_t;
typedef struct {
    mat_t    m;
    uint32_t fill, stroke, colour, clip; // clip : place of its clipPath in the file, 0 : none
    float    width, miter, opacity, fill_op, stroke_op;
    bool     evenodd, clip_evenodd, hide, unseen;
    uint8_t  join, cap;                  // 0 miter / butt, 1 round, 2 bevel / square
} state_t;
typedef struct { uint32_t name, name_n, val, val_n; } attr_t;
typedef struct { uint32_t back; int16_t deep, first; bool clip, started; float w, h; } frame_t;       // A part of the file that is drawn from another place
typedef struct { float x, y; } pt_t;

enum { M_CLEAR, M_INDEX, M_TAG, M_PATH, M_FILL };
enum { T_NONE, T_OPEN, T_CLOSE };

struct px_svg {
    const uint8_t *b; uint32_t n, at;
    uint32_t w, h, work, steps;
    uint8_t *rgba, *mask;
    int16_t *edge; uint16_t *next, *head; uint32_t edges, cap;
    float   *acc;
    struct { uint32_t hash, at; } *ids; uint32_t id_n, id_cap;
    uint32_t css[4], css_n[4], css_count, css_all;
    uint8_t  mode;
    bool     drawn, stroking, too_many, mask_on;
    uint32_t mask_key;
    // The tag
    uint32_t tag, name, name_n, attrs;
    bool     self;
    attr_t   attr[40];
    // The groups
    state_t  st[DEEP + 2];
    int      deep, skip;
    frame_t  fr[FRAMES]; int frames;
    int      clip_level;                 // Group whose clip path is being drawn
    // The path
    uint32_t p, p_end;
    char     cmd, last;
    float    x, y, sx, sy, cx, cy;       // Now, start, last control point. In the units of the file
    pt_t     p0, prev, dir0, dir;        // In points of the picture. dir : direction of the last line
    bool     open, moved, closed;
    float    half;                       // Half of the width of a line
    uint32_t arc_n;
    // The fill
    int      y0, y1, row; uint16_t active; uint32_t paint; bool odd;
    struct { uint32_t hash, paint; } seen[8]; uint32_t seen_at;
};

// ---- Text ----

static bool space(uint8_t c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t'; }
static uint8_t low(uint8_t c) { return c >= 'A' && c <= 'Z' ? (uint8_t)(c + 32) : c; }
static bool digit(uint8_t c) { return c >= '0' && c <= '9'; }
static bool same(const uint8_t *b, uint32_t n, const char *w) { return strlen(w) == n && !memcmp(b, w, n); }
static bool begins(const uint8_t *b, uint32_t n, const char *w) { const size_t k = strlen(w); return n >= k && !memcmp(b, w, k); }
static uint32_t hash(const uint8_t *b, uint32_t n) { uint32_t h = 2166136261u; while (n--) h = (h ^ *b++) * 16777619u; return h; }
static float limit(float v) { if (!(v > -FAR)) return -FAR; return v < FAR ? v : FAR; }

static bool number(const uint8_t *b, uint32_t *at, uint32_t end, float *out)
{
    uint32_t i = *at, m = 0, digits = 0;
    int e = 0;
    bool minus = false;
    while (i < end && (space(b[i]) || b[i] == ',')) i++;
    if (i < end && (b[i] == '-' || b[i] == '+')) minus = b[i++] == '-';
    for (; i < end && digit(b[i]); i++, digits++) { if (m < 100000000u) m = m * 10 + (b[i] - '0'); else e++; }
    if (i < end && b[i] == '.') for (i++; i < end && digit(b[i]); i++, digits++) if (m < 100000000u) { m = m * 10 + (b[i] - '0'); e--; }
    if (!digits) return false;
    if (i + 1 < end && (b[i] == 'e' || b[i] == 'E') && (digit(b[i + 1]) || (i + 2 < end && (b[i + 1] == '-' || b[i + 1] == '+') && digit(b[i + 2])))) {
        int x = 0;
        bool neg = false;
        i++;
        if (!digit(b[i])) neg = b[i++] == '-';
        for (; i < end && digit(b[i]); i++) if (x < 1000) x = x * 10 + (b[i] - '0');
        e += neg ? -x : x;
    }
    float v = (float)m;
    if (e < -45) v = 0;
    for (; e < 0 && v != 0; e++) v *= 0.1f;
    for (; e > 0 && v < FAR; e--) v *= 10.0f;
    *out = limit(minus ? -v : v);
    *at = i;
    return true;
}

static float sine(float deg)                 // Up to 5 digits, no need for the library
{
    deg = limit(deg);
    deg -= 360.0f * (float)(int)(deg / 360.0f);
    if (deg > 180) deg -= 360; else if (deg < -180) deg += 360;
    if (deg > 90) deg = 180 - deg; else if (deg < -90) deg = -180 - deg;
    const float x = deg * 0.017453293f, q = x * x;
    return x * (1 - q / 6 * (1 - q / 20 * (1 - q / 42 * (1 - q / 72))));
}
static float cosine(float deg) { return sine(deg + 90); }

static mat_t mul(const mat_t *m, const mat_t *k)          // First k, then m
{
    const mat_t r = { limit(m->a * k->a + m->c * k->b), limit(m->b * k->a + m->d * k->b), limit(m->a * k->c + m->c * k->d), limit(m->b * k->c + m->d * k->d),
                      limit(m->a * k->e + m->c * k->f + m->e), limit(m->b * k->e + m->d * k->f + m->f) };
    return r;
}

static void transform(mat_t *m, const uint8_t *b, uint32_t n)
{
    uint32_t i = 0;
    while (i < n) {
        while (i < n && !(low(b[i]) >= 'a' && low(b[i]) <= 'z')) i++;
        const uint32_t s = i;
        while (i < n && b[i] != '(') i++;
        uint32_t k = i;
        while (k > s && space(b[k - 1])) k--;
        const uint8_t *w = b + s;
        const uint32_t wn = k - s;
        if (i >= n) return;
        i++;
        float v[6] = { 0 };
        int c = 0;
        while (c < 6 && number(b, &i, n, &v[c])) { c++; while (i < n && low(b[i]) >= 'a' && low(b[i]) <= 'z') i++; }
        while (i < n && b[i] != ')') i++;
        mat_t t = { 1, 0, 0, 1, 0, 0 };
        if (same(w, wn, "matrix") && c == 6) t = (mat_t){ v[0], v[1], v[2], v[3], v[4], v[5] };
        else if (same(w, wn, "translate")) { t.e = v[0]; t.f = v[1]; }
        else if (same(w, wn, "scale")) { t.a = v[0]; t.d = c > 1 ? v[1] : v[0]; }
        else if (same(w, wn, "rotate")) {
            const float cs = cosine(v[0]), sn = sine(v[0]);
            t = (mat_t){ cs, sn, -sn, cs, v[1] - cs * v[1] + sn * v[2], v[2] - sn * v[1] - cs * v[2] };
        } else if (same(w, wn, "skewX")) { const float cs = cosine(v[0]); t.c = cs != 0 ? sine(v[0]) / cs : 0; }
        else if (same(w, wn, "skewY")) { const float cs = cosine(v[0]); t.b = cs != 0 ? sine(v[0]) / cs : 0; }
        *m = mul(m, &t);
    }
}

// Length in points. False : none, or a part of something (%)
static bool length(const uint8_t *b, uint32_t n, float *out)
{
    static const struct { char u[3]; float k; } units[] = { { "px", 1 }, { "pt", 1.3333f }, { "mm", 3.7795f }, { "cm", 37.795f }, { "in", 96 }, { "pc", 16 }, { "em", 16 }, { "ex", 8 } };
    uint32_t i = 0;
    if (!number(b, &i, n, out)) return false;
    if (i < n && b[i] == '%') return false;
    if (i + 2 <= n) for (size_t k = 0; k < sizeof units / sizeof *units; k++) if (!memcmp(b + i, units[k].u, 2)) *out *= units[k].k;
    return true;
}

// ---- Tags ----

static uint32_t skip_to(const uint8_t *b, uint32_t at, uint32_t n, const char *w)
{
    const uint32_t k = (uint32_t)strlen(w);
    for (; at + k <= n; at++) if (b[at] == (uint8_t)w[0] && !memcmp(b + at, w, k)) return at + k;
    return n;
}

// The next tag from at. Fills s->name and s->attr, the result is T_OPEN or T_CLOSE, T_NONE : end of the file
static int next_tag(px_svg_t *s)
{
    const uint8_t *b = s->b;
    const uint32_t n = s->n, from = s->at;
    uint32_t i = s->at;
    for (;;) {
        while (i < n && b[i] != '<') i++;
        if (i + 2 >= n) { s->at = n; return T_NONE; }
        if (b[i + 1] == '?') { i = skip_to(b, i, n, "?>"); continue; }
        if (b[i + 1] == '!') {
            if (begins(b + i, n - i, "<!--")) i = skip_to(b, i + 4, n, "-->");
            else if (begins(b + i, n - i, "<![CDATA[")) i = skip_to(b, i, n, "]]>");
            else { while (i < n && b[i] != '>' && b[i] != '[') i++; if (i < n && b[i] == '[') i = skip_to(b, i, n, "]"); while (i < n && b[i] != '>') i++; }
            continue;
        }
        break;
    }
    const bool close = b[i + 1] == '/';
    s->tag = i;
    i += close ? 2 : 1;
    s->name = i;
    while (i < n && !space(b[i]) && b[i] != '>' && b[i] != '/') { if (b[i] == ':') s->name = i + 1; i++; }
    s->name_n = i - s->name;
    s->attrs = 0; s->self = false;
    while (i < n && b[i] != '>') {
        if (b[i] == '/') { s->self = true; i++; continue; }
        if (space(b[i])) { i++; continue; }
        s->self = false;
        attr_t a = { i, 0, 0, 0 };
        while (i < n && b[i] != '=' && b[i] != '>' && b[i] != '/' && !space(b[i])) i++;
        a.name_n = i - a.name;
        while (i < n && space(b[i])) i++;
        if (i < n && b[i] == '=') {
            i++;
            while (i < n && space(b[i])) i++;
            if (i < n && (b[i] == '"' || b[i] == '\'')) {
                const uint8_t *e = memchr(b + i + 1, b[i], n - i - 1);
                a.val = i + 1; a.val_n = e ? (uint32_t)(e - b) - a.val : n - a.val;
                i = e ? a.val + a.val_n + 1 : n;
            }
        } else if (i == a.name) i++;                      // Never stay at the same place
        if (a.val && s->attrs < sizeof s->attr / sizeof *s->attr) s->attr[s->attrs++] = a;
    }
    s->at = i < n ? i + 1 : n;
    s->work += 500 + 30 * (s->at - from);
    return close ? T_CLOSE : T_OPEN;
}

static bool is(const px_svg_t *s, const char *w) { return same(s->b + s->name, s->name_n, w); }
static bool get(const px_svg_t *s, const char *w, const uint8_t **v, uint32_t *n)
{
    for (uint32_t i = 0; i < s->attrs; i++) if (same(s->b + s->attr[i].name, s->attr[i].name_n, w)) {
        const uint8_t *q = s->b + s->attr[i].val;
        uint32_t k = s->attr[i].val_n;
        while (k && space(*q)) { q++; k--; }
        while (k && space(q[k - 1])) k--;
        *v = q; *n = k;
        return true;
    }
    return false;
}
static float get_length(const px_svg_t *s, const char *w, float other)
{
    const uint8_t *v; uint32_t n;
    float f;
    return get(s, w, &v, &n) && length(v, n, &f) ? f : other;
}
static float get_part(const px_svg_t *s, const char *w, float of)            // Can be in % of the picture
{
    const uint8_t *v; uint32_t n, i = 0;
    float f;
    if (!get(s, w, &v, &n) || !number(v, &i, n, &f)) return 0;
    if (i < n && v[i] == '%') return f * of / 100;
    length(v, n, &f);
    return f;
}

// Fits the viewBox in w x h
static bool view(const px_svg_t *s, float w, float h, mat_t *m)
{
    const uint8_t *v; uint32_t n, i = 0;
    float x[4];
    if (!get(s, "viewBox", &v, &n)) return false;
    for (int k = 0; k < 4; k++) if (!number(v, &i, n, &x[k])) return false;
    if (!(x[2] > 0) || !(x[3] > 0)) return false;
    float kx = w / x[2], ky = h / x[3];
    if (!get(s, "preserveAspectRatio", &v, &n) || !begins(v, n, "none")) kx = ky = kx < ky ? kx : ky;
    *m = (mat_t){ kx, 0, 0, ky, limit((w - x[2] * kx) / 2 - x[0] * kx), limit((h - x[3] * ky) / 2 - x[1] * ky) };
    return true;
}

bool px_svg_size(const uint8_t *b, uint32_t n, float *w, float *h, bool *more)
{
    uint32_t i = 0;
    *more = n < 24576;                                       // After that much text there is no hope
    for (;;) {
        while (i < n && b[i] != '<') i++;
        if (i + 10 >= n) return false;
        if (b[i + 1] == '?') i = skip_to(b, i, n, "?>");
        else if (begins(b + i, n - i, "<!--")) i = skip_to(b, i + 4, n, "-->");
        else if (b[i + 1] == '!') { while (i < n && b[i] != '>' && b[i] != '[') i++; if (i < n && b[i] == '[') i = skip_to(b, i, n, "]"); while (i < n && b[i] != '>') i++; }
        else break;
    }
    uint32_t k = i + 1;
    while (k < n && !space(b[k]) && b[k] != '>') { if (b[k] == ':') i = k; k++; }
    if (k < n && !(k - i == 4 && !memcmp(b + i + 1, "svg", 3))) { *more = false; return false; }
    float v[4] = { 0 }, dw = 0, dh = 0;
    bool box = false, end = false;
    while (k < n) {
        while (k < n && (space(b[k]) || b[k] == '/')) k++;
        if (k < n && b[k] == '>') { end = true; break; }
        const uint32_t a = k;
        while (k < n && b[k] != '=' && b[k] != '>' && !space(b[k])) k++;
        const uint32_t an = k - a;
        while (k < n && b[k] != '"' && b[k] != '\'' && b[k] != '>') k++;
        if (k >= n || b[k] == '>') continue;
        const uint32_t q = k + 1;
        for (k++; k < n && b[k] != b[q - 1]; k++) ;
        if (k >= n) break;
        if (same(b + a, an, "width")) { if (!length(b + q, k - q, &dw)) dw = 0; }
        else if (same(b + a, an, "height")) { if (!length(b + q, k - q, &dh)) dh = 0; }
        else if (same(b + a, an, "viewBox")) { uint32_t p = q; int c = 0; while (c < 4 && number(b, &p, k, &v[c])) c++; box = c == 4 && v[2] > 0 && v[3] > 0; }
        k++;
    }
    if (!end) return false;
    *more = false;
    if (!(dw > 0) && !(dh > 0)) {
        if (box) { dw = v[2]; dh = v[3]; if (dw > 300) { dh *= 300 / dw; dw = 300; } } else { dw = 300; dh = 150; }
    } else if (!(dw > 0)) dw = box ? dh * v[2] / v[3] : dh;
    else if (!(dh > 0)) dh = box ? dw * v[3] / v[2] : dw;
    *w = dw < 1 ? 1 : dw; *h = dh < 1 ? 1 : dh;
    return true;
}

// ---- Colours ----

static const char names[] = "aliceblue f0f8ff antiquewhite faebd7 aqua 00ffff aquamarine 7fffd4 azure f0ffff beige f5f5dc bisque ffe4c4 black 000000 blanchedalmond ffebcd blue 0000ff blueviolet 8a2be2 "
    "brown a52a2a burlywood deb887 cadetblue 5f9ea0 chartreuse 7fff00 chocolate d2691e coral ff7f50 cornflowerblue 6495ed cornsilk fff8dc crimson dc143c cyan 00ffff darkblue 00008b darkcyan 008b8b "
    "darkgoldenrod b8860b darkgray a9a9a9 darkgrey a9a9a9 darkgreen 006400 darkkhaki bdb76b darkmagenta 8b008b darkolivegreen 556b2f darkorange ff8c00 darkorchid 9932cc darkred 8b0000 darksalmon e9967a "
    "darkseagreen 8fbc8f darkslateblue 483d8b darkslategray 2f4f4f darkslategrey 2f4f4f darkturquoise 00ced1 darkviolet 9400d3 deeppink ff1493 deepskyblue 00bfff dimgray 696969 dimgrey 696969 "
    "dodgerblue 1e90ff firebrick b22222 floralwhite fffaf0 forestgreen 228b22 fuchsia ff00ff gainsboro dcdcdc ghostwhite f8f8ff gold ffd700 goldenrod daa520 gray 808080 grey 808080 green 008000 "
    "greenyellow adff2f honeydew f0fff0 hotpink ff69b4 indianred cd5c5c indigo 4b0082 ivory fffff0 khaki f0e68c lavender e6e6fa lavenderblush fff0f5 lawngreen 7cfc00 lemonchiffon fffacd lightblue add8e6 "
    "lightcoral f08080 lightcyan e0ffff lightgoldenrodyellow fafad2 lightgray d3d3d3 lightgrey d3d3d3 lightgreen 90ee90 lightpink ffb6c1 lightsalmon ffa07a lightseagreen 20b2aa lightskyblue 87cefa "
    "lightslategray 778899 lightslategrey 778899 lightsteelblue b0c4de lightyellow ffffe0 lime 00ff00 limegreen 32cd32 linen faf0e6 magenta ff00ff maroon 800000 mediumaquamarine 66cdaa mediumblue 0000cd "
    "mediumorchid ba55d3 mediumpurple 9370db mediumseagreen 3cb371 mediumslateblue 7b68ee mediumspringgreen 00fa9a mediumturquoise 48d1cc mediumvioletred c71585 midnightblue 191970 mintcream f5fffa "
    "mistyrose ffe4e1 moccasin ffe4b5 navajowhite ffdead navy 000080 oldlace fdf5e6 olive 808000 olivedrab 6b8e23 orange ffa500 orangered ff4500 orchid da70d6 palegoldenrod eee8aa palegreen 98fb98 "
    "paleturquoise afeeee palevioletred db7093 papayawhip ffefd5 peachpuff ffdab9 peru cd853f pink ffc0cb plum dda0dd powderblue b0e0e6 purple 800080 rebeccapurple 663399 red ff0000 rosybrown bc8f8f "
    "royalblue 4169e1 saddlebrown 8b4513 salmon fa8072 sandybrown f4a460 seagreen 2e8b57 seashell fff5ee sienna a0522d silver c0c0c0 skyblue 87ceeb slateblue 6a5acd slategray 708090 slategrey 708090 "
    "snow fffafa springgreen 00ff7f steelblue 4682b4 tan d2b48c teal 008080 thistle d8bfd8 tomato ff6347 turquoise 40e0d0 violet ee82ee wheat f5deb3 white ffffff whitesmoke f5f5f5 yellow ffff00 yellowgreen 9acd32 ";

static uint32_t hex(uint8_t c) { c = low(c); return digit(c) ? (uint32_t)(c - '0') : c >= 'a' && c <= 'f' ? c - 'a' + 10u : 0; }

static bool colour(const uint8_t *b, uint32_t n, uint32_t now, uint32_t *out)      // now : currentColor
{
    if (n && b[0] == '#') {
        uint32_t v = 0, k = 1;
        while (k < n && k < 9 && (digit(b[k]) || (low(b[k]) >= 'a' && low(b[k]) <= 'f'))) v = v << 4 | hex(b[k++]);
        if (k == 7) *out = 0xFF000000u | v;
        else if (k == 9) *out = (v & 255) << 24 | v >> 8;
        else if (k == 4) *out = 0xFF000000u | (v >> 8 & 15) * 0x110000u | (v >> 4 & 15) * 0x1100u | (v & 15) * 0x11u;
        else if (k == 5) *out = (v & 15) * 0x11000000u | (v >> 12 & 15) * 0x110000u | (v >> 8 & 15) * 0x1100u | (v >> 4 & 15) * 0x11u;
        else return false;
        return true;
    }
    if (begins(b, n, "rgb")) {
        uint32_t i = 3, v = 0;
        float a = 1;
        while (i < n && b[i] != '(') i++;
        i++;
        for (int k = 0; k < 3; k++) {
            float f;
            if (i >= n || !number(b, &i, n, &f)) return false;
            if (i < n && b[i] == '%') { f *= 2.55f; i++; }
            v = v << 8 | (uint32_t)(f < 0 ? 0 : f > 255 ? 255 : f + 0.5f);
        }
        while (i < n && (space(b[i]) || b[i] == '/')) i++;
        if (number(b, &i, n, &a) && i < n && b[i] == '%') a /= 100;
        *out = (uint32_t)((a < 0 ? 0 : a > 1 ? 1 : a) * 255 + 0.5f) << 24 | v;
        return true;
    }
    char w[28];
    if (!n || n > 24) return false;
    w[0] = ' ';
    for (uint32_t i = 0; i < n; i++) w[i + 1] = (char)low(b[i]);
    w[n + 1] = 0;
    if (!strcmp(w + 1, "none") || !strcmp(w + 1, "transparent")) { *out = NO_PAINT; return true; }
    if (!strcmp(w + 1, "currentcolor")) { *out = now; return true; }
    w[n + 1] = ' '; w[n + 2] = 0;
    const char *f = strncmp(names, w + 1, n + 1) ? strstr(names, w) : names - 1;
    if (!f) return false;
    uint32_t v = 0;
    for (int i = 0; i < 6; i++) v = v << 4 | hex((uint8_t)f[n + 2 + (uint32_t)i]);
    *out = 0xFF000000u | v;
    return true;
}

bool px_svg_colour(const uint8_t *b, uint32_t n, uint32_t now, uint32_t *out) { return colour(b, n, now, out); }

static uint32_t find_id(px_svg_t *s, const uint8_t *b, uint32_t n)            // Place of the tag, 0 : not there
{
    const uint32_t h = hash(b, n);
    s->work += 10 * s->id_n;
    for (uint32_t i = 0; i < s->id_n; i++) if (s->ids[i].hash == h) return s->ids[i].at;
    return 0;
}

static bool inside_url(const uint8_t *b, uint32_t n, const uint8_t **id, uint32_t *id_n, uint32_t *after)      // url(#name)
{
    if (!begins(b, n, "url(")) return false;
    uint32_t i = 4;
    while (i < n && (space(b[i]) || b[i] == '"' || b[i] == '\'')) i++;
    if (i < n && b[i] == '&') while (i < n && b[i] != ';') i++;                // &quot;
    if (i < n && b[i] == ';') i++;
    if (i >= n || b[i] != '#') return false;
    *id = b + ++i;
    const uint32_t s = i;
    while (i < n && b[i] != ')' && b[i] != '"' && b[i] != '\'' && b[i] != '&') i++;
    *id_n = i - s;
    while (i < n && b[i] != ')') i++;
    *after = i < n ? i + 1 : n;
    return true;
}

typedef void (*prop_f)(px_svg_t *s, void *to, const uint8_t *k, uint32_t kn, const uint8_t *v, uint32_t vn);

static void declarations(px_svg_t *s, void *to, prop_f f, const uint8_t *b, uint32_t n)                        // name : value ; ...
{
    uint32_t i = 0;
    while (i < n) {
        while (i < n && (space(b[i]) || b[i] == ';')) i++;
        const uint32_t k = i;
        while (i < n && b[i] != ':' && b[i] != ';') i++;
        uint32_t ke = i;
        if (i >= n || b[i] == ';') continue;
        while (ke > k && space(b[ke - 1])) ke--;
        i++;
        while (i < n && space(b[i])) i++;
        const uint32_t v = i;
        while (i < n && b[i] != ';') i += b[i] == '&' && begins(b + i, n - i, "&quot;") ? 6 : 1;
        if (i > n) i = n;
        uint32_t ve = i;
        for (uint32_t q = v; q < i; q++) if (b[q] == '!') { ve = q; break; }
        while (ve > v && space(b[ve - 1])) ve--;
        f(s, to, b + k, ke - k, b + v, ve - v);
    }
}

typedef struct { uint32_t c; float at, op; } stop_t;
static void stop_prop(px_svg_t *s, void *to, const uint8_t *k, uint32_t kn, const uint8_t *v, uint32_t vn)
{
    stop_t *t = to;
    uint32_t i = 0;
    (void)s;
    if (same(k, kn, "stop-color")) { if (!colour(v, vn, 0xFF000000u, &t->c)) t->c = 0xFF000000u; }
    else if (same(k, kn, "stop-opacity")) { if (number(v, &i, vn, &t->op) && i < vn && v[i] == '%') t->op /= 100; }
    else if (same(k, kn, "offset")) { if (number(v, &i, vn, &t->at) && i < vn && v[i] == '%') t->at /= 100; }
}

static void styles(px_svg_t *s, void *to, prop_f f);

static bool gradient(px_svg_t *s, uint32_t at, uint32_t *out)                 // Its average colour. Uses the tag of s
{
    for (int hop = 0; hop < 4 && at; hop++) {
        s->at = at;
        if (next_tag(s) != T_OPEN || !(is(s, "linearGradient") || is(s, "radialGradient"))) return false;
        const uint8_t *v; uint32_t n;
        at = (get(s, "xlink:href", &v, &n) || get(s, "href", &v, &n)) && n > 1 && *v == '#' ? find_id(s, v + 1, n - 1) : 0;
        float r[4] = { 0 }, all = 0, last = 0, lc[4] = { 0 };
        int stops = 0;
        for (int k = 0; !s->self && k < 200; k++) {
            const int t = next_tag(s);
            if (t == T_NONE || (t == T_CLOSE && !is(s, "stop"))) break;
            if (t != T_OPEN || !is(s, "stop")) continue;
            stop_t p = { 0xFF000000u, 0, 1 };
            for (uint32_t i = 0; i < s->attrs; i++) stop_prop(s, &p, s->b + s->attr[i].name, s->attr[i].name_n, s->b + s->attr[i].val, s->attr[i].val_n);
            styles(s, &p, stop_prop);
            s->self = false;
            p.at = p.at < last ? last : p.at > 1 ? 1 : p.at;
            const float al = (float)(p.c >> 24) * (p.op < 0 ? 0 : p.op > 1 ? 1 : p.op), c[4] = { (float)(p.c >> 16 & 255) * al, (float)(p.c >> 8 & 255) * al, (float)(p.c & 255) * al, al };
            const float w = (stops ? p.at - last : 2 * p.at) / 2 + 0.0001f;   // Before the first one there is only its colour
            for (int i = 0; i < 4; i++) { r[i] += (stops ? c[i] + lc[i] : c[i]) * w; lc[i] = c[i]; }
            all += (stops ? 2 : 1) * w; last = p.at; stops++;
        }
        if (!stops) continue;
        for (int i = 0; i < 4; i++) r[i] += lc[i] * (1 - last);
        all += 1 - last;
        if (r[3] < 0.5f) { *out = NO_PAINT; return true; }
        const float al = r[3] / all;
        *out = (uint32_t)(al > 255 ? 255 : al) << 24;
        for (int i = 0; i < 3; i++) { const float q = r[i] / r[3]; *out |= (uint32_t)(q > 255 ? 255 : q) << (16 - 8 * i); }
        return true;
    }
    return false;
}

static uint32_t paint_of(px_svg_t *s, const uint8_t *b, uint32_t n, uint32_t old, uint32_t now)
{
    const uint8_t *id; uint32_t id_n, after, c = NO_PAINT;
    if (begins(b, n, "var(")) {                              // Only the value that is given for the case without it
        uint32_t i = 4;
        while (i < n && b[i] != ',') i++;
        if (i >= n) return old;
        for (i++; i < n && space(b[i]); ) i++;
        b += i; n -= i;
        if (n && b[n - 1] == ')') n--;
    }
    if (inside_url(b, n, &id, &id_n, &after)) {
        const uint32_t h = hash(id, id_n);
        for (int i = 0; i < 8; i++) if (s->seen[i].hash == h) return s->seen[i].paint;
        // The tag that is being read must come back
        const uint32_t tag = s->tag, at = find_id(s, id, id_n);
        bool ok = false;
        if (at) { ok = gradient(s, at, &c); s->at = tag; next_tag(s); }
        if (!ok) {
            while (after < n && space(b[after])) after++;
            if (after >= n || !colour(b + after, n - after, now, &c)) c = NO_PAINT;
        }
        s->seen[s->seen_at].hash = h; s->seen[s->seen_at].paint = c; s->seen_at = (s->seen_at + 1) % 8;
        return c;
    }
    if (n && *b != '#') s->work += 15000;                    // The list of the names is long
    return colour(b, n, now, &c) ? c : old;
}

// ---- Properties ----

static float part(const uint8_t *v, uint32_t n, float old)                    // 0 to 1, or %
{
    uint32_t i = 0;
    float f;
    if (!number(v, &i, n, &f)) return old;
    if (i < n && v[i] == '%') f /= 100;
    return f < 0 ? 0 : f > 1 ? 1 : f;
}

static void prop(px_svg_t *s, void *to, const uint8_t *k, uint32_t kn, const uint8_t *v, uint32_t vn)
{
    state_t *t = to;
    if (kn < 4 || same(v, vn, "inherit")) return;
    if (same(k, kn, "fill")) t->fill = paint_of(s, v, vn, t->fill, t->colour);
    else if (same(k, kn, "stroke")) t->stroke = paint_of(s, v, vn, t->stroke, t->colour);
    else if (same(k, kn, "color")) t->colour = paint_of(s, v, vn, t->colour, t->colour);
    else if (same(k, kn, "stroke-width")) length(v, vn, &t->width);
    else if (same(k, kn, "stroke-miterlimit")) length(v, vn, &t->miter);
    else if (same(k, kn, "fill-opacity")) t->fill_op = part(v, vn, t->fill_op);
    else if (same(k, kn, "stroke-opacity")) t->stroke_op = part(v, vn, t->stroke_op);
    else if (same(k, kn, "opacity")) t->opacity = (t - 1)->opacity * part(v, vn, 1);
    else if (same(k, kn, "fill-rule")) t->evenodd = same(v, vn, "evenodd");
    else if (same(k, kn, "clip-rule")) t->clip_evenodd = same(v, vn, "evenodd");
    else if (same(k, kn, "display")) t->hide = t->hide || same(v, vn, "none");
    else if (same(k, kn, "visibility")) t->unseen = same(v, vn, "hidden") || same(v, vn, "collapse");
    else if (same(k, kn, "stroke-linejoin")) t->join = same(v, vn, "round") ? 1 : same(v, vn, "bevel") ? 2 : 0;
    else if (same(k, kn, "stroke-linecap")) t->cap = same(v, vn, "round") ? 1 : same(v, vn, "square") ? 2 : 0;
    else if (same(k, kn, "clip-path") || same(k, kn, "mask")) {
        const uint8_t *id; uint32_t n, after;
        if (inside_url(v, vn, &id, &n, &after)) t->clip = find_id(s, id, n);
    }
}

static bool selector(px_svg_t *s, const uint8_t *b, uint32_t n)               // Does it speak about this tag ? Only the last word is looked at
{
    while (n && space(*b)) { b++; n--; }
    while (n && space(b[n - 1])) n--;
    for (uint32_t i = n; i > 0; i--) if (space(b[i - 1]) || b[i - 1] == '>') { b += i; n -= i; break; }
    if (!n) return false;
    uint32_t i = 0;
    while (i < n && b[i] != '.' && b[i] != '#') { if (b[i] == ':' || b[i] == '[') return false; i++; }
    if (i && !(i == 1 && b[0] == '*') && !(i == s->name_n && !memcmp(b, s->b + s->name, i))) return false;
    while (i < n) {
        const uint8_t kind = b[i++];
        const uint32_t w = i;
        while (i < n && b[i] != '.' && b[i] != '#') { if (b[i] == ':' || b[i] == '[') return false; i++; }
        const uint8_t *v; uint32_t vn;
        if (!get(s, kind == '.' ? "class" : "id", &v, &vn)) return false;
        bool ok = false;
        for (uint32_t k = 0; k < vn && !ok; ) {
            while (k < vn && space(v[k])) k++;
            uint32_t e = k;
            while (e < vn && !space(v[e])) e++;
            ok = e - k == i - w && !memcmp(v + k, b + w, i - w);
            k = e;
        }
        if (!ok) return false;
    }
    return true;
}

static void sheet(px_svg_t *s, void *to, prop_f f, const uint8_t *b, uint32_t n)
{
    uint32_t i = 0;
    s->work += 40 * n;
    while (i < n) {
        while (i < n && space(b[i])) i++;
        if (begins(b + i, n - i, "/*")) { i = skip_to(b, i, n, "*/"); continue; }
        if (begins(b + i, n - i, "<![CDATA[")) { i += 9; continue; }
        const uint32_t a = i;
        if (i < n && b[i] == '@') {                          // @media (dark mode and others) : not for us
            int deep = 0;
            for (; i < n; i++) { if (b[i] == '{') deep++; else if (b[i] == '}' && --deep <= 0) break; else if (b[i] == ';' && !deep) break; }
            i++;
            continue;
        }
        while (i < n && b[i] != '{') i++;
        const uint32_t e = i;
        while (i < n && b[i] != '}') i++;
        if (i >= n) return;
        for (uint32_t k = a; k < e; ) {
            uint32_t q = k;
            while (q < e && b[q] != ',') q++;
            if (selector(s, b + k, q - k)) { declarations(s, to, f, b + e + 1, i - e - 1); break; }
            k = q + 1;
        }
        i++;
    }
}

static void styles(px_svg_t *s, void *to, prop_f f)                           // Style sheet, then the style of the tag
{
    const uint8_t *v; uint32_t n;
    for (uint32_t i = 0; i < s->css_count; i++) sheet(s, to, f, s->b + s->css[i], s->css_n[i]);
    if (get(s, "style", &v, &n)) declarations(s, to, f, v, n);
}

static void state_new(px_svg_t *s)            // For the tag that was read, at deep + 1
{
    state_t *t = &s->st[s->deep + 1];
    const uint8_t *v; uint32_t n;
    *t = s->st[s->deep];
    t->clip = 0;
    if (get(s, "color", &v, &n)) prop(s, t, (const uint8_t *)"color", 5, v, n);
    for (uint32_t i = 0; i < s->attrs; i++) {
        const attr_t a = s->attr[i];
        if (!a.val_n || same(s->b + a.name, a.name_n, "d")) continue;
        prop(s, t, s->b + a.name, a.name_n, s->b + a.val, a.val_n);
    }
    styles(s, t, prop);
    if (get(s, "transform", &v, &n)) transform(&t->m, v, n);
}

// ---- Edges ----

static void edge(px_svg_t *s, float x0, float y0, float x1, float y1)         // All in the picture, only the sides can be outside
{
    const int a = (int)(x0 * SUB + 0.5f), b = (int)(y0 * SUB + 0.5f), c = (int)(x1 * SUB + 0.5f), d = (int)(y1 * SUB + 0.5f);
    if (b == d) return;
    if (s->edges >= s->cap) {
        const uint32_t cap = s->cap * 2;
        int16_t *e = cap <= EDGES_MAX ? px_malloc(cap * 8) : NULL;
        uint16_t *q = e ? px_malloc(cap * 2) : NULL;
        if (!q) { px_free(e); s->too_many = true; return; }
        memcpy(e, s->edge, s->cap * 8); memcpy(q, s->next, s->cap * 2);
        px_free(s->edge); px_free(s->next);
        s->edge = e; s->next = q; s->cap = cap;
        s->work += s->edges * 20;
    }
    int16_t *e = s->edge + s->edges * 4;
    e[0] = (int16_t)a; e[1] = (int16_t)b; e[2] = (int16_t)c; e[3] = (int16_t)d;
    const int top = (b < d ? b : d) / (int)SUB, end = ((b < d ? d : b) - 1) / (int)SUB;
    if (top < s->y0) s->y0 = top;
    if (end > s->y1) s->y1 = end;
    s->next[s->edges] = s->head[top];
    s->head[top] = (uint16_t)s->edges++;
}

static void side(px_svg_t *s, float x0, float y0, float x1, float y1)         // Left of the picture it still counts, as a line along the side
{
    const float w = (float)s->w;
    for (int k = 0; k < 2; k++) {
        const float at = k ? w : 0;
        if ((x0 < at) != (x1 < at)) {
            const float y = y0 + (at - x0) * (y1 - y0) / (x1 - x0);
            const float ym = y0 < y1 ? (y < y0 ? y0 : y > y1 ? y1 : y) : (y > y0 ? y0 : y < y1 ? y1 : y);
            if (k == 0) {
                if (x0 < at) { edge(s, 0, y0, 0, ym); x0 = 0; y0 = ym; } else { edge(s, 0, ym, 0, y1); x1 = 0; y1 = ym; }
            } else {
                if (x0 >= at) { edge(s, w, y0, w, ym); x0 = w; y0 = ym; } else { edge(s, w, ym, w, y1); x1 = w; y1 = ym; }
            }
        } else if (k == 0 ? x0 < 0 : x0 >= w) { edge(s, at, y0, at, y1); return; }
    }
    edge(s, x0, y0, x1, y1);
}

static void edge_add(px_svg_t *s, pt_t a, pt_t b)
{
    const float h = (float)s->h;
    s->work += 500;
    if ((a.y <= 0 && b.y <= 0) || (a.y >= h && b.y >= h)) return;
    const float k = b.y != a.y ? (b.x - a.x) / (b.y - a.y) : 0;
    pt_t p = a, q = b;
    if (p.y < 0) { p.x = a.x - a.y * k; p.y = 0; } else if (p.y > h) { p.x = a.x + (h - a.y) * k; p.y = h; }
    if (q.y < 0) { q.x = a.x - a.y * k; q.y = 0; } else if (q.y > h) { q.x = a.x + (h - a.y) * k; q.y = h; }
    side(s, limit(p.x), p.y, limit(q.x), q.y);
}

static void poly(px_svg_t *s, const pt_t *p, int n)          // Always in the same direction : the parts of a line are added
{
    float area = 0;
    for (int i = 0; i < n; i++) { const pt_t a = p[i], b = p[(i + 1) % n]; area += (a.x - p[0].x) * (b.y - p[0].y) - (b.x - p[0].x) * (a.y - p[0].y); }
    for (int i = 0; i < n; i++) if (area > 0) edge_add(s, p[i], p[(i + 1) % n]); else edge_add(s, p[(i + 1) % n], p[i]);
}

// ---- Lines with a width ----

static void disc(px_svg_t *s, pt_t c)
{
    static const float k[12][2] = { { 1, 0 }, { .866f, .5f }, { .5f, .866f }, { 0, 1 }, { -.5f, .866f }, { -.866f, .5f }, { -1, 0 }, { -.866f, -.5f }, { -.5f, -.866f }, { 0, -1 }, { .5f, -.866f }, { .866f, -.5f } };
    pt_t p[12];
    for (int i = 0; i < 12; i++) p[i] = (pt_t){ c.x + k[i][0] * s->half, c.y + k[i][1] * s->half };
    poly(s, p, 12);
}

static void join(px_svg_t *s, pt_t c, pt_t u, pt_t v, const state_t *t)       // Fills the hole at the outside of a corner
{
    const float cross = u.x * v.y - u.y * v.x, dot = u.x * v.x + u.y * v.y, h = cross > 0 ? -s->half : s->half;
    if (cross < 0.001f && cross > -0.001f && dot > 0) return;
    if (t->join == 1 && s->half > 0.7f && dot < 0.9f) { disc(s, c); return; }
    pt_t p[4] = { c, { c.x - u.y * h, c.y + u.x * h }, c, { c.x - v.y * h, c.y + v.x * h } };
    const float d = 1 + dot;                                 // Length of the point : 2 / (1 + dot) is its square
    if (t->join == 0 && d > 0.0002f && 2 <= t->miter * t->miter * d) {
        p[2] = (pt_t){ c.x - (u.y + v.y) * h / d, c.y + (u.x + v.x) * h / d };
        poly(s, p, 4);
    } else { p[2] = p[3]; poly(s, p, 3); }
}

static void stroke_line(px_svg_t *s, pt_t b, const state_t *t)
{
    const pt_t a = s->prev;
    const float dx = b.x - a.x, dy = b.y - a.y, l = sqrtf(dx * dx + dy * dy);
    if (!(l > 0.01f)) return;
    const pt_t u = { dx / l, dy / l };
    const float nx = -u.y * s->half, ny = u.x * s->half;
    const pt_t p[4] = { { a.x + nx, a.y + ny }, { b.x + nx, b.y + ny }, { b.x - nx, b.y - ny }, { a.x - nx, a.y - ny } };
    poly(s, p, 4);
    if (s->moved) join(s, a, s->dir, u, t); else s->dir0 = u;
    s->dir = u; s->prev = b; s->moved = true;
}

static void cap(px_svg_t *s, pt_t c, pt_t u, const state_t *t)                // u : away from the line
{
    if (t->cap == 1) { disc(s, c); return; }
    if (t->cap != 2) return;
    const float nx = -u.y * s->half, ny = u.x * s->half, ex = u.x * s->half, ey = u.y * s->half;
    const pt_t p[4] = { { c.x + nx, c.y + ny }, { c.x + nx + ex, c.y + ny + ey }, { c.x - nx + ex, c.y - ny + ey }, { c.x - nx, c.y - ny } };
    poly(s, p, 4);
}

// ---- Paths ----

static state_t *now(px_svg_t *s) { return &s->st[s->deep + 1]; }
static pt_t place(const mat_t *m, float x, float y) { return (pt_t){ limit(m->a * x + m->c * y + m->e), limit(m->b * x + m->d * y + m->f) }; }

static void to(px_svg_t *s, pt_t b)
{
    if (s->stroking) { stroke_line(s, b, now(s)); return; }
    edge_add(s, s->prev, b);
    s->prev = b;
}

static void path_end(px_svg_t *s, bool closed)
{
    if (!s->open) return;
    const state_t *t = now(s);
    if (!s->stroking) to(s, s->p0);
    else if (closed) { to(s, s->p0); if (s->moved) join(s, s->p0, s->dir, s->dir0, t); else if (t->cap == 1) disc(s, s->p0); }
    else if (s->moved) { cap(s, s->prev, s->dir, t); cap(s, s->p0, (pt_t){ -s->dir0.x, -s->dir0.y }, t); }
    else if (t->cap == 1) disc(s, s->p0);
    s->open = false;
}

static void move(px_svg_t *s, float x, float y)
{
    path_end(s, false);
    s->x = s->sx = s->cx = x; s->y = s->sy = s->cy = y;
    s->p0 = s->prev = place(&now(s)->m, x, y);
    s->moved = false;
}
static void line(px_svg_t *s, float x, float y)
{
    s->open = true;
    s->x = s->cx = x; s->y = s->cy = y;
    to(s, place(&now(s)->m, x, y));
}
static void curve(px_svg_t *s, float x1, float y1, float x2, float y2, float x, float y)
{
    const mat_t *m = &now(s)->m;
    const pt_t a = place(m, s->x, s->y), b = place(m, x1, y1), c = place(m, x2, y2), d = place(m, x, y);
    const float e1x = a.x - 2 * b.x + c.x, e1y = a.y - 2 * b.y + c.y, e2x = b.x - 2 * c.x + d.x, e2y = b.y - 2 * c.y + d.y, h = (float)s->h, w = (float)s->w;
    const float q1 = e1x * e1x + e1y * e1y, q2 = e2x * e2x + e2y * e2y, far = sqrtf(q1 > q2 ? q1 : q2);
    int n = 1 + (int)sqrtf((far < 4000 ? far : 4000) * 5);
    if (n > 48) n = 48;
    if ((a.y < 0 && b.y < 0 && c.y < 0 && d.y < 0) || (a.y > h && b.y > h && c.y > h && d.y > h) || (a.x > w && b.x > w && c.x > w && d.x > w && !s->stroking)) n = 1;
    s->open = true;
    for (int i = 1; i <= n; i++) {
        if (i == n) { to(s, d); break; }
        const float t = (float)i / (float)n, u = 1 - t, k0 = u * u * u, k1 = 3 * u * u * t, k2 = 3 * u * t * t, k3 = t * t * t;
        to(s, (pt_t){ k0 * a.x + k1 * b.x + k2 * c.x + k3 * d.x, k0 * a.y + k1 * b.y + k2 * c.y + k3 * d.y });
    }
    s->x = x; s->y = y; s->cx = x2; s->cy = y2;
    s->work += 300;
}

static void arc_part(px_svg_t *s, const mat_t *m, pt_t u, pt_t v, bool wide, bool sweep, int depth)           // On a circle of 1, cut in the middle again and again
{
    pt_t c = { u.x + v.x, u.y + v.y };
    const float l = sqrtf(c.x * c.x + c.y * c.y);
    if (l < 0.001f) { c.x = sweep ? -u.y : u.y; c.y = sweep ? u.x : -u.x; }     // Half of the circle
    else { const float k = wide ? -1 / l : 1 / l; c.x *= k; c.y *= k; }
    if (depth) { arc_part(s, m, u, c, false, sweep, depth - 1); arc_part(s, m, c, v, false, sweep, depth - 1); return; }
    // The last pieces are curves : at most 90 degrees
    const float dot = u.x * v.x + u.y * v.y, d = 1 + dot, k = d > 0.1f ? 4.0f / 3.0f * (sqrtf(2 / d) - 1) / sqrtf((1 - dot) / d > 0.000001f ? (1 - dot) / d : 0.000001f) : 0;
    const float g = sweep ? k : -k;
    const pt_t p1 = place(m, u.x - g * u.y, u.y + g * u.x), p2 = place(m, v.x + g * v.y, v.y - g * v.x), p3 = place(m, v.x, v.y);
    curve(s, p1.x, p1.y, p2.x, p2.y, p3.x, p3.y);
}

static void arc(px_svg_t *s, float rx, float ry, float turn, bool large, bool sweep, float x, float y)
{
    const float x0 = s->x, y0 = s->y;
    rx = fabsf(rx); ry = fabsf(ry);
    if ((x0 == x && y0 == y)) return;
    if (!(rx > 0.0001f) || !(ry > 0.0001f)) { line(s, x, y); return; }
    const float cs = cosine(turn), sn = sine(turn), hx = (x0 - x) / 2, hy = (y0 - y) / 2;
    float px = (cs * hx + sn * hy) / rx, py = (cs * hy - sn * hx) / ry;          // In a circle of 1
    float q = px * px + py * py;
    if (q > 1) { const float k = sqrtf(q); rx *= k; ry *= k; px /= k; py /= k; q = 1; }
    if (!(q > 1e-12f)) { line(s, x, y); return; }
    float k = sqrtf((1 - q) / q);
    if (large == sweep) k = -k;
    const float cx = k * py, cy = -k * px;                                       // Its middle
    const mat_t t = { cs * rx, sn * rx, -sn * ry, cs * ry, (x0 + x) / 2 + (cs * rx * cx - sn * ry * cy), (y0 + y) / 2 + (sn * rx * cx + cs * ry * cy) };
    arc_part(s, &t, (pt_t){ px - cx, py - cy }, (pt_t){ -px - cx, -py - cy }, large, sweep, 2);
    s->x = s->cx = x; s->y = s->cy = y;
}

static bool path_step(px_svg_t *s)            // One command of the text of a path. False : the end
{
    const uint8_t *b = s->b;
    while (s->p < s->p_end && (space(b[s->p]) || b[s->p] == ',')) s->p++;
    if (s->p >= s->p_end) return false;
    const uint8_t c = b[s->p];
    const uint32_t from = s->p;
    if (low(c) >= 'a' && low(c) <= 'z') { s->cmd = (char)c; s->p++; }
    else if (s->cmd == 'z' || s->cmd == 'Z' || !s->cmd) return false;
    const char l = (char)low((uint8_t)s->cmd);
    const bool rel = s->cmd == l;
    if (l == 'z') { path_end(s, true); s->x = s->cx = s->sx; s->y = s->cy = s->sy; s->prev = s->p0; s->moved = false; s->last = 'z'; return true; }
    static const char kinds[] = "mlhvcsqta";
    static const uint8_t count[] = { 2, 2, 1, 1, 6, 4, 4, 2, 7 };
    const char *k = strchr(kinds, l);
    float v[7];
    if (!k || (!s->last && l != 'm')) return false;
    const uint8_t n = count[k - kinds];
    for (int i = 0; i < n; i++) {
        if (l == 'a' && (i == 3 || i == 4)) {                // The flags can stick together
            while (s->p < s->p_end && (space(b[s->p]) || b[s->p] == ',')) s->p++;
            if (s->p >= s->p_end || (b[s->p] != '0' && b[s->p] != '1')) return false;
            v[i] = b[s->p++] == '1' ? 1.0f : 0.0f;
        } else if (!number(b, &s->p, s->p_end, &v[i])) return false;
    }
    const float X = rel ? s->x : 0, Y = rel ? s->y : 0;
    const char was = s->last;
    s->last = l;
    switch (l) {
    case 'm': move(s, X + v[0], Y + v[1]); s->cmd = rel ? 'l' : 'L'; break;
    case 'l': line(s, X + v[0], Y + v[1]); break;
    case 'h': line(s, X + v[0], s->y); break;
    case 'v': line(s, s->x, Y + v[0]); break;
    case 'c': curve(s, X + v[0], Y + v[1], X + v[2], Y + v[3], X + v[4], Y + v[5]); break;
    case 's': { const bool m = was == 'c' || was == 's'; curve(s, m ? 2 * s->x - s->cx : s->x, m ? 2 * s->y - s->cy : s->y, X + v[0], Y + v[1], X + v[2], Y + v[3]); break; }
    case 'q': case 't': {
        const bool m = was == 'q' || was == 't';
        const float qx = l == 'q' ? X + v[0] : m ? 2 * s->x - s->cx : s->x, qy = l == 'q' ? Y + v[1] : m ? 2 * s->y - s->cy : s->y, x = X + v[n - 2], y = Y + v[n - 1];
        curve(s, s->x + (qx - s->x) * 2 / 3, s->y + (qy - s->y) * 2 / 3, x + (qx - x) * 2 / 3, y + (qy - y) * 2 / 3, x, y);
        s->cx = qx; s->cy = qy;
        break; }
    case 'a': arc(s, v[0], v[1], v[2], v[3] != 0, v[4] != 0, X + v[5], Y + v[6]); break;
    }
    s->x = limit(s->x); s->y = limit(s->y);
    s->work += 60 * (s->p - from);
    return true;
}

static float whole(const px_svg_t *s, bool high)              // Size of the picture in the units of the file, for %
{
    const float k = high ? s->st[0].m.d : s->st[0].m.a, n = (float)(high ? s->h : s->w);
    return k > 0 ? n / k : n;
}

static void shape(px_svg_t *s)                // All except the paths : at once. For a path or many points : s->p
{
    const uint8_t *v; uint32_t n;
    const float W = whole(s, false), H = whole(s, true);
    s->p = s->p_end = 0; s->cmd = s->last = 0; s->closed = is(s, "polygon");
    s->x = s->y = s->sx = s->sy = 0; s->open = s->moved = false; s->prev = s->p0 = place(&now(s)->m, 0, 0);
    if (is(s, "path")) { if (get(s, "d", &v, &n)) { s->p = (uint32_t)(v - s->b); s->p_end = s->p + n; } }
    else if (is(s, "polygon") || is(s, "polyline")) { if (get(s, "points", &v, &n)) { s->p = (uint32_t)(v - s->b); s->p_end = s->p + n; s->cmd = 'M'; } }
    else if (is(s, "line")) { if (s->stroking) { move(s, get_part(s, "x1", W), get_part(s, "y1", H)); line(s, get_part(s, "x2", W), get_part(s, "y2", H)); path_end(s, false); } }
    else if (is(s, "rect")) {
        const float x = get_part(s, "x", W), y = get_part(s, "y", H), w = get_part(s, "width", W), h = get_part(s, "height", H);
        float rx = get_part(s, "rx", W), ry = get_part(s, "ry", H);
        if (!(w > 0) || !(h > 0)) return;
        if (!get(s, "rx", &v, &n)) rx = ry;
        if (!get(s, "ry", &v, &n)) ry = rx;
        if (rx > w / 2) rx = w / 2;
        if (ry > h / 2) ry = h / 2;
        if (!(rx > 0) || !(ry > 0)) { move(s, x, y); line(s, x + w, y); line(s, x + w, y + h); line(s, x, y + h); }
        else {
            move(s, x + rx, y); line(s, x + w - rx, y); arc(s, rx, ry, 0, false, true, x + w, y + ry);
            line(s, x + w, y + h - ry); arc(s, rx, ry, 0, false, true, x + w - rx, y + h);
            line(s, x + rx, y + h); arc(s, rx, ry, 0, false, true, x, y + h - ry);
            line(s, x, y + ry); arc(s, rx, ry, 0, false, true, x + rx, y);
        }
        path_end(s, true);
    } else {                                                 // circle, ellipse
        const bool c = is(s, "circle");
        const float x = get_part(s, "cx", W), y = get_part(s, "cy", H), rx = get_part(s, c ? "r" : "rx", W), ry = c ? rx : get_part(s, "ry", H);
        if (!(rx > 0) || !(ry > 0)) return;
        move(s, x + rx, y);
        arc(s, rx, ry, 0, false, true, x - rx, y); arc(s, rx, ry, 0, false, true, x + rx, y);
        path_end(s, true);
    }
}

// ---- Fill ----

static void cover(float *acc, float x0, float x1, float d)   // A line crosses this row from x0 to x1 and covers d of its height
{
    if (x0 > x1) { const float t = x0; x0 = x1; x1 = t; }
    const int a = (int)x0, b = (int)x1;
    if (a == b) { const float m = (x0 + x1) / 2 - (float)a; acc[a] += d * (1 - m); acc[a + 1] += d * m; return; }
    const float k = 1 / (x1 - x0), f = 1 - (x0 - (float)a), g = x1 - (float)b, s0 = 0.5f * k * f * f, s1 = 0.5f * k * g * g;
    // Part of d that lies left of the end of each point
    float before = s0;
    acc[a] += d * s0;
    for (int i = a + 1; i < b; i++) { const float c = k * ((float)i + 0.5f - x0); acc[i] += d * (c - before); before = c; }
    acc[b] += d * (1 - s1 - before);
    acc[b + 1] += d * s1;
}

static bool fill_row(px_svg_t *s)             // False : the last one is done
{
    const uint32_t w = s->w;
    float *acc = s->acc;
    const int y = s->row;
    float x_min = (float)w, x_max = 0;
    if (y > s->y1) return false;
    for (uint32_t i = s->head[y]; i != NONE; ) { const uint16_t k = s->next[i]; s->next[i] = s->active; s->active = (uint16_t)i; i = k; }
    s->head[y] = NONE;
    uint16_t *link = &s->active;
    uint32_t count = 0;
    while (*link != NONE) {
        const uint32_t i = *link;
        const int16_t *e = s->edge + i * 4;
        const bool down = e[1] < e[3];
        const float x0 = (float)e[down ? 0 : 2] / SUB, y0 = (float)e[down ? 1 : 3] / SUB, x1 = (float)e[down ? 2 : 0] / SUB, y1 = (float)e[down ? 3 : 1] / SUB;
        const float a = y0 > (float)y ? y0 : (float)y, b = y1 < (float)(y + 1) ? y1 : (float)(y + 1), k = (x1 - x0) / (y1 - y0);
        float xa = x0 + (a - y0) * k, xb = x0 + (b - y0) * k;
        xa = xa < 0 ? 0 : xa > (float)w ? (float)w : xa; xb = xb < 0 ? 0 : xb > (float)w ? (float)w : xb;
        if (b > a) cover(acc, xa, xb, down ? b - a : a - b);
        if (xa < x_min) x_min = xa;
        if (xb < x_min) x_min = xb;
        if (xa > x_max) x_max = xa;
        if (xb > x_max) x_max = xb;
        count++;
        if (y1 <= (float)(y + 1)) *link = s->next[i]; else link = &s->next[i];
    }
    const bool clip = s->frames && s->fr[s->frames - 1].clip;
    const uint32_t from = clip ? 0 : (uint32_t)x_min;
    uint32_t end = (uint32_t)x_max + 2;
    if (end > w || clip) end = w;
    uint8_t *mask = s->mask ? s->mask + (size_t)y * w : NULL, *d = s->rgba + ((size_t)y * w + from) * 4;
    const uint32_t pa = s->paint >> 24, pr = s->paint >> 16 & 255, pg = s->paint >> 8 & 255, pb = s->paint & 255;
    float sum = 0;
    for (uint32_t x = from; x < end; x++, d += 4) {
        sum += acc[x]; acc[x] = 0;
        float c = sum < 0 ? -sum : sum;
        if (s->odd) { c -= 2 * (float)(int)(c / 2); if (c > 1) c = 2 - c; } else if (c > 1) c = 1;
        uint32_t k = (uint32_t)(c * 255 + 0.5f);
        if (clip) { mask[x] = (uint8_t)(mask[x] * k / 255); continue; }
        if (s->mask_on) k = k * mask[x] / 255;
        k = k * pa / 255;
        if (!k) continue;
        s->drawn = true;
        if (k == 255) { d[0] = (uint8_t)pr; d[1] = (uint8_t)pg; d[2] = (uint8_t)pb; d[3] = 255; continue; }
        const uint32_t q = 255 - k;
        d[0] = (uint8_t)((pr * k + d[0] * q + 127) / 255); d[1] = (uint8_t)((pg * k + d[1] * q + 127) / 255);
        d[2] = (uint8_t)((pb * k + d[2] * q + 127) / 255); d[3] = (uint8_t)((255 * k + d[3] * q + 127) / 255);
    }
    acc[w] = acc[w + 1] = 0; if (end < w) acc[end] = 0;
    s->work += 500 + 600 * count + 150 * (end > from ? end - from : 0);
    s->row++;
    return true;
}

static void fill_start(px_svg_t *s)
{
    const bool clip = s->frames && s->fr[s->frames - 1].clip;
    s->active = NONE;
    s->row = clip ? 0 : s->y0;
    if (clip) s->y1 = (int)s->h - 1;
    s->mode = M_FILL;
}

static void edges_clear(px_svg_t *s) { s->edges = 0; s->y0 = (int)s->h; s->y1 = -1; }

// ---- The tree ----

static uint32_t clip_key(const px_svg_t *s, int last)
{
    uint32_t h = 0;
    for (int i = 0; i <= last; i++) if (s->st[i].clip) h = (h ^ s->st[i].clip ^ hash((const uint8_t *)&s->st[i].m, sizeof(mat_t))) * 16777619u + 1;
    return h;
}

static bool frame(px_svg_t *s, uint32_t at, const mat_t *m, bool clip)         // Draws the tag at this place, then comes back
{
    if (s->frames >= FRAMES || s->deep + 3 >= DEEP) return false;
    frame_t *f = &s->fr[s->frames++];
    f->back = s->at; f->deep = (int16_t)s->deep; f->clip = clip; f->started = false; f->w = f->h = 0;
    s->deep++;                                               // The state of the tag that asked for it is already there
    if (clip) { s->st[s->deep + 1] = s->st[s->deep]; s->deep++; }       // It is still needed
    f->first = (int16_t)s->deep;
    s->st[s->deep].m = *m;
    s->at = at;
    return true;
}

static bool next_clip(px_svg_t *s, int last)                  // The next group with a clip path. False : the mask is ready
{
    while (++s->clip_level <= last) {
        if (!s->st[s->clip_level].clip) continue;
        const mat_t m = s->st[s->clip_level].m;
        const uint32_t at = s->st[s->clip_level].clip;
        s->at = s->tag;                                      // Then this tag again
        if (!frame(s, at, &m, true)) return false;
        state_t *t = &s->st[s->deep];
        t->clip = 0; t->hide = t->unseen = false;
        s->odd = false;
        edges_clear(s);
        return true;
    }
    return false;
}

static bool in_clip(const px_svg_t *s) { for (int i = 0; i < s->frames; i++) if (s->fr[i].clip) return true; return false; }

static void frames_end(px_svg_t *s)           // The tag that a frame was made for is complete
{
    while (s->frames) {
        frame_t *f = &s->fr[s->frames - 1];
        if (!f->started || s->deep > f->first || s->skip) return;
        if (f->clip) { fill_start(s); return; }       // It ends after the mask is filled
        s->deep = f->deep; s->at = f->back; s->frames--;
    }
}

static void shape_next(px_svg_t *s)           // Fill, then lines, then the next tag
{
    state_t *t = now(s);
    if (in_clip(s)) { if (!s->self) s->skip = 1; s->mode = M_TAG; frames_end(s); return; }
    if (!s->stroking) {
        s->stroking = true;
        const float det = t->m.a * t->m.d - t->m.b * t->m.c;
        s->half = t->width * sqrtf(det < 0 ? -det : det) / 2;
        s->paint = (t->stroke & 0xFFFFFFu) | (uint32_t)((float)(t->stroke >> 24) * t->opacity * t->stroke_op + 0.5f) << 24;
        if (s->half > 0.001f && s->paint >> 24) {
            if (s->half > (float)(s->w + s->h)) s->half = (float)(s->w + s->h);
            if (s->half < 0.3f) s->half = 0.3f;
            s->odd = false;
            edges_clear(s); shape(s);
            s->mode = M_PATH;
            return;
        }
    }
    if (!s->self) s->skip = 1;
    s->mode = M_TAG;
    frames_end(s);
}

static void tag_step(px_svg_t *s)
{
    const int k = next_tag(s);
    if (k == T_NONE) { while (s->frames && !s->fr[s->frames - 1].clip) s->frames--; if (s->frames) { s->skip = 0; s->deep = s->fr[s->frames - 1].first; s->fr[s->frames - 1].started = true; frames_end(s); } return; }
    if (k == T_CLOSE) {
        if (s->skip) s->skip--;
        else if (s->deep > (s->frames ? s->fr[s->frames - 1].first : 0)) s->deep--;
        frames_end(s);
        return;
    }
    if (s->skip) { if (!s->self) s->skip++; return; }
    frame_t *f = s->frames ? &s->fr[s->frames - 1] : NULL;
    const bool first = f && !f->started;                     // Asked for : also a symbol or a clip path
    if (first) f->started = true;
    const bool box = is(s, "svg") || (first && is(s, "symbol")), group = box || is(s, "g") || is(s, "a") || is(s, "switch") || (first && (is(s, "clipPath") || is(s, "mask")));
    const bool draw = is(s, "path") || is(s, "rect") || is(s, "circle") || is(s, "ellipse") || is(s, "polygon") || is(s, "polyline") || is(s, "line"), use = is(s, "use");
    if ((!group && !draw && !use) || s->deep + 2 >= DEEP) { if (!s->self) s->skip = 1; frames_end(s); return; }
    state_new(s);
    state_t *t = now(s);
    if (t->hide || (in_clip(s) && first && f->clip && draw)) { if (!s->self) s->skip = 1; frames_end(s); return; }
    if (box && (s->deep || s->frames)) {                     // Inside another one
        const mat_t mv = { 1, 0, 0, 1, get_length(s, "x", 0), get_length(s, "y", 0) };
        mat_t v;
        const bool sized = first && f->w > 0;
        const float w = sized ? f->w : get_length(s, "width", whole(s, false)), h = sized && f->h > 0 ? f->h : get_length(s, "height", whole(s, true));
        if (!is(s, "symbol")) t->m = mul(&t->m, &mv);
        if (w > 0 && h > 0 && view(s, w, h, &v)) t->m = mul(&t->m, &v);
    }
    if (group) {
        if (!s->self) s->deep++;
        frames_end(s);
        return;
    }
    if (t->unseen) { if (!s->self) s->skip = 1; frames_end(s); return; }
    if (!in_clip(s)) {                                       // The mask must be the one of this place
        const uint32_t key = clip_key(s, s->deep + 1);
        if (key && key != s->mask_key) {
            if (!s->mask && !(s->mask = px_malloc((size_t)s->w * s->h))) { s->mask_on = false; }
            else {
                memset(s->mask, 255, (size_t)s->w * s->h);
                s->work += s->w * s->h * 10;
                s->mask_key = key;
                if (first) f->started = false;               // It comes again
                s->clip_level = -1;
                if (next_clip(s, s->deep + 1)) return;
                if (first) f->started = true;
            }
        }
        s->mask_on = key && s->mask && key == s->mask_key;
    }
    if (use) {
        const uint8_t *v; uint32_t n;
        const mat_t mv = { 1, 0, 0, 1, get_length(s, "x", 0), get_length(s, "y", 0) };
        const uint32_t at = (get(s, "xlink:href", &v, &n) || get(s, "href", &v, &n)) && n > 1 && *v == '#' ? find_id(s, v + 1, n - 1) : 0;
        const mat_t m = mul(&t->m, &mv);
        const float w = get_length(s, "width", 0), h = get_length(s, "height", 0);
        for (int k = s->self ? 0 : 1; k > 0; ) {             // Up to its end : what is inside is not drawn
            const int q = next_tag(s);
            if (q == T_NONE) break;
            if (q == T_CLOSE) k--; else if (!s->self) k++;
        }
        s->self = true;
        if (!at || !frame(s, at, &m, false)) frames_end(s);
        else { s->fr[s->frames - 1].w = w; s->fr[s->frames - 1].h = h; }
        return;
    }
    s->stroking = false;
    if (in_clip(s)) { shape(s); s->mode = M_PATH; if (t->clip_evenodd) s->odd = true; return; }
    s->odd = t->evenodd;
    s->paint = (t->fill & 0xFFFFFFu) | (uint32_t)((float)(t->fill >> 24) * t->opacity * t->fill_op + 0.5f) << 24;
    edges_clear(s);
    if (s->paint >> 24) { shape(s); s->mode = M_PATH; } else shape_next(s);
}

static void index_step(px_svg_t *s)           // The names and the style sheets, before the drawing
{
    const uint8_t *b = s->b;
    const uint32_t end = s->n - s->at > 24000 ? s->at + 24000 : s->n;
    uint32_t i = s->at;
    for (; i < end; i++) {
        if (b[i] == '<') {
            s->tag = i;
            if (begins(b + i, s->n - i, "<!--")) { i = skip_to(b, i + 4, s->n, "-->") - 1; continue; }
            if (begins(b + i, s->n - i, "<style") || begins(b + i, s->n - i, "<svg:style")) {
                while (i < s->n && b[i] != '>') i++;
                if (i < s->n && b[i - 1] != '/' && s->css_count < 4) {
                    uint32_t e = i + 1;
                    while (e < s->n && !(b[e] == '<' && e + 1 < s->n && b[e + 1] == '/')) e++;
                    uint32_t k = e - i - 1;
                    if (k > CSS_MAX - s->css_all) k = CSS_MAX - s->css_all;
                    s->css[s->css_count] = i + 1; s->css_n[s->css_count++] = k; s->css_all += k;
                    i = e - 1;
                }
            }
            continue;
        }
        if (b[i] != 'i' || i + 5 > s->n || b[i + 1] != 'd' || !i || !space(b[i - 1])) continue;
        uint32_t k = i + 2;
        while (k < s->n && space(b[k])) k++;
        if (k >= s->n || b[k] != '=') continue;
        for (k++; k < s->n && space(b[k]); ) k++;
        if (k >= s->n || (b[k] != '"' && b[k] != '\'')) continue;
        const uint8_t *e = memchr(b + k + 1, b[k], s->n - k - 1);
        if (!e || e - b - k > 200) continue;
        if (s->id_n >= s->id_cap) {
            const uint32_t cap = s->id_cap ? s->id_cap * 2 : 64;
            void *q = cap <= IDS_MAX ? px_malloc(cap * sizeof *s->ids) : NULL;
            if (!q) continue;
            if (s->ids) memcpy(q, s->ids, s->id_n * sizeof *s->ids);
            px_free(s->ids);
            s->ids = q; s->id_cap = cap;
        }
        s->ids[s->id_n].hash = hash(b + k + 1, (uint32_t)(e - b) - k - 1); s->ids[s->id_n++].at = s->tag;
        i = (uint32_t)(e - b);
    }
    s->at = i < s->n ? i : s->n;
    s->work = STEP_WORK;
    if (s->at < s->n) return;
    // The first tag gives the place of all others
    s->at = 0;
    state_t *t = &s->st[0];
    memset(t, 0, sizeof *t);
    t->fill = t->colour = 0xFF000000u; t->width = 1; t->miter = 4; t->opacity = t->fill_op = t->stroke_op = 1;
    t->m = (mat_t){ 1, 0, 0, 1, 0, 0 };
    s->deep = 0; s->mode = M_TAG;
    if (next_tag(s) != T_OPEN) return;
    if (!view(s, (float)s->w, (float)s->h, &t->m)) {
        const float w = get_length(s, "width", 0), h = get_length(s, "height", 0);     // Made smaller : all of it
        if (w > 0) t->m.a = (float)s->w / w;
        if (h > 0) t->m.d = (float)s->h / h;
    }
    const mat_t m = t->m;
    state_new(s);
    s->st[1].m = m;
    s->st[0] = s->st[1];
}

int px_svg_step(px_svg_t *s, const uint8_t *file, uint32_t n)
{
    s->b = file; s->n = n;
    s->work = 0;
    if (++s->steps > TOTAL_STEPS || s->too_many) return -1;
    while (s->work < STEP_WORK) {
        switch (s->mode) {
        case M_CLEAR: {
            const uint32_t all = s->w * s->h * 4, k = all - s->at < 65536 ? all - s->at : 65536;
            memset(s->rgba + s->at, 0, k);
            s->at += k; s->work = STEP_WORK;
            if (s->at >= all) { s->at = 0; s->mode = M_INDEX; }
            break; }
        case M_INDEX: index_step(s); break;
        case M_TAG:
            if (s->at >= s->n && !s->frames) return s->drawn ? 2 : -1;
            s->work += 500 + 2000 * s->attrs;                // Those of the tag before : near enough
            tag_step(s);
            break;
        case M_PATH:
            if (s->too_many) return -1;
            if (path_step(s)) break;
            path_end(s, s->closed);
            if (in_clip(s)) shape_next(s); else fill_start(s);
            break;
        case M_FILL:
            if (s->row <= s->y1 && fill_row(s)) break;
            edges_clear(s);
            if (s->frames && s->fr[s->frames - 1].clip) {     // One clip path is ready : the next one, or the tag that waits for them
                const frame_t f = s->fr[--s->frames];
                s->deep = f.deep; s->tag = f.back; s->at = f.back; s->skip = 0;
                s->mode = M_TAG;
                next_clip(s, s->deep + 1);
                break;
            }
            shape_next(s);
            break;
        }
    }
    return 1;
}

px_svg_t *px_svg_open(uint32_t w, uint32_t h)
{
    px_svg_t *s = px_calloc(1, sizeof *s);
    if (!s) return NULL;
    s->w = w; s->h = h; s->cap = EDGES_FIRST;
    s->edge = px_malloc(EDGES_FIRST * 8); s->next = px_malloc(EDGES_FIRST * 2); s->head = px_malloc(h * 2); s->acc = px_calloc(w + 2, sizeof *s->acc);
    s->rgba = px_malloc((size_t)w * h * 4);
    if (!s->edge || !s->next || !s->head || !s->acc || !s->rgba) { px_free(s->rgba); px_svg_close(s); return NULL; }
    memset(s->head, 255, h * 2);
    edges_clear(s);
    return s;
}
uint8_t *px_svg_points(px_svg_t *s) { return s->rgba; }

void px_svg_close(px_svg_t *s)
{
    if (!s) return;
    px_free(s->edge); px_free(s->next); px_free(s->head); px_free(s->acc); px_free(s->mask); px_free(s->ids);
    px_free(s);
}
