/* PicoMEM secure page helper : JPEG (also progressive), PNG and SVG to GIF, by small steps, see proxy_image.h
   The large pictures are made smaller while they are decoded : there is memory for about 160000 points. */
#include "proxy_image.h"
#include "proxy_svg.h"
#include <string.h>

#ifndef FILE_MAX
#define FILE_MAX   (400u * 1024u)
#endif
#define FILE_FIRST (64u * 1024u)
#ifndef SLIDE_CAP
#define SLIDE_CAP  (224u * 1024u)         // Larger JPEG files : read while they come in, what was used makes room
#endif
#define OUT_W      640u
#define OUT_POINTS 160000u
#define SIDE_MAX   12000u
#define SVG_MAX    (128u * 1024u)
#define SVG_POINTS 60000u                 // 4 bytes for each
#define CLEAR      0x8000u                // Point without colour
#define NCOL       255u                   // The colour 255 is for the transparent points
#define HASH       5003u
#define RUN_MAX    1000u                  // MicroWeb stops with an error above 1023 points in one code

enum { P_HEAD, P_WAIT, P_INIT, P_DECODE, P_FINISH, P_COUNT, P_BOXES, P_TABLE, P_GIF, P_DONE, P_BAD };

typedef struct { uint16_t fast[512]; int32_t max[18]; int32_t delta[17]; uint8_t val[256]; } huff_t;
typedef struct {
    uint8_t id, h, v, tq, td, ta;
    int32_t pred;
    uint32_t bw, bh, pw;                  // Blocks of the component, blocks by line in memory
    uint8_t *coef, *plane;
    uint32_t block;                       // Bytes of a block in coef
    bool plain;                           // Progressive : only the first number of each block is kept, 2 bytes
} comp_t;
typedef struct {
    uint16_t qt[4][64];                   // Zigzag order
    huff_t dc[4], ac[4];
    comp_t c[3];
    uint8_t nc, hmax, vmax, N, scan_n, scan[3], ss, se, ah, al, adobe;
    bool progressive, rgb, scanning, eoi;
    uint32_t mcux, mcuy, row, restart, togo, eobrun, block_size, pos, bits, scans, zero_at, need;
    int nbits;
    int16_t cosn[8][8];                   // [x][u]
} jpeg_t;
typedef struct {
    uint8_t depth, type, lace, ch, bpp, pass;
    uint32_t raw, y, ph, pw, plen, pend;  // Bytes by line, line, size of the pass, input chunk
    uint8_t *line, *prev;
    uint32_t *sum;
    uint8_t pal[768], alpha[256];
    bool key; uint16_t kr, kg, kb;
    // Inflate
    uint32_t bits, wat, left, copy, dist;
    int nbits;
    uint8_t mode;                         // 0 : block head, 1 : stored, 2 : codes, 3 : end, 4 : error
    bool last;
    uint16_t lc[16], ls[288], dc[16], ds[32];
    uint8_t win[32768];
} png_t;
typedef struct { uint8_t lo[3], hi[3]; uint32_t n; } box_t;

struct px_img {
    uint8_t *file; uint32_t n, cap, pos, length;            // length : 0 if the server did not say it
    uint8_t st, kind;                     // kind : 1 JPEG, 2 PNG, 3 SVG
    uint32_t fw, fh, tw, th;              // What the browser asked for, and the size of the answer. fw 0 : ow and oh
    bool end, slide, ready, head_read, clear, blank, look, solid, points, exact;
    uint32_t back;
    uint32_t w, h, ow, oh, div, at, y;
    uint16_t *pix;
    jpeg_t *j; png_t *g; px_svg_t *s;
    union { uint16_t hist[32768]; struct { uint32_t key[HASH]; uint16_t code[HASH]; } z; } *work;
    uint8_t *lut;
    box_t box[NCOL]; uint32_t boxes;
    uint8_t pal[768];
    uint32_t run, next, zbits; int32_t prefix; int znb, zsize; uint8_t gst; uint32_t blk_n; uint8_t blk[256];
};

static const uint8_t zz[64] = { 0,1,8,16,9,2,3,10,17,24,32,25,18,11,4,5,12,19,26,33,40,48,41,34,27,20,13,6,7,14,21,28,35,42,49,56,57,50,43,36,29,22,15,23,30,37,44,51,58,59,52,45,38,31,39,46,53,60,61,54,47,55,62,63 };

static uint32_t be16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t be32(const uint8_t *p) { return be16(p) << 16 | be16(p + 2); }
static uint8_t clamp8(int32_t v) { return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v; }
static uint16_t rgb555(uint32_t r, uint32_t g, uint32_t b) { return (uint16_t)((r >> 3) << 10 | (g >> 3) << 5 | b >> 3); }

// ---- JPEG ----

static bool jpeg_size(px_img_t *p, int *more)      // Finds the size. more : the data does not go so far yet
{
    uint32_t i = 2;
    *more = 0;
    for (;;) {
        while (i < p->n && p->file[i] == 0xFF && i + 1 < p->n && p->file[i + 1] == 0xFF) i++;
        if (i + 9 > p->n) { *more = 1; return false; }
        if (p->file[i] != 0xFF) return false;
        const uint8_t m = p->file[i + 1];
        if (m == 0xC0 || m == 0xC1 || m == 0xC2) {
            if (p->file[i + 4] != 8) return false;
            const uint32_t nc = i + 10 <= p->n ? p->file[i + 9] : 0;
            if (i + 10 + 3 * nc > p->n || !nc) { *more = 1; return false; }
            if (nc != 1 && nc != 3) return false;
            p->h = be16(p->file + i + 5); p->w = be16(p->file + i + 7);
            jpeg_t *j = p->j;
            j->progressive = m == 0xC2; j->nc = (uint8_t)nc;
            for (uint32_t k = 0; k < nc; k++) {
                const uint8_t *q = p->file + i + 10 + 3 * k;
                comp_t *c = &j->c[k];
                c->id = q[0]; c->h = q[1] >> 4; c->v = q[1] & 15; c->tq = q[2];
                if (!c->h || !c->v || c->h > 4 || c->v > 4 || c->tq > 3) return false;
                if (nc == 1) c->h = c->v = 1;
                if (c->h > j->hmax) j->hmax = c->h;
                if (c->v > j->vmax) j->vmax = c->v;
            }
            return p->w && p->h && p->w <= SIDE_MAX && p->h <= SIDE_MAX;
        }
        if (m == 0xDA || m == 0xD9 || (m >= 0xC3 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC)) return false;
        const uint32_t l = be16(p->file + i + 2);
        if (l < 2) return false;
        i += 2 + l;
    }
}

static const int16_t cos_t[8] = { 8192, 8035, 7568, 6811, 5793, 4551, 3135, 1598 };       // cos(k pi / 16) * 8192
static int32_t cos16(uint32_t k) { k &= 31; if (k > 16) k = 32 - k; return k == 8 ? 0 : k < 8 ? cos_t[k] : -cos_t[16 - k]; }

static bool jpeg_memory(px_img_t *p, uint32_t N, bool plain)      // plain : the colours of a progressive one without details
{
    jpeg_t *j = p->j;
    j->N = (uint8_t)N;
    j->mcux = (p->w + 8u * j->hmax - 1) / (8u * j->hmax);
    j->mcuy = (p->h + 8u * j->vmax - 1) / (8u * j->vmax);
    j->block_size = 8 + N * N * 2;
    for (uint32_t x = 0; x < N; x++) for (uint32_t u = 0; u < N; u++) j->cosn[x][u] = (int16_t)(u ? cos16((2 * x + 1) * u * (8 / N)) / 2 : 2896);
    for (int i = 0; i < j->nc; i++) {
        comp_t *c = &j->c[i];
        const uint32_t cw = (p->w * c->h + j->hmax - 1) / j->hmax, ch = (p->h * c->v + j->vmax - 1) / j->vmax;
        c->bw = (cw + 7) / 8; c->bh = (ch + 7) / 8; c->pw = j->mcux * c->h;
        c->plain = j->progressive && (N == 1 || (plain && i)); c->block = c->plain ? 2 : j->block_size;
        c->plane = px_malloc((size_t)c->pw * N * N * c->v);
        if (!c->plane) return false;
        if (j->progressive && !(c->coef = px_malloc((size_t)c->pw * j->mcuy * c->v * c->block))) return false;
    }
    return true;
}
static void jpeg_free_planes(jpeg_t *j) { for (int i = 0; i < 3; i++) { px_free(j->c[i].plane); px_free(j->c[i].coef); j->c[i].plane = j->c[i].coef = NULL; } }

static void huff_make(huff_t *h, const uint8_t *count, const uint8_t *val, uint32_t n)
{
    memset(h, 0, sizeof *h);
    memcpy(h->val, val, n);
    int32_t code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        h->delta[l] = k - code;
        for (int i = 0; i < count[l - 1]; i++, k++, code++)
            if (l <= 9 && code < 1 << l) for (int32_t f = code << (9 - l); f < (code + 1) << (9 - l); f++) h->fast[f] = (uint16_t)(l << 8 | h->val[k]);
        h->max[l] = code << (16 - l);
        code <<= 1;
    }
    h->max[17] = 0x7FFFFFFF;
}

static void fill(px_img_t *p)
{
    jpeg_t *j = p->j;
    while (j->nbits <= 24) {
        uint32_t b = 0;
        if (j->pos < p->n) {
            b = p->file[j->pos];
            if (b != 0xFF) j->pos++;
            else if (j->pos + 1 < p->n && !p->file[j->pos + 1]) j->pos += 2;
            else b = 0;                                      // Marker : zeros until the end of this part
        }
        j->bits |= b << (24 - j->nbits);
        j->nbits += 8;
    }
}
static uint32_t get(px_img_t *p, uint32_t n)
{
    jpeg_t *j = p->j;
    if (!n) return 0;
    if (j->nbits < (int)n) fill(p);
    const uint32_t v = j->bits >> (32 - n);
    j->bits <<= n; j->nbits -= (int)n;
    return v;
}
static uint32_t symbol(px_img_t *p, const huff_t *h)
{
    jpeg_t *j = p->j;
    if (j->nbits < 16) fill(p);
    const uint32_t f = h->fast[j->bits >> 23];
    if (f) { j->bits <<= f >> 8; j->nbits -= (int)(f >> 8); return f & 255; }
    const int32_t t = (int32_t)(j->bits >> 16);
    int l = 1;
    while (l <= 16 && t >= h->max[l]) l++;
    if (l > 16) { j->bits <<= 16; j->nbits -= 16; return 0; }
    const int32_t k = (int32_t)(j->bits >> (32 - l)) + h->delta[l];
    j->bits <<= l; j->nbits -= l;
    return h->val[k & 255];
}
static int32_t extend(px_img_t *p, uint32_t s)
{
    if (!s) return 0;
    if (s > 15) s = 15;
    const int32_t v = (int32_t)get(p, s);
    return v < 1 << (s - 1) ? v - (1 << s) + 1 : v;
}

// A block in memory : 1 bit for each coefficient that is not 0, then only the N x N ones that are drawn
static void coef_set(jpeg_t *j, uint8_t *b, uint32_t k, int32_t v)
{
    const uint32_t z = zz[k], u = z & 7, y = z >> 3;
    b[k >> 3] |= (uint8_t)(1 << (k & 7));
    if (u < j->N && y < j->N) ((int16_t *)(void *)(b + 8))[y * j->N + u] = (int16_t)v;
}
static void coef_refine(jpeg_t *j, uint8_t *b, uint32_t k, int32_t bit)
{
    const uint32_t z = zz[k], u = z & 7, y = z >> 3;
    if (u >= j->N || y >= j->N) return;
    int16_t *c = (int16_t *)(void *)(b + 8) + y * j->N + u;
    if (!((*c < 0 ? -*c : *c) & bit)) *c = (int16_t)(*c + (*c < 0 ? -bit : bit));
}
static bool coef_is(const uint8_t *b, uint32_t k) { return b[k >> 3] >> (k & 7) & 1; }

static void block_baseline(px_img_t *p, comp_t *c, int16_t *f)         // f : N x N, multiplied
{
    jpeg_t *j = p->j;
    const uint32_t N = j->N;
    const uint16_t *q = j->qt[c->tq];
    memset(f, 0, N * N * 2);
    c->pred += extend(p, symbol(p, &j->dc[c->td]));
    int32_t v = c->pred * (int32_t)q[0];
    f[0] = (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v);
    for (uint32_t k = 1; k < 64; k++) {
        const uint32_t rs = symbol(p, &j->ac[c->ta]), s = rs & 15;
        if (!s) { if (rs != 0xF0) break; k += 15; continue; }
        k += rs >> 4;
        v = extend(p, s);
        if (k > 63) break;
        const uint32_t z = zz[k], u = z & 7, y = z >> 3;
        if (u < N && y < N) { v *= q[k]; f[y * N + u] = (int16_t)(v > 32767 ? 32767 : v < -32767 ? -32767 : v); }
    }
}

static void block_progressive(px_img_t *p, comp_t *c, uint8_t *b)
{
    jpeg_t *j = p->j;
    const int32_t bit = 1 << j->al;
    if (!j->ss) {
        int16_t *dc = (int16_t *)(void *)(b + (c->plain ? 0 : 8));
        if (!j->ah) { c->pred += extend(p, symbol(p, &j->dc[c->td])); *dc = (int16_t)(c->pred * bit); }
        else if (get(p, 1)) *dc = (int16_t)(*dc | bit);
        return;
    }
    const huff_t *h = &j->ac[c->ta];
    uint32_t k = j->ss;
    if (!j->ah) {
        if (j->eobrun) { j->eobrun--; return; }
        for (; k <= j->se; k++) {
            const uint32_t rs = symbol(p, h), r = rs >> 4, s = rs & 15;
            if (s) { k += r; const int32_t v = extend(p, s); if (k > j->se) return; coef_set(j, b, k, v * bit); }
            else if (r == 15) k += 15;
            else { j->eobrun = (1u << r) - 1 + get(p, r); return; }
        }
        return;
    }
    if (!j->eobrun) for (; k <= j->se; k++) {
        const uint32_t rs = symbol(p, h);
        int32_t r = (int32_t)(rs >> 4), v = 0;
        if (rs & 15) v = get(p, 1) ? bit : -bit;
        else if (r != 15) { j->eobrun = (1u << r) + get(p, (uint32_t)r); break; }
        for (; k <= j->se; k++) {
            if (coef_is(b, k)) { if (get(p, 1)) coef_refine(j, b, k, bit); }
            else if (--r < 0) break;
        }
        if (v && k <= j->se) coef_set(j, b, k, v);
    }
    if (j->eobrun) {
        for (; k <= j->se; k++) if (coef_is(b, k) && get(p, 1)) coef_refine(j, b, k, bit);
        j->eobrun--;
    }
}

static void draw_block(const jpeg_t *j, const int16_t *f, uint8_t *out, uint32_t pitch)
{
    const uint32_t N = j->N;
    int32_t t[64];
    if (N == 1) { *out = clamp8(((f[0] + 4) >> 3) + 128); return; }
    for (uint32_t u = 0; u < N; u++) {
        bool ac = false;
        for (uint32_t y = 1; y < N; y++) if (f[y * N + u]) { ac = true; break; }
        for (uint32_t y = 0; y < N; y++) {
            if (!ac && y) { t[y * N + u] = t[u]; continue; }
            int32_t s = 0;
            for (uint32_t v = 0; v < N; v++) s += f[v * N + u] * j->cosn[y][v];
            s = (s + 512) >> 10;
            t[y * N + u] = s > 32767 ? 32767 : s < -32767 ? -32767 : s;
        }
    }
    for (uint32_t y = 0; y < N; y++, out += pitch)
        for (uint32_t x = 0; x < N; x++) {
            int32_t s = 0;
            for (uint32_t u = 0; u < N; u++) s += t[y * N + u] * j->cosn[x][u];
            out[x] = clamp8(((s + 32768) >> 16) + 128);
        }
}

static void jpeg_lines(px_img_t *p, uint32_t row)          // The planes hold one line of units
{
    jpeg_t *j = p->j;
    const uint32_t N = j->N, y0 = row * N * j->vmax;
    for (uint32_t k = 0; k < N * j->vmax && y0 + k < p->oh; k++) {
        uint16_t *d = p->pix + (size_t)(y0 + k) * p->ow;
        const uint8_t *s[3];
        for (int i = 0; i < j->nc; i++) s[i] = j->c[i].plane + (size_t)(k * j->c[i].v / j->vmax) * j->c[i].pw * N;
        if (j->nc == 1) { for (uint32_t x = 0; x < p->ow; x++) d[x] = rgb555(s[0][x], s[0][x], s[0][x]); continue; }
        for (uint32_t x = 0; x < p->ow; x++) {
            const int32_t a = s[0][x * j->c[0].h / j->hmax], b = s[1][x * j->c[1].h / j->hmax], c = s[2][x * j->c[2].h / j->hmax];
            if (j->rgb) { d[x] = rgb555((uint32_t)a, (uint32_t)b, (uint32_t)c); continue; }
            const int32_t cb = b - 128, cr = c - 128;
            d[x] = rgb555(clamp8(a + ((91881 * cr + 32768) >> 16)), clamp8(a - ((22554 * cb + 46802 * cr + 32768) >> 16)), clamp8(a + ((116130 * cb + 32768) >> 16)));
        }
    }
}

static bool jpeg_marker(px_img_t *p)          // Up to the next scan. False : can't be used
{
    jpeg_t *j = p->j;
    for (;;) {
        while (j->pos + 1 < p->n && !(p->file[j->pos] == 0xFF && p->file[j->pos + 1] && p->file[j->pos + 1] != 0xFF)) j->pos++;
        if (j->pos + 4 > p->n || p->file[j->pos + 1] == 0xD9) { j->eoi = true; return true; }
        const uint8_t m = p->file[j->pos + 1];
        if (m >= 0xD0 && m <= 0xD8) { j->pos += 2; continue; }
        const uint32_t l = be16(p->file + j->pos + 2);
        if (l < 2 || j->pos + 2 + l > p->n) { j->eoi = true; return true; }
        const uint8_t *b = p->file + j->pos + 4, *e = p->file + j->pos + 2 + l;
        j->pos += 2 + l;
        if (m == 0xDB) while (b < e) {
            const uint32_t t = *b & 15, wide = *b >> 4; b++;
            if (t > 3 || b + (wide ? 128 : 64) > e) return false;
            for (int i = 0; i < 64; i++, b += wide ? 2 : 1) j->qt[t][i] = (uint16_t)(wide ? be16(b) : *b);
        } else if (m == 0xC4) while (b + 17 <= e) {
            const uint32_t t = *b & 15, ac = *b >> 4;
            uint32_t n = 0;
            for (int i = 1; i <= 16; i++) n += b[i];
            if (t > 3 || ac > 1 || n > 256 || b + 17 + n > e) return false;
            huff_make(ac ? &j->ac[t] : &j->dc[t], b + 1, b + 17, n);
            b += 17 + n;
        } else if (m == 0xDD) { if (l >= 4) j->restart = be16(b); }
        else if (m == 0xEE) { if (l >= 14 && !memcmp(b, "Adobe", 5)) { j->adobe = 1; j->rgb = b[11] == 0 && j->nc == 3; } }
        else if (m == 0xDA) {
            j->scan_n = b[0];
            if (!j->scan_n || j->scan_n > j->nc || l < 6u + 2 * j->scan_n) return false;
            for (int i = 0; i < j->scan_n; i++) {
                int k = 0;
                while (k < j->nc && j->c[k].id != b[1 + 2 * i]) k++;
                if (k == j->nc) return false;
                j->scan[i] = (uint8_t)k;
                j->c[k].td = b[2 + 2 * i] >> 4; j->c[k].ta = b[2 + 2 * i] & 15; j->c[k].pred = 0;
                if (j->c[k].td > 3 || j->c[k].ta > 3) return false;
            }
            b += 1 + 2 * j->scan_n;
            j->ss = b[0]; j->se = b[1]; j->ah = b[2] >> 4; j->al = b[2] & 15;
            if (j->progressive) { if (j->ss > 63 || j->se > 63 || j->se < j->ss || j->al > 13 || (j->ss && j->scan_n != 1) || (!j->ss && j->se)) return false; }
            else if (j->scan_n != j->nc) return false;
            if (++j->scans > 100) return false;
            if (j->ss && j->c[j->scan[0]].plain) continue;             // Nobody needs these details
            j->bits = 0; j->nbits = 0; j->eobrun = 0; j->togo = j->restart; j->row = 0;
            j->scanning = true;
            return true;
        }
    }
}

static void unit_end(px_img_t *p)
{
    jpeg_t *j = p->j;
    if (!j->restart || --j->togo) return;
    j->togo = j->restart; j->bits = 0; j->nbits = 0; j->eobrun = 0;
    for (int i = 0; i < 3; i++) j->c[i].pred = 0;
    while (j->pos + 1 < p->n && !(p->file[j->pos] == 0xFF && p->file[j->pos + 1] && p->file[j->pos + 1] != 0xFF)) j->pos++;
    if (j->pos + 1 < p->n && p->file[j->pos + 1] >= 0xD0 && p->file[j->pos + 1] <= 0xD7) j->pos += 2;
}

static int jpeg_step(px_img_t *p)             // 1 : more, 2 : ready, 0 : more of the file is needed, -1 : error
{
    jpeg_t *j = p->j;
    const uint32_t N = j->N;
    if (j->progressive && j->zero_at < j->mcuy) {            // The memory starts with anything
        for (int i = 0; i < j->nc; i++) { comp_t *c = &j->c[i]; const size_t l = (size_t)c->pw * c->v * c->block; memset(c->coef + l * j->zero_at, 0, l); }
        j->zero_at++;
        return 1;
    }
    if (p->slide && !p->end && !j->eoi && p->n - j->pos < j->need) return 0;
    if (!j->scanning) {
        if (!j->eoi) { if (!jpeg_marker(p)) return -1; if (!j->eoi) return 1; }
        if (!j->progressive || !j->scans) return j->row && j->scans ? 2 : -1;
        if (j->row >= j->mcuy) return 2;                     // All the scans were read : draw
        for (int i = 0; i < j->nc; i++) {
            comp_t *c = &j->c[i];
            const uint16_t *q = j->qt[c->tq];
            for (uint32_t v = 0; v < c->v; v++) for (uint32_t x = 0; x < c->pw; x++) {
                const int16_t *b = (const int16_t *)(const void *)(c->coef + ((size_t)(j->row * c->v + v) * c->pw + x) * c->block + (c->plain ? 0 : 8));
                int16_t f[64];
                memset(f, 0, sizeof f);
                for (uint32_t k = 0; k < (c->plain ? 1u : 64u); k++) {
                    const uint32_t z = zz[k], u = z & 7, y = z >> 3;
                    if (u >= N || y >= N || !b[y * N + u]) continue;
                    const int32_t m = b[y * N + u] * (int32_t)q[k];
                    f[y * N + u] = (int16_t)(m > 32767 ? 32767 : m < -32767 ? -32767 : m);
                }
                draw_block(j, f, c->plane + (size_t)v * N * c->pw * N + x * N, c->pw * N);
            }
        }
        jpeg_lines(p, j->row++);
        return 1;
    }
    if (j->progressive && j->scan_n == 1) {                  // Alone : only its real blocks
        comp_t *c = &j->c[j->scan[0]];
        for (uint32_t x = 0; x < c->bw; x++) { block_progressive(p, c, c->coef + ((size_t)j->row * c->pw + x) * c->block); unit_end(p); }
        if (++j->row >= c->bh) { j->scanning = false; j->row = 0; }
        return 1;
    }
    for (uint32_t m = 0; m < j->mcux; m++) {
        for (int i = 0; i < j->scan_n; i++) {
            comp_t *c = &j->c[j->scan[i]];
            for (uint32_t v = 0; v < c->v; v++) for (uint32_t h = 0; h < c->h; h++) {
                if (j->progressive) { block_progressive(p, c, c->coef + ((size_t)(j->row * c->v + v) * c->pw + m * c->h + h) * c->block); continue; }
                int16_t f[64];
                block_baseline(p, c, f);
                draw_block(j, f, c->plane + (size_t)v * N * c->pw * N + (m * c->h + h) * N, c->pw * N);
            }
        }
        unit_end(p);
    }
    if (!j->progressive) jpeg_lines(p, j->row);
    if (++j->row >= j->mcuy) { j->scanning = false; if (j->progressive) j->row = 0; else return 2; }
    return 1;
}

// ---- PNG ----

static bool png_size(px_img_t *p, int *more)
{
    *more = p->n < 33;
    if (*more) return false;
    png_t *g = p->g;
    const uint8_t *b = p->file + 16;
    p->w = be32(b); p->h = be32(b + 4);
    g->depth = b[8]; g->type = b[9]; g->lace = b[12];
    if (memcmp(p->file + 12, "IHDR", 4) || !p->w || !p->h || p->w > SIDE_MAX || p->h > SIDE_MAX || b[10] || b[11] || g->lace > 1) return false;
    const uint8_t d = g->depth;
    if (g->type == 0) g->ch = 1; else if (g->type == 2) g->ch = 3; else if (g->type == 3) g->ch = 1; else if (g->type == 4) g->ch = 2; else if (g->type == 6) g->ch = 4; else return false;
    if (!(d == 8 || (d == 16 && g->type != 3) || ((d == 1 || d == 2 || d == 4) && (g->type == 0 || g->type == 3)))) return false;
    g->bpp = (uint8_t)((g->ch * d + 7) / 8);
    return true;
}

static int byte_in(px_img_t *p)               // Next byte of the IDAT parts, -1 : end
{
    png_t *g = p->g;
    while (!g->plen) {
        const uint32_t i = g->pend;
        if (i + 12 > p->n || memcmp(p->file + i + 4, "IDAT", 4)) return -1;
        g->plen = be32(p->file + i);
        if (g->plen > p->n - i - 8) g->plen = p->n - i - 8;
        p->pos = i + 8;
        g->pend = p->pos + g->plen + 4;
    }
    g->plen--;
    return p->file[p->pos++];
}
static uint32_t bits(px_img_t *p, int n)
{
    png_t *g = p->g;
    while (g->nbits < n) {
        const int c = byte_in(p);
        if (c < 0) { g->mode = 4; return 0; }
        g->bits |= (uint32_t)c << g->nbits; g->nbits += 8;
    }
    const uint32_t v = g->bits & ((1u << n) - 1);
    g->bits >>= n; g->nbits -= n;
    return v;
}
static void codes_make(uint16_t *count, uint16_t *sym, const uint8_t *len, uint32_t n)
{
    uint16_t at[16];
    memset(count, 0, 32);
    for (uint32_t i = 0; i < n; i++) count[len[i]]++;
    count[0] = 0;
    at[1] = 0;
    for (int l = 1; l < 15; l++) at[l + 1] = (uint16_t)(at[l] + count[l]);
    for (uint32_t i = 0; i < n; i++) if (len[i]) sym[at[len[i]]++] = (uint16_t)i;
}
static int code_get(px_img_t *p, const uint16_t *count, const uint16_t *sym)
{
    int32_t code = 0, first = 0, at = 0;
    for (int l = 1; l <= 15; l++) {
        code |= (int32_t)bits(p, 1);
        const int32_t c = count[l];
        if (code - c < first) return sym[at + code - first];
        at += c; first = (first + c) << 1; code <<= 1;
        if (p->g->mode == 4) return -1;
    }
    p->g->mode = 4;
    return -1;
}
static void inflate_block(px_img_t *p)
{
    png_t *g = p->g;
    if (g->last) { g->mode = 3; return; }
    g->last = bits(p, 1);
    const uint32_t t = bits(p, 2);
    if (g->mode == 4) return;
    if (t == 0) {
        g->bits >>= g->nbits & 7; g->nbits &= ~7;
        const uint32_t n = bits(p, 16), c = bits(p, 16);
        if (g->mode == 4 || (n ^ c) != 0xFFFF) { g->mode = 4; return; }
        g->left = n; g->mode = 1;
        return;
    }
    if (t == 3) { g->mode = 4; return; }
    uint8_t len[320];
    uint32_t nl = 288, nd = 32;
    if (t == 1) { memset(len, 8, 144); memset(len + 144, 9, 112); memset(len + 256, 7, 24); memset(len + 280, 8, 8); memset(len + 288, 5, 32); }
    else {
        static const uint8_t order[19] = { 16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15 };
        nl = bits(p, 5) + 257; nd = bits(p, 5) + 1;
        const uint32_t nc = bits(p, 4) + 4;
        if (nl > 286 || nd > 30) { g->mode = 4; return; }
        memset(len, 0, 19);
        for (uint32_t i = 0; i < nc; i++) len[order[i]] = (uint8_t)bits(p, 3);
        codes_make(g->lc, g->ls, len, 19);
        for (uint32_t i = 0; i < nl + nd; ) {
            const int s = code_get(p, g->lc, g->ls);
            if (s < 0 || g->mode == 4) { g->mode = 4; return; }
            if (s < 16) { len[i++] = (uint8_t)s; continue; }
            uint8_t v = 0;
            if (s == 16) { if (!i) { g->mode = 4; return; } v = len[i - 1]; }
            uint32_t r = s == 16 ? 3 + bits(p, 2) : s == 17 ? 3 + bits(p, 3) : 11 + bits(p, 7);
            if (i + r > nl + nd) { g->mode = 4; return; }
            while (r--) len[i++] = v;
        }
    }
    codes_make(g->lc, g->ls, len, nl);
    codes_make(g->dc, g->ds, len + nl, nd);
    g->mode = 2;
}
static uint32_t inflate_read(px_img_t *p, uint8_t *out, uint32_t n)
{
    static const uint16_t lb[29] = { 3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258 };
    static const uint8_t  le[29] = { 0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0 };
    static const uint16_t db[30] = { 1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577 };
    static const uint8_t  de[30] = { 0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13 };
    png_t *g = p->g;
    uint32_t o = 0, blocks = 0;
    while (o < n) {
        uint8_t c;
        if (g->copy) { c = g->win[(g->wat - g->dist) & 32767]; g->copy--; }
        else if (g->mode == 0) { if (++blocks > 64) { g->mode = 4; break; } inflate_block(p); continue; }    // Empty blocks without end would stop everything else
        else if (g->mode == 1) { if (!g->left) { g->mode = 0; continue; } g->left--; c = (uint8_t)bits(p, 8); if (g->mode == 4) break; }
        else if (g->mode == 2) {
            const int s = code_get(p, g->lc, g->ls);
            if (s < 0 || g->mode == 4) { g->mode = 4; break; }
            if (s == 256) { g->mode = 0; continue; }
            if (s > 285) { g->mode = 4; break; }
            if (s > 256) {
                g->copy = lb[s - 257] + bits(p, le[s - 257]);
                const int d = code_get(p, g->dc, g->ds);
                if (d < 0 || d > 29) { g->mode = 4; g->copy = 0; break; }
                g->dist = db[d] + bits(p, de[d]);
                if (g->mode == 4) { g->copy = 0; break; }
                continue;
            }
            c = (uint8_t)s;
        } else break;
        g->win[g->wat++ & 32767] = c;
        out[o++] = c;
    }
    return o;
}

static const uint8_t lace[7][4] = { { 0,0,8,8 }, { 4,0,8,8 }, { 0,4,4,8 }, { 2,0,4,4 }, { 0,2,2,4 }, { 1,0,2,2 }, { 0,1,1,2 } };

static void png_pass(px_img_t *p)             // Size of this pass, the empty ones are not in the file
{
    png_t *g = p->g;
    g->y = 0;
    if (!g->lace) { g->pw = p->w; g->ph = p->h; }
    else for (; g->pass < 7; g->pass++) {
        const uint8_t *l = lace[g->pass];
        g->pw = p->w > l[0] ? (p->w - l[0] + l[2] - 1) / l[2] : 0;
        g->ph = p->h > l[1] ? (p->h - l[1] + l[3] - 1) / l[3] : 0;
        if (g->pw && g->ph) break;
    }
    g->raw = (g->pw * g->ch * g->depth + 7) / 8;
    memset(g->prev, 0, g->raw);
}

static bool png_init(px_img_t *p)
{
    png_t *g = p->g;
    uint32_t i = 33;
    memset(g->alpha, 255, sizeof g->alpha);
    for (;;) {
        if (i + 12 > p->n) return false;
        const uint32_t l = be32(p->file + i);
        const uint8_t *t = p->file + i + 4, *b = t + 4;
        if (!memcmp(t, "IDAT", 4)) break;
        if (l > p->n - i - 12) return false;
        if (!memcmp(t, "PLTE", 4)) memcpy(g->pal, b, l < 768 ? l : 768);
        else if (!memcmp(t, "tRNS", 4)) {
            if (g->type == 3) memcpy(g->alpha, b, l < 256 ? l : 256);
            else if (g->type == 0 && l >= 2) { g->key = true; g->kr = g->kg = g->kb = (uint16_t)be16(b); }
            else if (g->type == 2 && l >= 6) { g->key = true; g->kr = (uint16_t)be16(b); g->kg = (uint16_t)be16(b + 2); g->kb = (uint16_t)be16(b + 4); }
        }
        i += 12 + l;
    }
    g->pend = i;
    const uint32_t cmf = bits(p, 8), flg = bits(p, 8);
    if (g->mode == 4 || (cmf & 15) != 8 || (cmf << 8 | flg) % 31 || flg & 32) return false;
    png_pass(p);
    return true;
}

static void unfilter(uint8_t f, uint8_t *c, const uint8_t *u, uint32_t n, uint32_t bpp)
{
    for (uint32_t i = 0; i < n; i++) {
        const int32_t a = i >= bpp ? c[i - bpp] : 0, b = u[i], d = i >= bpp ? u[i - bpp] : 0;
        int32_t v = 0;
        if (f == 1) v = a;
        else if (f == 2) v = b;
        else if (f == 3) v = (a + b) >> 1;
        else if (f == 4) {
            const int32_t e = a + b - d, pa = e > a ? e - a : a - e, pb = e > b ? e - b : b - e, pc = e > d ? e - d : d - e;
            v = pa <= pb && pa <= pc ? a : pb <= pc ? b : d;
        }
        c[i] = (uint8_t)(c[i] + v);
    }
}

static uint16_t blend(uint32_t r, uint32_t g, uint32_t b, uint32_t a)
{
    if (a < 128) return CLEAR;
    const uint32_t w = 255 * (255 - a);
    return rgb555((r * a + w) / 255, (g * a + w) / 255, (b * a + w) / 255);
}

static void png_line(px_img_t *p)
{
    png_t *g = p->g;
    const uint8_t *s = g->line + 1;
    const uint32_t D = p->div, y = g->lace ? lace[g->pass][1] + g->y * lace[g->pass][3] : g->y;
    for (uint32_t x = 0; x < g->pw; x++) {
        uint32_t v[4] = { 0, 0, 0, 255 }, k[3] = { 0, 0, 0 };
        if (g->depth == 8) for (int i = 0; i < g->ch; i++) { v[i] = s[x * g->ch + (uint32_t)i]; if (i < 3) k[i] = v[i]; }
        else if (g->depth == 16) for (int i = 0; i < g->ch; i++) { const uint32_t e = be16(s + (x * g->ch + (uint32_t)i) * 2); v[i] = e >> 8; if (i < 3) k[i] = e; }
        else { k[0] = s[x * g->depth / 8] >> (8 - g->depth - x * g->depth % 8) & ((1u << g->depth) - 1); v[0] = g->type == 3 ? k[0] : k[0] * 255 / ((1u << g->depth) - 1); }
        if (g->type == 3) { const uint32_t e = v[0]; v[0] = g->pal[e * 3]; v[1] = g->pal[e * 3 + 1]; v[2] = g->pal[e * 3 + 2]; v[3] = g->alpha[e]; }
        else if (g->ch < 3) {
            v[3] = g->ch == 2 ? v[1] : g->key && k[0] == g->kr ? 0 : 255;
            v[1] = v[2] = v[0];
        } else if (g->key && k[0] == g->kr && k[1] == g->kg && k[2] == g->kb) v[3] = 0;
        if (g->lace) {                                       // The points come in disorder : one of D x D is enough
            const uint32_t fx = lace[g->pass][0] + x * lace[g->pass][2];
            if (!(fx % D) && !(y % D)) p->pix[(size_t)(y / D) * p->ow + fx / D] = blend(v[0], v[1], v[2], v[3]);
        } else if (D == 1) p->pix[(size_t)y * p->ow + x] = blend(v[0], v[1], v[2], v[3]);
        else { uint32_t *q = g->sum + x / D * 5; q[0] += v[0] * v[3]; q[1] += v[1] * v[3]; q[2] += v[2] * v[3]; q[3] += v[3]; q[4]++; }
    }
    if (!g->lace && D > 1 && (y % D == D - 1 || y == p->h - 1)) {
        for (uint32_t x = 0; x < p->ow; x++) {
            const uint32_t *q = g->sum + x * 5, a = q[3] ? q[3] : 1;
            p->pix[(size_t)(y / D) * p->ow + x] = blend(q[0] / a, q[1] / a, q[2] / a, q[3] / q[4]);
        }
        memset(g->sum, 0, p->ow * 20);
    }
}

static int png_step(px_img_t *p)
{
    png_t *g = p->g;
    for (uint32_t work = 0; work < 4000; ) {
        if (g->y >= g->ph) { if (!g->lace) return 2; g->pass++; png_pass(p); if (g->pass >= 7) return 2; }
        if (inflate_read(p, g->line, g->raw + 1) < g->raw + 1) return g->y || g->pass ? 2 : -1;      // Cut : what there is
        unfilter(g->line[0], g->line + 1, g->prev, g->raw, g->bpp);
        png_line(p);
        memcpy(g->prev, g->line + 1, g->raw);
        g->y++;
        work += g->raw + 200;
    }
    return 1;
}

// ---- Size and memory ----

// The size on the screen. As ImageNode::LimitSize of MicroWeb
static bool target(px_img_t *p, uint32_t w, uint32_t h)
{
    if (!p->fw) return true;
    if (p->exact) { w = p->fw; h = p->fh; }
    else {
        if (!w) w = 1;
        if (!h) h = 1;
        if (w > p->fw) { h = (uint32_t)((uint64_t)h * p->fw / w); w = p->fw; }
        if (h > p->fh && h / 5 <= w / 2) { w = w * p->fh / h; h = p->fh; }
        if (!w) w = 1;
        if (!h) h = 1;
    }
    p->tw = w; p->th = h;
    return w * h <= 2000000u && h < 32000u;
}
static bool fits(px_img_t *p, uint32_t d) { p->ow = (p->w + d - 1) / d; p->oh = (p->h + d - 1) / d; return p->ow <= (p->fw ? 1024u : OUT_W) && p->ow * p->oh <= OUT_POINTS; }

static bool memory_svg(px_img_t *p, float w, float h)
{
    if (!target(p, w < 1 ? 1 : w > 20000 ? 20000 : (uint32_t)(w + 0.5f), h < 1 ? 1 : h > 20000 ? 20000 : (uint32_t)(h + 0.5f))) return false;
    if (!(p->fw ? (p->lut = px_malloc(1024)) != NULL : (p->work = px_malloc(sizeof *p->work)) && (p->lut = px_malloc(32768)))) return false;
    if (p->fw) { w = (float)p->tw; h = (float)p->th; }
    for (uint32_t points = SVG_POINTS; points > 3000; points /= 2) {
        float x = w, y = h;
        if (x > OUT_W) { y *= OUT_W / x; x = OUT_W; }
        if (y > OUT_W) { x *= OUT_W / y; y = OUT_W; }
        for (int k = 0; k < 40 && x * y > (float)points; k++) { x *= 0.93f; y *= 0.93f; }
        p->ow = x < 1 ? 1 : (uint32_t)(x + 0.5f); p->oh = y < 1 ? 1 : (uint32_t)(y + 0.5f);
        if ((p->s = px_svg_open(p->ow, p->oh))) return true;
    }
    return false;
}

static uint32_t bright(uint32_t r, uint32_t g, uint32_t b) { return 54 * r * r + 183 * g * g + 19 * b * b; }     // 0 to 256 * 255 * 255

static bool svg_seen(px_img_t *p)             // Something in it is not like the colour behind it. Each time some lines. False : not ready
{
    const uint32_t old = bright(p->back >> 16 & 255, p->back >> 8 & 255, p->back & 255);
    for (uint32_t n = 0; n < 8000 && p->y < p->oh; p->y++, n += p->ow) {
        const uint8_t *b = px_svg_points(p->s) + (size_t)p->y * p->ow * 4;
        for (uint32_t x = 0; x < p->ow; x++, b += 4) {
            if (b[3] < 160) continue;
            const uint32_t v = bright(b[0], b[1], b[2]) + 832320u, o = old + 832320u;                              // 5 % : like the eye does
            if (v * 2 > o * 3 || o * 2 > v * 3) { p->look = false; p->y = 0; return true; }
        }
    }
    if (p->y < p->oh) return false;
    p->look = false; p->y = 0; p->solid = true;
    p->back = old > 128u * 128u * 256u ? 0x404040u : 0xFFFFFFu;
    return true;
}

static bool svg_points(px_img_t *p)           // 4 bytes for a point become 2, at the same place
{
    if (p->look && !svg_seen(p)) return false;
    const uint32_t br = p->back >> 16 & 255, bg = p->back >> 8 & 255, bb = p->back & 255;
    const uint8_t *b = px_svg_points(p->s) + (size_t)p->y * p->ow * 4;
    uint16_t *d = (uint16_t *)px_svg_points(p->s) + (size_t)p->y * p->ow;
    for (uint32_t n = 0; n < 8000 && p->y < p->oh; p->y++, n += p->ow) for (uint32_t x = 0; x < p->ow; x++, b += 4) {
        const uint32_t w = 255u - b[3];
        *d++ = b[3] < 32 && !p->solid ? CLEAR : rgb555(clamp8((int32_t)(b[0] + w * br / 255)), clamp8((int32_t)(b[1] + w * bg / 255)), clamp8((int32_t)(b[2] + w * bb / 255)));
    }
    return p->y >= p->oh;
}

static bool memory(px_img_t *p)
{
    if (!target(p, p->w, p->h)) return false;
    if (!(p->fw ? (p->lut = px_malloc(1024)) != NULL : (p->work = px_malloc(sizeof *p->work)) && (p->lut = px_malloc(32768)))) return false;
    if (p->kind == 2) {
        png_t *g = p->g;
        const uint32_t raw = (p->w * g->ch * g->depth + 7) / 8;
        if (!(g->line = px_malloc(raw + 1)) || !(g->prev = px_malloc(raw + 1))) return false;
    }
    for (uint32_t d = 1; d <= (p->kind == 1 ? 8u : 32u); d *= 2) {
        if (!fits(p, d)) continue;
        if (p->fw && d < (p->kind == 1 ? 8u : 32u) && p->w / (d * 2) >= p->tw && p->h / (d * 2) >= p->th) continue;      // Still large enough
        p->div = d;
        p->pix = px_malloc((size_t)p->ow * p->oh * 2);
        if (p->pix) {
            if (p->kind == 1) { 
                if (jpeg_memory(p, 8 / d, false)) return true;
                jpeg_free_planes(p->j);
                if (p->j->progressive && p->j->nc > 1 && jpeg_memory(p, 8 / d, true)) return true;
                jpeg_free_planes(p->j);
            }
            else if (d == 1 || (p->g->sum = px_calloc(p->ow, 20))) return true;
        }
        px_free(p->pix); p->pix = NULL;
    }
    return false;
}

static void decoder_free(px_img_t *p)
{
    if (p->j) { jpeg_free_planes(p->j); px_free(p->j); p->j = NULL; }
    if (p->g) { px_free(p->g->line); px_free(p->g->prev); px_free(p->g->sum); px_free(p->g); p->g = NULL; }
    if (p->s) { px_free(px_svg_points(p->s)); px_svg_close(p->s); p->s = NULL; }
    px_free(p->file); p->file = NULL;
}

// ---- Best 255 colours : the box with the most points is cut in two, again and again ----

static uint32_t cell(uint32_t r, uint32_t g, uint32_t b) { return r << 10 | g << 5 | b; }

static void box_fit(px_img_t *p, box_t *x)    // Makes it as small as possible
{
    uint8_t lo[3] = { 31, 31, 31 }, hi[3] = { 0, 0, 0 };
    uint32_t n = 0;
    for (uint32_t r = x->lo[0]; r <= x->hi[0]; r++) for (uint32_t g = x->lo[1]; g <= x->hi[1]; g++) for (uint32_t b = x->lo[2]; b <= x->hi[2]; b++) {
        const uint32_t c = p->work->hist[cell(r, g, b)];
        if (!c) continue;
        n += c;
        if (r < lo[0]) lo[0] = (uint8_t)r; if (r > hi[0]) hi[0] = (uint8_t)r;
        if (g < lo[1]) lo[1] = (uint8_t)g; if (g > hi[1]) hi[1] = (uint8_t)g;
        if (b < lo[2]) lo[2] = (uint8_t)b; if (b > hi[2]) hi[2] = (uint8_t)b;
    }
    x->n = n;
    if (n) { memcpy(x->lo, lo, 3); memcpy(x->hi, hi, 3); }
}

static bool box_cut(px_img_t *p)
{
    uint32_t best = 0, bi = 0;
    if (p->boxes >= NCOL) return false;
    for (uint32_t i = 0; i < p->boxes; i++) {
        const box_t *x = &p->box[i];
        uint32_t side = 0;
        for (int a = 0; a < 3; a++) if ((uint32_t)(x->hi[a] - x->lo[a]) > side) side = (uint32_t)(x->hi[a] - x->lo[a]);
        const uint32_t s = side * (x->n < 1u << 26 ? x->n : 1u << 26);
        if (s > best) { best = s; bi = i; }
    }
    if (!best) return false;
    box_t *x = &p->box[bi], *y = &p->box[p->boxes];
    int a = 1;                                               // The eye sees green best
    if (x->hi[0] - x->lo[0] > x->hi[a] - x->lo[a]) a = 0;
    if (x->hi[2] - x->lo[2] > x->hi[a] - x->lo[a]) a = 2;
    uint32_t sum[32] = { 0 }, k[3];
    for (k[0] = x->lo[0]; k[0] <= x->hi[0]; k[0]++) for (k[1] = x->lo[1]; k[1] <= x->hi[1]; k[1]++) for (k[2] = x->lo[2]; k[2] <= x->hi[2]; k[2]++) sum[k[a]] += p->work->hist[cell(k[0], k[1], k[2])];
    uint32_t c = x->lo[a], t = sum[c];
    while (t < x->n / 2 && c + 1u < x->hi[a]) t += sum[++c];
    *y = *x;
    x->hi[a] = (uint8_t)c; y->lo[a] = (uint8_t)(c + 1);
    p->boxes++;
    box_fit(p, x); box_fit(p, y);
    return true;
}

static void box_colour(px_img_t *p, uint32_t i)
{
    const box_t *x = &p->box[i];
    uint32_t s[3] = { 0, 0, 0 }, n = 0;
    for (uint32_t r = x->lo[0]; r <= x->hi[0]; r++) for (uint32_t g = x->lo[1]; g <= x->hi[1]; g++) for (uint32_t b = x->lo[2]; b <= x->hi[2]; b++) {
        const uint32_t k = cell(r, g, b), c = p->work->hist[k];
        if (!c) continue;
        p->lut[k] = (uint8_t)i;
        s[0] += r * c; s[1] += g * c; s[2] += b * c; n += c;
    }
    for (int a = 0; a < 3; a++) p->pal[i * 3 + (uint32_t)a] = n ? (uint8_t)((s[a] * 255u / 31u + n / 2) / n) : 0;
}

// ---- GIF ----

static void code_out(px_img_t *p, uint32_t code, uint8_t *out, size_t *o)
{
    p->zbits |= code << p->znb; p->znb += p->zsize;
    while (p->znb >= 8) {
        p->blk[p->blk_n++] = (uint8_t)p->zbits; p->zbits >>= 8; p->znb -= 8;
        if (p->blk_n == 255) { out[(*o)++] = 255; memcpy(out + *o, p->blk, 255); *o += 255; p->blk_n = 0; }
    }
}

// Instead of the code size 2 to 8 of GIF comes POINTS, the number of colours - 1, and then without blocks, for each line :
// 0 to 127 : 1 to 128 points follow. 128 to 255 : the next point 3 to 130 times
#define POINTS 0x48
#define SCREEN_POINTS 0x49               // Without a number of colours : they are those of the screen
static uint8_t point(const px_img_t *p, uint32_t at) { const uint16_t v = p->blank ? CLEAR : p->pix[at]; return v & CLEAR ? 255 : (uint8_t)p->lut[v]; }
static void screen_line(px_img_t *p, uint32_t y, uint8_t *to);
static size_t points_out(px_img_t *p, uint8_t *out, size_t max)
{
    const uint32_t width = p->fw ? p->tw : p->ow, total = width * (p->fw ? p->th : p->oh);
    size_t o = 0;
#define point(p, a) (p->fw ? p->lut[(a) - begin] : point(p, a))
    while (p->at < total && o + 132 < max) {
        const uint32_t left = width - p->at % width, begin = p->at + left - width;
        if (p->fw && left == width) screen_line(p, p->at / width, p->lut);
        const uint8_t c = point(p, p->at);
        uint32_t n = 1;
        while (n < left && n < 130 && point(p, p->at + n) == c) n++;
        if (n >= 3) { out[o++] = (uint8_t)(n + 125); out[o++] = c; p->at += n; continue; }
        uint8_t *count = out + o++;
        uint32_t k = 0, same = 0;
        uint8_t last = 0;
        while (k < left && k < 128) {
            const uint8_t d = point(p, p->at + k);
            same = k && d == last ? same + 1 : 1;
            last = d;
            if (same == 8) { k -= 7; o -= 7; break; }            // Short ones cost the 486 more time than they save
            out[o++] = d; k++;
        }
        *count = (uint8_t)(k - 1); p->at += k;
    }
#undef point
    if (p->at >= total && o + 2 < max) { out[o++] = 0; out[o++] = 0x3B; p->st = P_DONE; }
    return o;
}
// One line of the screen size in the colours of MicroWeb : 6 levels of red, green and blue from 16 on, mixed by a pattern
static void screen_line(px_img_t *p, uint32_t y, uint8_t *to)
{
    static const uint8_t pattern[16] = { 8, 136, 40, 168, 200, 72, 232, 104, 56, 184, 24, 152, 248, 120, 216, 88 };
    if (p->blank) { memset(to, 255, p->tw); return; }
    const uint32_t sx = (p->ow << 16) / p->tw, sy = (p->oh << 16) / p->th;
    int32_t fy = (int32_t)(y * sy + sy / 2) - 32768;
    if (fy < 0) fy = 0;
    const uint32_t y0 = (uint32_t)fy >> 16, y1 = y0 + 1 < p->oh ? y0 + 1 : y0, wy = (uint32_t)fy >> 11 & 31;
    const uint16_t *a = p->pix + (size_t)y0 * p->ow, *b = p->pix + (size_t)y1 * p->ow;
    for (uint32_t x = 0; x < p->tw; x++) {
        int32_t fx = (int32_t)(x * sx + sx / 2) - 32768;
        if (fx < 0) fx = 0;
        const uint32_t x0 = (uint32_t)fx >> 16, x1 = x0 + 1 < p->ow ? x0 + 1 : x0, wx = (uint32_t)fx >> 11 & 31;
        const uint16_t n = (wy > 15 ? b : a)[wx > 15 ? x1 : x0];
        if (n & CLEAR) { to[x] = 255; continue; }
        const uint16_t q[4] = { a[x0], a[x1], b[x0], b[x1] };
        const uint32_t w[4] = { (32 - wx) * (32 - wy), wx * (32 - wy), (32 - wx) * wy, wx * wy };
        uint32_t s[3] = { 0, 0, 0 };                         // 1024 * 31 is the most
        for (int i = 0; i < 4; i++) { const uint32_t v = q[i] & CLEAR ? n : q[i]; s[0] += (v >> 10 & 31) * w[i]; s[1] += (v >> 5 & 31) * w[i]; s[2] += (v & 31) * w[i]; }
        uint32_t c = 0;
        for (int i = 0; i < 3; i++) {
            const uint32_t v = s[i] * 5 / 124;               // 1280 : level 5
            const int32_t near = ((int32_t)(v & 255) - 51) * 5 / 3;                        // Nearly one of the levels : no points in it. A light grey page part stays plain
            c = c * 6 + (v >> 8) + (near + pattern[(y & 3) * 4 + (x & 3)] > 255);
        }
        to[x] = (uint8_t)(16 + c);
    }
}
static void table_clear(px_img_t *p) { memset(p->work->z.key, 0, sizeof p->work->z.key); p->next = 258; p->zsize = 9; }

size_t px_img_read(px_img_t *p, uint8_t *out, size_t max)
{
    size_t o = 0;
    if (p->st >= P_WAIT && p->st <= P_GIF && !p->head_read && (p->kind != 3 || p->st > P_DECODE)) {      // SVG : only if it can be drawn
        const uint32_t w = p->fw ? p->tw : p->ow, k = p->fw ? p->th : p->oh;
        const uint8_t h[13] = { 'G','I','F','8','9','a', (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)k, (uint8_t)(k >> 8), p->fw ? 0 : 0xF7, 0, 0 };
        memcpy(out, h, 13);
        p->head_read = true;
        return 13;
    }
    if (p->st != P_GIF) return 0;
    if (p->fw && p->gst < 2) {
        const uint8_t d[11] = { 0x2C, 0, 0, 0, 0, (uint8_t)p->tw, (uint8_t)(p->tw >> 8), (uint8_t)p->th, (uint8_t)(p->th >> 8), 0, SCREEN_POINTS };
        memcpy(out, d, 11);
        p->at = 0; p->gst = 2;
        return 11;
    }
    if (p->gst == 0) { memcpy(out, p->pal, 384); p->gst = 1; return 384; }
    if (p->gst == 1) {
        memcpy(out, p->pal + 384, 384); o = 384;
        if (p->clear) { static const uint8_t t[8] = { 0x21, 0xF9, 4, 1, 0, 0, 255, 0 }; memcpy(out + o, t, 8); o += 8; }
        const uint8_t d[11] = { 0x2C, 0, 0, 0, 0, (uint8_t)p->ow, (uint8_t)(p->ow >> 8), (uint8_t)p->oh, (uint8_t)(p->oh >> 8), 0, 8 };
        memcpy(out + o, d, 11); o += 11;
        if (p->points) { out[o - 1] = POINTS; out[o++] = (uint8_t)(p->boxes ? p->boxes - 1 : 0); }
        table_clear(p);
        p->at = 0; p->prefix = -1; p->gst = 2;
        return o;
    }
    if (p->points) return points_out(p, out, max);
    const uint32_t total = p->ow * p->oh;
    if (p->prefix < 0) code_out(p, 256, out, &o);
    for (uint32_t work = 0; work < 6000 && p->at < total && o + 300 < max; work++) {
        const uint16_t v = p->blank ? CLEAR : p->pix[p->at];
        p->at++;
        const uint32_t c = v & CLEAR ? 255 : p->lut[v];
        if (p->prefix < 0) { p->prefix = (int32_t)c; p->run = 1; continue; }
        const uint32_t key = ((uint32_t)p->prefix << 8 | c) + 1;
        uint32_t i = key * 40503u % HASH;
        while (p->work->z.key[i] && p->work->z.key[i] != key) if (++i == HASH) i = 0;
        if (p->work->z.key[i] && p->run < RUN_MAX) { p->prefix = p->work->z.code[i]; p->run++; continue; }
        code_out(p, (uint32_t)p->prefix, out, &o);
        if (p->next > (1u << p->zsize) - 1 && p->zsize < 12) p->zsize++;
        if (!p->work->z.key[i]) { p->work->z.key[i] = key; p->work->z.code[i] = (uint16_t)p->next; }
        if (++p->next == 4095) { code_out(p, 256, out, &o); table_clear(p); work += 2000; }
        p->prefix = (int32_t)c; p->run = 1;
    }
    if (p->at >= total && o + 300 < max) {
        code_out(p, (uint32_t)p->prefix, out, &o);
        if (p->next > (1u << p->zsize) - 1 && p->zsize < 12) p->zsize++;
        code_out(p, 257, out, &o);
        if (p->znb) { p->blk[p->blk_n++] = (uint8_t)p->zbits; }
        if (p->blk_n) { out[o++] = (uint8_t)p->blk_n; memcpy(out + o, p->blk, p->blk_n); o += p->blk_n; }
        out[o++] = 0; out[o++] = 0x3B;
        p->st = P_DONE;
    }
    return o;
}

// ---- Steps ----

px_img_t *px_img_open(int64_t length)
{
    px_img_t *p = px_calloc(1, sizeof *p);
    if (!p) return NULL;
    p->back = 0xFFFFFFu;
    p->length = length <= 0 ? 0 : length > 0x7FFFFFFF ? 0x7FFFFFFFu : (uint32_t)length;
    p->cap = p->length && p->length < FILE_FIRST ? p->length : FILE_FIRST;
    if (!(p->file = px_malloc(p->cap))) { px_free(p); return NULL; }
    return p;
}

void px_img_close(px_img_t *p)
{
    if (!p) return;
    decoder_free(p);
    px_free(p->pix); px_free(p->work); px_free(p->lut);
    px_free(p);
}

bool px_img_data(px_img_t *p, const uint8_t *b, size_t n)
{
    if (!p->file) return true;                               // Not needed any more
    if (p->slide && p->st > P_DECODE) return true;           // All of it was drawn
    if (p->slide && p->n + n > p->cap && p->st == P_DECODE && p->j->pos) {
        p->n -= p->j->pos;
        memmove(p->file, p->file + p->j->pos, p->n);
        p->j->pos = 0;
    }
    const uint32_t spare = p->kind == 1 && !p->slide && p->st == P_WAIT && p->cap >= p->j->need + 16384 ? 8192 : 0;
    if (p->n + n + spare > p->cap) {
        if (p->slide) return false;
        const bool jpeg = p->n > 2 && p->file[0] == 0xFF && p->file[1] == 0xD8;
        const uint32_t most = jpeg && SLIDE_CAP < FILE_MAX ? SLIDE_CAP : FILE_MAX;
        uint32_t c = p->length ? p->length : p->cap + (p->cap / 2 > FILE_FIRST ? p->cap / 2 : FILE_FIRST);       // The old and the new one are there together
        while (c < p->n + n) c += FILE_FIRST;
        if (c > most) { if (p->length && !jpeg) return false; c = most; p->slide = jpeg; }
        if (p->cap >= c && p->n + n <= p->cap) goto put;
        uint8_t *f = c >= p->n + n ? px_malloc(c) : NULL;
        if (f) {
            memcpy(f, p->file, p->n);
            px_free(p->file);
            p->file = f; p->cap = c;
        } else if (p->n + n > p->cap) return false;
        else p->slide = true;                                // No memory for more : from now on what was used makes room
    }
put:
    memcpy(p->file + p->n, b, n);
    p->n += (uint32_t)n;
    return true;
}

const uint8_t px_blank[PX_BLANK] = { 'G','I','F','8','9','a', 1,0,1,0,0x80,0,0, 255,255,255,255,255,255, 0x21,0xF9,4,1,0,0,0,0, 0x2C,0,0,0,0,1,0,1,0,0, 2,2,0x44,1,0, 0x3B };

bool px_img_blank(px_img_t *p)
{
    if (!p->head_read || p->blank || p->st == P_DONE || !p->lut) return false;
    decoder_free(p);
    p->blank = p->clear = true;
    p->gst = 0; p->st = P_GIF;
    return true;
}

void px_img_back(px_img_t *p, uint32_t back, bool solid) { p->back = back & 0xFFFFFFu; p->solid = solid; p->look = true; }
void px_img_points(px_img_t *p) { p->points = true; }
void px_img_fit(px_img_t *p, uint32_t w, uint32_t h, bool exact) { p->points = true; p->fw = w; p->fh = h; p->exact = exact; }
bool px_img_full(const px_img_t *p)           // First some steps, then more data
{
    return p->slide && p->file && p->st >= P_WAIT && p->st <= P_DECODE && p->n - (p->st == P_DECODE ? p->j->pos : 0) + 8192 > p->cap;
}
void px_img_end(px_img_t *p) { p->end = true; }
bool px_img_works(const px_img_t *p) { return p->st > P_HEAD && p->st < P_BAD; }
size_t px_img_size(const px_img_t *p) { return p->n; }
bool px_img_done(const px_img_t *p) { return p->st == P_DONE; }

static int bad(px_img_t *p) { p->st = P_BAD; return -1; }

// The file gets its place before the points do : they take what is left. 0 : no memory now
static int file_room(px_img_t *p)
{
    if (!p->length || p->cap >= p->length || p->slide) return 1;
    if (p->kind != 1 && p->length > (p->kind == 3 ? SVG_MAX : FILE_MAX)) return -1;
    const uint32_t c = p->kind == 1 && p->length > SLIDE_CAP ? SLIDE_CAP : p->length;
    uint8_t *f = px_malloc(c);
    if (!f) return 0;
    memcpy(f, p->file, p->n);
    px_free(p->file);
    p->file = f; p->cap = c; p->slide = c < p->length;
    return 1;
}

int px_img_step(px_img_t *p)
{
    switch (p->st) {
    case P_HEAD: {
        if (!p->kind) {
            if (p->n < 8) return p->end ? bad(p) : 0;
            if (p->file[0] == 0xFF && p->file[1] == 0xD8) { p->kind = 1; if (!(p->j = px_calloc(1, sizeof *p->j))) return bad(p); }
            else if (!memcmp(p->file, "\x89PNG\r\n\x1a\n", 8)) { p->kind = 2; if (!(p->g = px_calloc(1, sizeof *p->g))) return bad(p); }
            else {
                uint32_t i = !memcmp(p->file, "\xEF\xBB\xBF", 3) ? 3 : 0;
                while (i < p->n && p->file[i] <= ' ') i++;
                if (i >= p->n) return p->end ? bad(p) : 0;
                if (p->file[i] != '<') return bad(p);
                p->kind = 3;
            }
        }
        if (!p->ready) { const int k = file_room(p); if (k < 0) return bad(p); if (!k) return 2; p->ready = true; }
        int more = 0;
        if (p->kind == 3) {
            float w, h;
            bool part;
            if (!px_svg_size(p->file, p->n, &w, &h, &part)) return part && !p->end ? 0 : bad(p);
            if (!memory_svg(p, w, h)) return bad(p);
            p->st = P_WAIT;
            return 1;
        }
        if (p->kind == 1) p->j->hmax = p->j->vmax = 0;
        if (!(p->kind == 1 ? jpeg_size(p, &more) : png_size(p, &more))) return more && !p->end ? 0 : bad(p);
        if (!memory(p)) return bad(p);
        if (p->kind == 1) {                                  // A line of blocks, or the tables before it, must be there completely
            uint32_t k = 0;
            for (int i = 0; i < p->j->nc; i++) k += p->j->c[i].h * p->j->c[i].v;
            k *= p->j->mcux * 210u;
            p->j->need = k < 66000u ? 66000u : k > 200000u ? 200000u : k;
        }
        p->st = P_WAIT;
        return 1; }
    case P_WAIT:
        if (p->kind == 3 && p->n > SVG_MAX) return bad(p);
        if (!p->end && !(p->slide && p->n > p->j->need)) return 0;
        if (p->kind == 3) { p->st = P_DECODE; p->y = 0; return 1; }
        p->st = P_INIT; p->y = 0;
        return 1;
    case P_INIT:                                             // White, for the parts that are missing
        for (uint32_t k = 0; k < 40 && p->y < p->oh; k++, p->y++) for (uint32_t x = 0; x < p->ow; x++) p->pix[(size_t)p->y * p->ow + x] = 0x7FFF;
        if (p->y < p->oh) return 1;
        if (p->kind == 2 && !png_init(p)) return bad(p);
        if (p->kind == 1) p->j->pos = 2;
        p->st = P_DECODE;
        return 1;
    case P_DECODE: {
        const int r = p->kind == 3 ? px_svg_step(p->s, p->file, p->n) : p->kind == 1 ? jpeg_step(p) : png_step(p);
        if (r < 0) return bad(p);
        if (r == 2) p->st = P_FINISH;
        return r ? 1 : 0; }
    case P_FINISH:
        if (p->kind == 3) {
            if (!svg_points(p)) return 1;
            p->pix = (uint16_t *)px_svg_points(p->s);
            px_svg_close(p->s); p->s = NULL;
        }
        decoder_free(p);
        if (p->fw) { p->st = P_GIF; return 1; }
        memset(p->work->hist, 0, sizeof p->work->hist);
        p->at = 0;
        p->st = P_COUNT;
        return 1;
    case P_COUNT:
        for (uint32_t k = 0; k < 12000 && p->at < p->ow * p->oh; k++) {
            const uint16_t v = p->pix[p->at++];
            if (v & CLEAR) { p->clear = true; continue; }
            if (p->work->hist[v] < 65535) p->work->hist[v]++;
        }
        if (p->at < p->ow * p->oh) return 1;
        memset(p->box[0].lo, 0, 3); memset(p->box[0].hi, 31, 3);
        box_fit(p, &p->box[0]);
        p->boxes = 1; p->at = 0;
        p->st = P_BOXES;
        return 1;
    case P_BOXES:
        for (uint32_t k = 0; k < (p->boxes < 32 ? 1u : 8u); k++) if (!box_cut(p)) { p->st = P_TABLE; break; }
        return 1;
    case P_TABLE:
        for (uint32_t k = 0; k < 32 && p->at < p->boxes; k++) box_colour(p, p->at++);
        if (p->at >= p->boxes) p->st = P_GIF;
        return 1;
    case P_BAD: return -1;
    }
    return 0;
}
