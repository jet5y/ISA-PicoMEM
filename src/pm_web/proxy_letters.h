/* PicoMEM secure page helper : letters that the font of MicroWeb does not have. It shows only the ones of Western Europe, all
 * others as "?". Here signs become the nearest plain ones, Cyrillic and Greek are written with our letters, and a text in
 * another writing becomes one label : [Arabic] */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t code;
    uint8_t  raw[12], raw_n, need, script, seen;             // seen : to know the word "Japanese" in Japanese
    uint16_t greek, lang, page_lang;                         // A single letter that waits. The languages, two letters
    bool     gap, word, other;                               // other : the page is not UTF-8
} px_letters_t;                                              // Starts with zeros

#define PX_LETTERS_OUT 64u
// One byte of the text. Returns the bytes in out, which are parts of a page : signs like < are written as &lt;
size_t px_letters(px_letters_t *l, char c, char *out);
size_t px_letters_flush(px_letters_t *l, char *out);         // Before a tag and at the end
