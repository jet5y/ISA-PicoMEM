/* PicoMEM secure page helper : letters, see proxy_letters.h */
#include "proxy_letters.h"
#include "letters_table.h"
#include <string.h>

enum { S_NONE, S_ARABIC, S_HEBREW, S_HAN, S_KANA, S_HANGUL, S_INDIC, S_BENGALI, S_PUNJABI, S_GUJARATI, S_ORIYA, S_TAMIL, S_TELUGU, S_KANNADA, S_MALAYALAM,
       S_SINHALA, S_THAI, S_LAO, S_TIBETAN, S_BURMESE, S_GEORGIAN, S_AMHARIC, S_KHMER, S_MONGOLIAN, S_ARMENIAN, S_OTHER };
static const char *const names[] = { "", "Arabic", "Hebrew", "Chinese", "Japanese", "Korean", "Hindi", "Bengali", "Punjabi", "Gujarati", "Odia", "Tamil", "Telugu", "Kannada",
    "Malayalam", "Sinhala", "Thai", "Lao", "Tibetan", "Burmese", "Georgian", "Amharic", "Khmer", "Mongolian", "Armenian", "?" };
static const struct { uint32_t from, to; uint8_t script; } ranges[] = {
    { 0x530, 0x58F, S_ARMENIAN }, { 0x590, 0x5FF, S_HEBREW }, { 0x600, 0x6FF, S_ARABIC }, { 0x700, 0x74F, S_OTHER }, { 0x750, 0x77F, S_ARABIC }, { 0x780, 0x89F, S_OTHER }, { 0x8A0, 0x8FF, S_ARABIC },
    { 0x900, 0x97F, S_INDIC }, { 0x980, 0x9FF, S_BENGALI }, { 0xA00, 0xA7F, S_PUNJABI }, { 0xA80, 0xAFF, S_GUJARATI }, { 0xB00, 0xB7F, S_ORIYA }, { 0xB80, 0xBFF, S_TAMIL },
    { 0xC00, 0xC7F, S_TELUGU }, { 0xC80, 0xCFF, S_KANNADA }, { 0xD00, 0xD7F, S_MALAYALAM }, { 0xD80, 0xDFF, S_SINHALA }, { 0xE00, 0xE7F, S_THAI }, { 0xE80, 0xEFF, S_LAO },
    { 0xF00, 0xFFF, S_TIBETAN }, { 0x1000, 0x109F, S_BURMESE }, { 0x10A0, 0x10FF, S_GEORGIAN }, { 0x1100, 0x11FF, S_HANGUL }, { 0x1200, 0x139F, S_AMHARIC }, { 0x13A0, 0x177F, S_OTHER },
    { 0x1780, 0x17FF, S_KHMER }, { 0x1800, 0x18AF, S_MONGOLIAN }, { 0x18B0, 0x1C8F, S_OTHER }, { 0x1C90, 0x1CBF, S_GEORGIAN }, { 0x1CC0, 0x1CFF, S_OTHER }, { 0x2C00, 0x2CFF, S_OTHER },
    { 0x2D00, 0x2D2F, S_GEORGIAN }, { 0x2D30, 0x2D7F, S_OTHER }, { 0x2D80, 0x2DDF, S_AMHARIC }, { 0x2E80, 0x2FDF, S_HAN }, { 0x3005, 0x3006, S_HAN }, { 0x3040, 0x30FA, S_KANA }, { 0x30FD, 0x30FF, S_KANA },
    { 0x3100, 0x312F, S_HAN }, { 0x3130, 0x318F, S_HANGUL }, { 0x31F0, 0x31FF, S_KANA }, { 0x3400, 0x4DBF, S_HAN }, { 0x4E00, 0x9FFF, S_HAN }, { 0xA000, 0xABFF, S_OTHER }, { 0xAC00, 0xD7FF, S_HANGUL },
    { 0xF900, 0xFAFF, S_HAN }, { 0xFB13, 0xFB17, S_ARMENIAN }, { 0xFB1D, 0xFB4F, S_HEBREW }, { 0xFB50, 0xFDFF, S_ARABIC }, { 0xFE70, 0xFEFE, S_ARABIC }, { 0xFF66, 0xFF9F, S_KANA },
    { 0x10000, 0x1CFFF, S_OTHER }, { 0x20000, 0x3FFFF, S_HAN } };
#define LANG(a, b) ((uint16_t)((a) << 8 | (b)))

static uint8_t script_of(uint32_t c)
{
    for (size_t i = 0; i < sizeof ranges / sizeof *ranges && c >= ranges[i].from; i++) if (c <= ranges[i].to) return ranges[i].script;
    return S_NONE;
}

static size_t sign(uint8_t c, char *out)     // One letter of Latin-1. As a number : right for each encoding of the page
{
    const char *w = c == '<' ? "&lt;" : c == '>' ? "&gt;" : c == '&' ? "&amp;" : NULL;
    if (w) { const size_t n = strlen(w); memcpy(out, w, n); return n; }
    if (c < 0x80) { out[0] = (char)c; return 1; }
    out[0] = '&'; out[1] = '#'; out[2] = (char)('0' + c / 100); out[3] = (char)('0' + c / 10 % 10); out[4] = (char)('0' + c % 10); out[5] = ';';
    return 6;
}

static bool lookup(uint32_t c, char *out, size_t *n)
{
    size_t a = 0, b = sizeof letters / sizeof *letters;
    while (a < b) { const size_t m = (a + b) / 2; if (letters[m].code < c) a = m + 1; else b = m; }
    if (a == sizeof letters / sizeof *letters || letters[a].code != c) return false;
    for (int i = 0; i < 6 && letters[a].s[i]; i++) *n += sign(letters[a].s[i], out + *n);
    return true;
}

static bool is_greek(uint32_t c) { return (c >= 0x370 && c <= 0x3FF) || (c >= 0x1F00 && c <= 0x1FFF); }

static size_t run_end(px_letters_t *l, char *out)
{
    size_t n = 0;
    if (l->greek) {                                          // Alone : a sign of science
        static const char *const g[] = { "alpha", "beta", "gamma", "delta", "epsilon", "zeta", "eta", "theta", "iota", "kappa", "lambda", "mu", "nu", "xi", "omicron", "pi", "rho", "sigma", "sigma",
            "tau", "upsilon", "phi", "chi", "psi", "omega" };
        const bool big = l->greek >= 0x391 && l->greek <= 0x3A9, small = l->greek >= 0x3B1 && l->greek <= 0x3C9;
        if (!l->word && (big || small)) {
            const char *w = g[l->greek - (big ? 0x391 : 0x3B1)];
            n = strlen(w); memcpy(out, w, n);
            if (big) out[0] = (char)(out[0] - 32);
        } else if (!lookup(l->greek, out, &n)) out[n++] = '?';
        l->greek = 0;
    }
    l->word = false;
    if (l->script) {
        const char *w = names[l->script];
        const uint16_t g = l->lang ? l->lang : l->page_lang;
        if (l->script == S_HAN && (l->seen == 3 || g == LANG('j', 'a'))) w = "Japanese";
        else if (l->script == S_HAN && g == LANG('k', 'o')) w = "Korean";
        else if (l->script == S_ARABIC) w = g == LANG('f', 'a') ? "Persian" : g == LANG('u', 'r') ? "Urdu" : g == LANG('p', 's') ? "Pashto" : w;
        else if (l->script == S_INDIC) w = g == LANG('m', 'r') ? "Marathi" : g == LANG('n', 'e') ? "Nepali" : g == LANG('s', 'a') ? "Sanskrit" : w;
        else if (l->script == S_HEBREW && g == LANG('y', 'i')) w = "Yiddish";
        if (*w != '?') out[n++] = '[';
        memcpy(out + n, w, strlen(w)); n += strlen(w);
        if (*w != '?') out[n++] = ']';
        if (l->gap) out[n++] = ' ';
        l->script = 0; l->gap = false; l->seen = 0; l->lang = 0;
    }
    return n;
}

static size_t raw_end(px_letters_t *l, char *out)            // As it was
{
    const size_t n = l->raw_n;
    memcpy(out, l->raw, n);
    l->raw_n = l->need = 0;
    return n;
}

static size_t point(px_letters_t *l, uint32_t c, char *out)  // One letter is complete, raw has its bytes
{
    size_t n = 0;
    if (c < 0x180 && c != 0xAD) { n = run_end(l, out); return n + raw_end(l, out + n); }
    l->raw_n = 0;
    if (c == 0xAD || (c >= 0x300 && c <= 0x36F) || (c >= 0x483 && c <= 0x489) || (c >= 0x200B && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F)
        || (c >= 0xFE00 && c <= 0xFE2F) || c == 0xFEFF || c >= 0xE0000) return 0;                                                   // Not visible, or a part of the letter before
    const uint8_t s = script_of(c);
    if (s) {
        if (l->script && l->script != s) {
            if (s == S_KANA && l->script == S_HAN) l->script = S_KANA;                                                             // Both are used in Japanese
            else if (!(s == S_HAN && (l->script == S_KANA || l->script == S_HANGUL))) n = run_end(l, out);
        } else if (!l->script) n = run_end(l, out);
        if (!l->script) { l->script = s; l->seen = 0; }
        static const uint16_t japanese[] = { 0x65E5, 0x672C, 0x8A9E };
        l->seen = l->seen < 3 && c == japanese[l->seen] ? l->seen + 1 : 9;
        l->gap = false;
        return n;
    }
    if (l->script && (c == 0x3001 || c == 0x3002 || c == 0xFF0C || c == 0xFF0E || c == 0x30FB || c == 0x30FC || c == 0x3000)) return 0;  // Inside of the text
    if (is_greek(c)) {
        if (l->greek) { l->word = true; if (!lookup(l->greek, out, &n)) out[n++] = '?'; }
        else if (l->script) n = run_end(l, out);
        l->greek = (uint16_t)c;
        return n;
    }
    n = run_end(l, out);
    if (c >= 0xFF01 && c <= 0xFF5E) return n + sign((uint8_t)(c - 0xFF01 + '!'), out + n);
    if (c >= 0x1D400 && c < 0x1D6A4) { const uint32_t k = (c - 0x1D400) % 52; return n + sign((uint8_t)(k < 26 ? 'A' + k : 'a' + k - 26), out + n); }
    if (c >= 0x1D7CE && c <= 0x1D7FF) return n + sign((uint8_t)('0' + (c - 0x1D7CE) % 10), out + n);
    if (c == 0x1F50D || c == 0x1F50E) { memcpy(out + n, "Search", 6); return n + 6; }                                              // Often the only sign of a button
    if ((c == 0x42A || c == 0x44A) && (l->lang ? l->lang : l->page_lang) == LANG('b', 'g')) { out[n++] = c == 0x42A ? 'A' : 'a'; return n; }     // A real letter there
    if (lookup(c, out, &n)) return n;
    if ((c >= 0x2300 && c <= 0x2BFF) || (c >= 0xE000 && c <= 0xF8FF) || c >= 0x1F000) return n;                                    // Small pictures : without them the text is still complete
    out[n++] = '?';
    return n;
}

size_t px_letters(px_letters_t *l, char c, char *out)
{
    size_t n = 0;
    const uint8_t b = (uint8_t)c;
    if (l->need) {
        if ((b & 0xC0) == 0x80) {
            l->raw[l->raw_n++] = b; l->code = l->code << 6 | (b & 0x3F);
            return --l->need ? 0 : point(l, l->code, out);
        }
        n = run_end(l, out); n += raw_end(l, out + n);       // Not UTF-8
    } else if (l->raw_n) {                                   // &#...
        const char d = c >= 'A' && c <= 'F' ? (char)(c + 32) : c;
        const bool hex = l->raw_n > 2 && (l->raw[2] | 32) == 'x';
        const int v = c >= '0' && c <= '9' ? c - '0' : hex && d >= 'a' && d <= 'f' ? d - 'a' + 10 : -1;
        if (l->raw_n == 1 ? c == '#' : l->raw_n < 10 && (v >= 0 || (l->raw_n == 2 && (c == 'x' || c == 'X')))) {
            if (v >= 0) l->code = l->code * (hex ? 16 : 10) + (uint32_t)v;
            l->raw[l->raw_n++] = b;
            return 0;
        }
        if (c == ';' && l->raw_n > (hex ? 3 : 2)) { l->raw[l->raw_n++] = b; return point(l, l->code, out); }
        n = run_end(l, out); n += raw_end(l, out + n);
    }
    if (c == '&') { l->raw[0] = b; l->raw_n = 1; l->code = 0; return n; }
    if (b >= 0xC2 && b <= 0xF4 && !l->other) {
        l->need = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : 1;
        l->code = b & (0x3F >> l->need);
        l->raw[0] = b; l->raw_n = 1;
        return n;
    }
    if (l->script && (c == ' ' || c == '\n' || c == '\r' || c == '\t')) { l->gap = true; return n; }
    n += run_end(l, out + n);
    if ((b | 32) >= 'a' && (b | 32) <= 'z') l->lang = 0;     // It was for this text
    out[n++] = c;
    return n;
}

size_t px_letters_flush(px_letters_t *l, char *out) { size_t n = run_end(l, out); return n + raw_end(l, out + n); }
