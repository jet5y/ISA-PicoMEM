/* PicoMEM secure page helper : the text part (requests, answers, links). No network here, it is also compiled for the tests */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PX_HOST 128u

typedef struct {
    char     method[8];
    char     host[PX_HOST];          // Lower case, without the port
    uint16_t port;                   // 0 : not given
    const char *path;                // In the request, up to path_len. Can be empty : "/"
    size_t   path_len, head_len;     // head_len : with the empty line
    uint32_t body_len;
    bool     http11, head;           // head : HEAD method, the answer has no body
    bool     points, exact;          // And it knows our simple pictures. exact : of this size, else not larger
    uint16_t fit_w, fit_h;           // For its 256 colours. 0 : not given
    bool     micro;                  // The browser is MicroWeb : simpler pages, and pictures as GIF
} px_req_t;

// 0 : not complete, 1 : Ok, -1 : not a request that we can do
int    px_parse_request(const char *b, size_t len, px_req_t *r);
// The request for the server, without the body. 0 if it is too long
size_t px_build_request(const px_req_t *r, const char *b, char *out, size_t size);

typedef struct {
    int      status;
    int64_t  length;                 // -1 : not given
    bool     chunked, no_body, compressed, keep;     // keep : the site leaves the connection open
    bool     links;                  // The https links must be changed
    bool     clean, image;           // For MicroWeb : page to simplify, picture to convert
    bool     blank;                  // Instead of a picture came an error
    bool     to_https, to_http;      // Redirection
    char     to_host[PX_HOST + 8];   // Host of the redirection, with the port if there is one
    bool     same;                   // Redirection to the same page, only http or https changes
} px_answer_t;

typedef void (*px_seen_t)(const char *host);     // A host found in a https link

size_t px_head_end(const char *b, size_t len);   // Length with the empty line, 0 if it is not complete
// Reads the head of the answer and makes the one for DOS. 0 if it is not valid or too long
size_t px_answer(const px_req_t *r, const char *b, size_t len, px_answer_t *a, char *out, size_t size, bool *chunked_out, px_seen_t seen);

// Complete address of a link of this page : http://..., without &amp; and #part. 0 : not possible. seen : as in px_links, also if the page itself is secure
size_t px_join(const px_req_t *r, bool secure, const char *link, size_t n, char *out, size_t size, void (*seen)(const char *host));
#define PX_OWN "picomem"                 // Host name of the helper itself : drawings of the pages
bool   px_begins(const char *b, size_t n, const char *w);                        // Without a difference between A and a. w : small letters
bool   px_wants_picture(const px_req_t *r);      // By the end of the address

// Body of the answer without the chunks
typedef struct { uint8_t mode, state; int64_t left; bool done, bad; } px_body_t;
void   px_body_start(px_body_t *s, const px_answer_t *a);
size_t px_body(px_body_t *s, const uint8_t *in, size_t n, uint8_t *out, size_t *out_n);     // Returns the bytes used, out : n bytes

// https:// becomes http:// also when it is cut between two blocks. out : n + PX_LINK_MORE bytes
#define PX_LINK_MORE 16u
typedef struct { uint8_t match, host_n; bool in_host; char held[8]; char host[PX_HOST + 8]; } px_links_t;
size_t px_links(px_links_t *s, const uint8_t *in, size_t n, uint8_t *out, bool last, px_seen_t seen);
