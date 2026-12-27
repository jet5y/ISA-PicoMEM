// PicoMEM web page : text helpers, with no Pico dependency (can be tested on a PC)
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

// Text buffer that never overflows : "ok" is cleared if something did not fit
typedef struct { char *buf; size_t size; size_t len; bool ok; } web_out_t;

void web_out_init(web_out_t *o, char *buf, size_t size);
void web_out_str(web_out_t *o, const char *s);
void web_out_html(web_out_t *o, const char *s);   // Escape for HTML text and "attributes"
void web_out_url(web_out_t *o, const char *s);    // Escape for an URL parameter ('/' is kept)

int  web_b64_decode(const char *in, char *out, size_t outsize);  // Returns the length, -1 if invalid
bool web_url_decode(char *s);                     // In place, false if invalid
bool web_path_ok(const char *path);               // Absolute path, no "..", drive or special characters
bool web_name_hidden(const char *name);           // Files that must never be shown (Passwords)
bool web_password_ok(const char *auth_header_value, const char *password);

#ifdef __cplusplus
}
#endif
