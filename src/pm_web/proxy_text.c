/* PicoMEM secure page helper : the text part, see proxy_text.h */
#include "proxy_text.h"
#include <stdio.h>
#include <string.h>

static char low(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

static bool starts(const char *b, size_t n, const char *lower)
{
    size_t i = 0;
    for (; lower[i]; i++) if (i >= n || low(b[i]) != lower[i]) return false;
    return true;
}

static bool contains(const char *b, size_t n, const char *lower)
{
    for (size_t i = 0; i < n; i++) if (starts(b + i, n - i, lower)) return true;
    return false;
}

size_t px_head_end(const char *b, size_t len)
{
    for (size_t i = 0; i + 1 < len; i++) {
        if (b[i] != '\n') continue;
        if (b[i + 1] == '\n') return i + 2;
        if (b[i + 1] == '\r' && i + 2 < len && b[i + 2] == '\n') return i + 3;
    }
    return 0;
}

// Next line, without its end. at : start of the one after
static const char *line(const char *b, size_t len, size_t *at, size_t *n)
{
    if (*at >= len) return NULL;
    const char *l = b + *at, *e = memchr(l, '\n', len - *at);
    size_t k = e ? (size_t)(e - l) : len - *at;
    *at += k + 1;
    if (k && l[k - 1] == '\r') k--;
    *n = k;
    return l;
}

static const char *value(const char *l, size_t n, size_t name, size_t *vn)
{
    while (name < n && (l[name] == ' ' || l[name] == '\t')) name++;
    while (n > name && (l[n - 1] == ' ' || l[n - 1] == '\t')) n--;
    *vn = n - name;
    return l + name;
}

static bool number(const char *v, size_t n, int64_t *out)
{
    int64_t x = 0;
    if (!n || n > 12) return false;
    for (size_t i = 0; i < n; i++) { if (v[i] < '0' || v[i] > '9') return false; x = x * 10 + (v[i] - '0'); }
    *out = x;
    return true;
}

static bool host_char(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-' || c == '_'; }

// Host and port at the start of b. Returns the length used, 0 if it is not valid
static size_t get_host(const char *b, size_t n, char *host, uint16_t *port)
{
    size_t i = 0;
    while (i < n && host_char(b[i])) { if (i >= PX_HOST - 1) return 0; host[i] = low(b[i]); i++; }
    host[i] = 0;
    *port = 0;
    if (!i) return 0;
    if (i < n && b[i] == ':') {
        uint32_t p = 0;
        size_t j = i + 1;
        while (j < n && b[j] >= '0' && b[j] <= '9' && p < 65536) p = p * 10 + (uint32_t)(b[j++] - '0');
        if (p > 65535) return 0;
        *port = (uint16_t)p;
        i = j;
    }
    return i;
}

int px_parse_request(const char *b, size_t len, px_req_t *r)
{
    memset(r, 0, sizeof *r);
    r->head_len = px_head_end(b, len);
    if (!r->head_len) return 0;
    size_t at = 0, n, i = 0;
    const char *l = line(b, r->head_len, &at, &n);
    while (i < n && l[i] != ' ' && i < sizeof r->method - 1) { r->method[i] = l[i]; i++; }
    if (i >= n || l[i] != ' ') return -1;
    if (strcmp(r->method, "GET") && strcmp(r->method, "POST") && strcmp(r->method, "HEAD")) return -1;
    r->head = r->method[0] == 'H';
    const char *u = l + i + 1, *e = memchr(u, ' ', n - i - 1);
    if (!e) return -1;
    r->http11 = starts(e + 1, n - (size_t)(e + 1 - l), "http/1.1");
    size_t un = (size_t)(e - u);
    if (starts(u, un, "http://") || starts(u, un, "https://")) {
        size_t s = low(u[4]) == 's' ? 8 : 7, h = get_host(u + s, un - s, r->host, &r->port);
        if (!h) return -1;
        r->path = u + s + h; r->path_len = un - s - h;
        if (r->path_len && r->path[0] != '/' && r->path[0] != '?' && r->path[0] != '#') return -1;
    } else if (un && u[0] == '/') { r->path = u; r->path_len = un; }
    else return -1;
    const char *hash = memchr(r->path, '#', r->path_len);
    if (hash) r->path_len = (size_t)(hash - r->path);
    for (i = 0; i < r->path_len; i++) if ((unsigned char)r->path[i] <= ' ') return -1;
    while ((l = line(b, r->head_len, &at, &n)) && n) {
        size_t vn;
        if (starts(l, n, "content-length:")) {
            int64_t x;
            const char *v = value(l, n, 15, &vn);
            if (!number(v, vn, &x) || x > 0x7FFFFFFF) return -1;
            r->body_len = (uint32_t)x;
        } else if (starts(l, n, "transfer-encoding:")) return -1;
        else if (starts(l, n, "user-agent:")) r->micro = contains(l, n, "microweb");
        else if (starts(l, n, "x-jet:")) {
            r->points = contains(l, n, "points");
            for (size_t k = 6; k + 5 < n; k++) if (starts(l + k, n - k, "size=") || starts(l + k, n - k, "max=")) {
                uint32_t v[2] = { 0, 0 }, w = 0;
                for (size_t m = k + (low(l[k]) == 's' ? 5 : 4); m < n; m++) {
                    if (l[m] == 'x' && !w) w = 1;
                    else if (l[m] >= '0' && l[m] <= '9' && v[w] < 6000) v[w] = v[w] * 10 + (uint32_t)(l[m] - '0');
                    else break;
                }
                if (v[0] && v[1] && v[0] <= 1024 && v[1] <= 32000) { r->fit_w = (uint16_t)v[0]; r->fit_h = (uint16_t)v[1]; r->exact = low(l[k]) == 's'; }
                break;
            }
        }
        else if (!r->host[0] && starts(l, n, "host:")) {
            const char *v = value(l, n, 5, &vn);
            if (!get_host(v, vn, r->host, &r->port)) return -1;
        }
    }
    return r->host[0] ? 1 : -1;
}

typedef struct { char *b; size_t n, size; bool full; } text_t;
static void put(text_t *t, const char *s, size_t n)
{
    if (t->n + n > t->size) { t->full = true; return; }
    memcpy(t->b + t->n, s, n);
    t->n += n;
}
static void puts0(text_t *t, const char *s) { put(t, s, strlen(s)); }

size_t px_build_request(const px_req_t *r, const char *b, char *out, size_t size)
{
    text_t t = { out, 0, size, false };
    char port[8];
    puts0(&t, r->method); puts0(&t, " ");
    if (!r->path_len || r->path[0] != '/') puts0(&t, "/");
    put(&t, r->path, r->path_len);
    puts0(&t, " HTTP/1.1\r\nHost: "); puts0(&t, r->host);
    if (r->port) { snprintf(port, sizeof port, ":%u", (unsigned)r->port); puts0(&t, port); }
    puts0(&t, "\r\nAccept-Encoding: identity\r\nConnection: "); puts0(&t, strcmp(r->method, "GET") ? "close\r\n" : "keep-alive\r\n");
    size_t at = 0, n;
    line(b, r->head_len, &at, &n);
    const char *l;
    while ((l = line(b, r->head_len, &at, &n)) && n) {
        if (starts(l, n, "host:") || starts(l, n, "accept-encoding:") || starts(l, n, "connection:") || starts(l, n, "proxy-") || starts(l, n, "x-jet:") ||
            starts(l, n, "keep-alive:") || starts(l, n, "te:") || starts(l, n, "upgrade") || starts(l, n, "expect:")) continue;
        put(&t, l, n); puts0(&t, "\r\n");
    }
    puts0(&t, "\r\n");
    return t.full ? 0 : t.n;
}

bool px_begins(const char *b, size_t n, const char *w) { return starts(b, n, w); }

size_t px_join(const px_req_t *r, bool secure, const char *link, size_t n, char *out, size_t size, px_seen_t seen)
{
    text_t t = { out, 0, size, false };
    while (n && (unsigned char)*link <= ' ') { link++; n--; }
    while (n && (unsigned char)link[n - 1] <= ' ') n--;
    size_t s = starts(link, n, "https://") ? 8 : starts(link, n, "http://") ? 7 : n > 2 && link[0] == '/' && link[1] == '/' ? 2 : 0;
    puts0(&t, "http://");
    const size_t host = t.n;
    if (s) {
        if (s != 2) secure = s == 8;
        link += s; n -= s;
        size_t h = 0;
        while (h < n && (host_char(link[h]) || link[h] == ':')) h++;
        if (!h || (h < n && link[h] != '/' && link[h] != '?' && link[h] != '#')) return 0;
        for (size_t i = 0; i < h; i++) { const char c = low(link[i]); put(&t, &c, 1); }
        link += h; n -= h;
    } else {
        char port[8] = "";
        puts0(&t, r->host);
        if (r->port) { snprintf(port, sizeof port, ":%u", (unsigned)r->port); puts0(&t, port); }
        for (size_t i = 0; i < n && link[i] != '/' && link[i] != '?' && link[i] != '#'; i++) if (link[i] == ':') return 0;      // data:, javascript:
    }
    const size_t root = t.n;
    if (t.full) return 0;
    if (secure && seen && root - host < PX_HOST + 8) { char h[PX_HOST + 8]; memcpy(h, out + host, root - host); h[root - host] = 0; seen(h); }
    if (!s && n && link[0] != '/') {                         // From the folder of the page
        size_t p = 0, d = 0;
        for (; p < r->path_len && r->path[p] != '?'; p++) if (r->path[p] == '/') d = p + 1;
        if (link[0] == '?') d = p;
        put(&t, r->path, d);
    }
    if (t.n == root && (!n || link[0] != '/')) puts0(&t, "/");
    bool query = false;
    for (size_t i = 0; i < n && link[i] != '#'; ) {
        if (link[i] == '?') query = true;
        if (!query && link[i] == '.' && !t.full && t.n && out[t.n - 1] == '/') {      // ./ and ../
            size_t k = 1;
            if (i + 1 < n && link[i + 1] == '.') k = 2;
            if (i + k >= n || link[i + k] == '/') {
                if (k == 2 && t.n > root + 1) for (t.n--; t.n > root + 1 && out[t.n - 1] != '/'; ) t.n--;
                i += k + (i + k < n);
                continue;
            }
        }
        if (starts(link + i, n - i, "&amp;")) { put(&t, "&", 1); i += 5; continue; }
        if (starts(link + i, n - i, "&#38;")) { put(&t, "&", 1); i += 5; continue; }
        if ((unsigned char)link[i] <= ' ' || link[i] == 127) { if (link[i] == ' ') puts0(&t, "%20"); i++; continue; }
        put(&t, link + i, 1);
        i++;
    }
    return t.full ? 0 : t.n;
}

bool px_wants_picture(const px_req_t *r)
{
    static const char kinds[][6] = { ".gif", ".png", ".jpg", ".jpeg", ".svg", ".webp", ".avif", ".bmp", ".ico" };
    size_t n = 0, s = 0;
    while (n < r->path_len && r->path[n] != '?' && r->path[n] != '#') { if (r->path[n] == '/') s = n + 1; n++; }
    if (memchr(r->path + s, ':', n - s)) return false;       // File:Name.jpg is a page of a wiki
    for (size_t i = 0; i < sizeof kinds / sizeof *kinds; i++) { const size_t k = strlen(kinds[i]); if (n - s > k && starts(r->path + n - k, k, kinds[i])) return true; }
    return false;
}

size_t px_answer(const px_req_t *r, const char *b, size_t len, px_answer_t *a, char *out, size_t size, bool *chunked_out, px_seen_t seen)
{
    text_t t = { out, 0, size, false };
    size_t at = 0, n, vn;
    const char *l = line(b, len, &at, &n), *v;
    memset(a, 0, sizeof *a);
    a->length = -1;
    *chunked_out = false;
    if (!l || n < 12 || !starts(l, n, "http/1.") || l[8] != ' ') return 0;
    for (int i = 9; i < 12; i++) { if (l[i] < '0' || l[i] > '9') return 0; a->status = a->status * 10 + (l[i] - '0'); }
    if (a->status < 100) return 0;
    a->keep = l[7] == '1';
    a->no_body = r->head || a->status < 200 || a->status == 204 || a->status == 304;
    const bool redirect = a->status == 301 || a->status == 302 || a->status == 303 || a->status == 307 || a->status == 308;
    char st[32];
    bool typed = false;
    a->blank = r->micro && !a->no_body && a->status >= 400 && px_wants_picture(r);
    a->image = a->blank;
    // DOS knows 301, 302, 307 and 308 : 303 is the same as 302 for it
    snprintf(st, sizeof st, "HTTP/1.1 %d %s\r\n", a->blank ? 200 : a->status == 303 ? 302 : a->status, a->status < 300 || a->blank ? "OK" : redirect ? "Moved" : "Answer");
    puts0(&t, st);
    while ((l = line(b, len, &at, &n)) && n) {
        if (starts(l, n, "content-length:")) {
            v = value(l, n, 15, &vn);
            if (!number(v, vn, &a->length)) return 0;
        } else if (starts(l, n, "connection:")) { if (contains(l, n, "close")) a->keep = false; }
        else if (starts(l, n, "transfer-encoding:")) { if (contains(l, n, "chunked")) a->chunked = true; }
        else if (starts(l, n, "content-encoding:")) { v = value(l, n, 17, &vn); if (vn && !starts(v, vn, "identity")) a->compressed = true; }
        else if (starts(l, n, "content-type:")) {
            v = value(l, n, 13, &vn);
            a->links = contains(v, vn, "html") || contains(v, vn, "xml");
            if (typed) continue;
            typed = true;
            if (a->blank) a->links = false;
            else if (r->micro && !a->no_body) {
                a->clean = contains(v, vn, "html");
                a->image = a->status == 200 && starts(v, vn, "image/") && !starts(v, vn, "image/gif");      // The kinds that are not known become a blank one
                if (a->image) a->links = false;
            }
            puts0(&t, "Content-Type: ");
            if (a->image) puts0(&t, "image/gif"); else put(&t, v, vn);
            puts0(&t, "\r\n");
        } else if (starts(l, n, "location:")) {
            v = value(l, n, 9, &vn);
            size_t s = starts(v, vn, "https://") ? 8 : starts(v, vn, "http://") ? 7 : 0;
            puts0(&t, "Location: ");
            if (s) {
                uint16_t port;
                char host[PX_HOST];
                size_t h = get_host(v + s, vn - s, host, &port);
                if (!h) return 0;
                a->to_https = s == 8; a->to_http = s == 7;
                if (port) snprintf(a->to_host, sizeof a->to_host, "%s:%u", host, (unsigned)port); else snprintf(a->to_host, sizeof a->to_host, "%s", host);
                const char *p = v + s + h; size_t pn = vn - s - h;
                const size_t q = pn && p[0] == '/' ? 1 : 0, w = r->path_len && r->path[0] == '/' ? 1 : 0;
                a->same = redirect && !strcmp(host, r->host) && port == r->port && pn - q == r->path_len - w && !memcmp(p + q, r->path + w, pn - q);
                if (a->to_https && seen) seen(a->to_host);
                puts0(&t, "http://"); put(&t, v + s, vn - s);
            } else if (vn >= 2 && v[0] == '/' && v[1] == '/') { puts0(&t, "http:"); put(&t, v, vn); }
            else if (vn && v[0] == '/') {           // MicroWeb needs the complete address
                char port[8] = "";
                if (r->port) snprintf(port, sizeof port, ":%u", (unsigned)r->port);
                puts0(&t, "http://"); puts0(&t, r->host); puts0(&t, port); put(&t, v, vn);
            } else put(&t, v, vn);
            puts0(&t, "\r\n");
        } else if (starts(l, n, "set-cookie:") || starts(l, n, "last-modified:") || starts(l, n, "cache-control:") || starts(l, n, "etag:") ||
                   starts(l, n, "expires:") || starts(l, n, "content-disposition:") || starts(l, n, "www-authenticate:") || starts(l, n, "refresh:")) {
            put(&t, l, n); puts0(&t, "\r\n");
        }
    }
    if (a->chunked) a->length = -1;
    if (a->blank && !typed) puts0(&t, "Content-Type: image/gif\r\n");
    if (a->no_body) a->links = false;
    if (!a->no_body) {
        if (!a->links && !a->image && a->length > 0) { snprintf(st, sizeof st, "Content-Length: %ld\r\n", (long)a->length); puts0(&t, st); }
        else if (r->http11) { *chunked_out = true; puts0(&t, "Transfer-Encoding: chunked\r\n"); }
    }
    puts0(&t, "Connection: close\r\n\r\n");
    return t.full ? 0 : t.n;
}

enum { B_END, B_LENGTH, B_CHUNKS };
enum { C_SIZE, C_REST, C_DATA, C_CR, C_LF, C_TRAILER, C_TRAILER_LINE };

void px_body_start(px_body_t *s, const px_answer_t *a)
{
    memset(s, 0, sizeof *s);
    if (a->no_body) s->done = true;
    else if (a->chunked) s->mode = B_CHUNKS;
    else if (a->length >= 0) { s->mode = B_LENGTH; s->left = a->length; s->done = !a->length; }
    else s->mode = B_END;
}

size_t px_body(px_body_t *s, const uint8_t *in, size_t n, uint8_t *out, size_t *out_n)
{
    size_t i = 0;
    *out_n = 0;
    if (s->mode == B_END) { memcpy(out, in, n); *out_n = n; return n; }
    while (i < n && !s->done && !s->bad) {
        const uint8_t c = in[i];
        if (s->mode == B_LENGTH || s->state == C_DATA) {
            size_t k = n - i;
            if ((int64_t)k > s->left) k = (size_t)s->left;
            memcpy(out + *out_n, in + i, k);
            *out_n += k; i += k; s->left -= (int64_t)k;
            if (!s->left) { if (s->mode == B_LENGTH) s->done = true; else s->state = C_CR; }
            continue;
        }
        i++;
        switch (s->state) {
        case C_SIZE: {
            const uint8_t l = (uint8_t)(c | 32);
            const int d = c >= '0' && c <= '9' ? c - '0' : l >= 'a' && l <= 'f' ? l - 'a' + 10 : -1;
            if (d >= 0) { s->left = s->left * 16 + d; if (s->left > 0x7FFFFFFF) s->bad = true; break; }
            if (c == '\n') s->state = s->left ? C_DATA : C_TRAILER;
            else s->state = C_REST;
            break; }
        case C_REST: if (c == '\n') s->state = s->left ? C_DATA : C_TRAILER; break;
        case C_CR: if (c == '\n') { s->state = C_SIZE; s->left = 0; } else if (c == '\r') s->state = C_LF; else s->bad = true; break;
        case C_LF: if (c == '\n') { s->state = C_SIZE; s->left = 0; } else s->bad = true; break;
        case C_TRAILER: if (c == '\n') s->done = true; else if (c != '\r') s->state = C_TRAILER_LINE; break;
        default: if (c == '\n') s->state = C_TRAILER; break;
        }
    }
    return i;
}

size_t px_links(px_links_t *s, const uint8_t *in, size_t n, uint8_t *out, bool last, px_seen_t seen)
{
    static const char want[] = "https://";
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        const char c = (char)in[i];
        if (s->in_host) {
            if ((host_char(c) || c == ':') && s->host_n < sizeof s->host - 1) s->host[s->host_n++] = low(c);
            else {
                s->host[s->host_n] = 0;
                s->in_host = false;
                if (s->host_n && s->host_n < sizeof s->host - 1 && seen) seen(s->host);
            }
        }
        if (low(c) == want[s->match]) {
            s->held[s->match++] = c;
            if (s->match == 8) {
                memcpy(out + o, s->held, 4); memcpy(out + o + 4, "://", 3); o += 7;
                s->match = 0; s->in_host = true; s->host_n = 0;
            }
            continue;
        }
        if (s->match) { memcpy(out + o, s->held, s->match); o += s->match; s->match = 0; }
        if (low(c) == 'h') { s->held[0] = c; s->match = 1; }        // Only the first letter can start it again
        else out[o++] = (uint8_t)c;
    }
    if (last) {
        if (s->match) { memcpy(out + o, s->held, s->match); o += s->match; s->match = 0; }
        if (s->in_host) { s->host[s->host_n] = 0; s->in_host = false; if (s->host_n && seen) seen(s->host); }
    }
    return o;
}
