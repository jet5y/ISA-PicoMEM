#include "web_util.h"
#include "web_guard.h"
#include <string.h>

void web_out_init(web_out_t *o, char *buf, size_t size)
{
    o->buf = buf; o->size = size; o->len = 0; o->ok = true;
}

static void put(web_out_t *o, const char *s, size_t n)
{
    if (!o->ok || o->len + n > o->size) { o->ok = false; return; }
    memcpy(o->buf + o->len, s, n);
    o->len += n;
}

void web_out_str(web_out_t *o, const char *s) { put(o, s, strlen(s)); }

void web_out_html(web_out_t *o, const char *s)
{
    for (; *s; s++) {
        switch (*s) {
        case '&':  web_out_str(o, "&amp;");  break;
        case '<':  web_out_str(o, "&lt;");   break;
        case '>':  web_out_str(o, "&gt;");   break;
        case '"':  web_out_str(o, "&quot;"); break;
        case '\'': web_out_str(o, "&#39;");  break;
        default:   put(o, s, 1);
        }
    }
}

void web_out_url(web_out_t *o, const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            c == '-' || c == '_' || c == '.' || c == '~' || c == '/') {
            put(o, s, 1);
        } else {
            char e[3] = { '%', hex[c >> 4], hex[c & 15] };
            put(o, e, 3);
        }
    }
}

static int b64val(char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

int web_b64_decode(const char *in, char *out, size_t outsize)
{
    uint32_t acc = 0; int bits = 0; size_t n = 0;
    for (; *in && *in != '='; in++) {
        int v = b64val(*in);
        if (v < 0) return -1;
        acc = (acc << 6) | (uint32_t)v; bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n + 1 >= outsize) return -1;
            out[n++] = (char)((acc >> bits) & 0xFF);
        }
    }
    while (*in == '=') in++;
    if (*in || outsize == 0) return -1;
    out[n] = 0;
    return (int)n;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool web_url_decode(char *s)
{
    char *d = s;
    while (*s) {
        if (*s == '%') {
            int h = hexval(s[1]); if (h < 0) return false;
            int l = hexval(s[2]); if (l < 0) return false;
            if (h == 0 && l == 0) return false;
            *d++ = (char)((h << 4) | l);
            s += 3;
        } else {
            *d++ = (*s == '+') ? ' ' : *s;
            s++;
        }
    }
    *d = 0;
    return true;
}

bool web_path_ok(const char *p)
{
    if (*p != '/') return false;
    if (p[1] == 0) return true;             // Root
    while (*p) {
        const char *seg = ++p;              // After the '/'
        while (*p && *p != '/') {
            unsigned char c = (unsigned char)*p;
            if (c < 0x20 || c == 0x7F || strchr("\\:*?\"<>|", c)) return false;
            p++;
        }
        size_t n = (size_t)(p - seg);
        // Empty, "." and "..", and names ending by '.' or ' ' (FatFs removes them : Alias of another file)
        if (n == 0 || seg[n - 1] == '.' || seg[n - 1] == ' ') return false;
    }
    return true;
}

bool web_name_hidden(const char *name)
{
    static const char *const hidden[] = { "wifi.txt", "pmundo.idx", "pmundo.dat" };   // Snapshot : see pm_undo.h
    if (web_is_tmp(name)) return true;
    for (unsigned h = 0; h < sizeof hidden / sizeof hidden[0]; h++) {
        const char *w = hidden[h];
        size_t i;
        for (i = 0; w[i]; i++) {
            char c = name[i];
            if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
            if (c != w[i]) break;
        }
        if (w[i]) continue;
        while (name[i] == '.' || name[i] == ' ') i++;
        if (name[i] == 0) return true;
    }
    return false;
}

// Header value : "Basic base64(user:password)". Any user name is accepted.
bool web_password_ok(const char *v, const char *password)
{
    static char dec[160];
    static const char b[] = "basic ";
    if (!password[0]) return false;
    for (int i = 0; b[i]; i++) {
        char c = v[i];
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if (c != b[i]) return false;
    }
    v += 6;
    while (*v == ' ') v++;
    int n = web_b64_decode(v, dec, sizeof dec);
    if (n < 0) return false;
    const char *p = memchr(dec, ':', (size_t)n);
    if (!p) return false;
    p++;
    size_t got = (size_t)(dec + n - p), want = strlen(password);
    unsigned diff = (unsigned)(got ^ want);
    for (size_t i = 0; i < got; i++) diff |= (unsigned char)p[i] ^ (unsigned char)password[i % want];
    return diff == 0;
}
