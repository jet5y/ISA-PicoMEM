/* PicoMEM secure page helper : HTTP proxy, see web_proxy.h */
#include "web_proxy.h"
#include "proxy_text.h"
#include "proxy_tls.h"
#include "proxy_clean.h"
#include "proxy_image.h"
#include "proxy_style.h"
#include <stdio.h>
#include <string.h>
#include "lwip/tcp.h"
#include "lwip/dns.h"
#include "lwip/netif.h"

#ifndef PX_TRACE
#define PX_TRACE(c, what)                 // The test on the computer writes a list here
#endif
#define CONNS     3
#define ALL       (CONNS + 1u)           // One more, for the style sheets : nobody waits at its other side
#define LINKS     (ALL + 2u)              // Not more than 8, see web_proxy_port
#define KEEP_MS   10000                  // A site connection without work
#define REQ_MAX   16384u                 // Request of DOS, with the data of a form
#define RING      8192u                  // Data of the site : more than TCP_WND. Power of 2
#define HEAD_MAX  12288u                 // First part of the answer
#define RAW       1024u                  // Body, by pieces
#define FILL_MS   15                     // DOS reads some more first, then the space it reports is not tiny
#define LOST_MS   500                    // The report about new space was lost : lwIP asks for it
#define PART      256u                   // Page to simplify, by pieces
#define OUT_MAX   (HEAD_MAX + 1024u)
#define SITE_MS   25000                  // No news of the site
#define DOS_MS    60000                  // No news of DOS
#define STYLE_MS  9000                   // A page waits for its colours, not longer. What comes later is for the next page
#define SHEETS    20u                    // Remembered, as small tables
#define SHEETS_KB 80u
#define SHEET_MAX (800u * 1024u)         // The rest of a longer one is not read
#define PICS      16u                    // Drawings inside of the pages : DOS asks for them a moment later
#define PICS_KB   96u
#define SVG_ROOM  32768u
#define AHEAD     60000u                 // File of a picture that waits for the one before it
#define HOSTS     512u                   // One page of Wikipedia can have links to 100

enum { S_REQUEST, S_DNS, S_CONNECT, S_TLS, S_SEND, S_HEAD, S_BODY, S_IMAGE, S_FLUSH };

// Connection with a site. After an answer it stays open for the next picture : a new one costs several trips and a calculation
typedef struct {
    struct tcp_pcb *pcb;
    px_tls_t *tls;
    char     host[PX_HOST];
    uint16_t port;
    bool     secure, connected, closed, failed, parked, again;           // again : it had an answer before
    int64_t  since;
    uint32_t in, out;
    uint8_t  ring[RING];
} link_t;
static link_t *links[LINKS], none;       // none is never written

typedef struct {
    struct tcp_pcb *dos;
    link_t  *l;                          // Connection with the site, or &none
    uint8_t  id, state, hops;
    bool     dos_eof, dos_gone, fresh, extra, secure, dns_ok, dns_done, chunked, sent_any, plain_only;
    uint8_t  guess;                      // https is only tried : 1 after an answer 403, 2 as nothing was at the http door
    int64_t  last;
    px_req_t req;
    px_answer_t ans;
    px_body_t body;
    px_links_t links;
    px_clean_t clean;
    px_img_t *img;
    size_t   img_head;                   // The head of the answer waits in out until the picture is known
    bool     img_all, img_bad;
    int64_t  stuck, nudged;               // Since when a page does not go on, 0 = it does
    size_t   tmp_at, tmp_n;              // Part of the page that waits for the clean-up
    bool     page_end;
    uint8_t  sheet;                      // This is not for DOS but for a style sheet : its place + 1
    px_css_t *css;
    uint32_t css_n;
    uint8_t  need[PX_LOOKS - 1], needs;  // Style sheets of this page
    px_look_t look;
    px_sheet_t *inside;                  // The styles in the page
    int64_t  waits;                      // Since when it waits for them
    uint32_t drawing;                    // DOS asks for a drawing of a page
    ip_addr_t ip;
    size_t   req_n, q_n, q_at, head_n, raw_at, raw_n, out_n, out_at;
    char     piece_text[1700];           // A request for a style sheet is made here
    char     request[REQ_MAX], q[REQ_MAX + 512], head[HEAD_MAX];
    uint8_t  raw[RAW], tmp[RAW], simple[PX_CLEAN_OUT(PART)], piece[PX_CLEAN_OUT(PART) + PX_LINK_MORE], out[OUT_MAX];
} conn_t;

static conn_t *conns[ALL];
enum { Q_FREE, Q_WANTED, Q_LOADING, Q_READY };
typedef struct {
    struct { uint32_t name, used; int64_t at; px_sheet_t *t; char *link; uint8_t state, refs; bool bad; } sheet[SHEETS];      // link : request for it, until it is asked for
    struct { uint32_t id, n, back; uint8_t *b; bool solid; } pic[PICS];
    uint32_t used, pic_id;
} store_t;
static store_t *store;
static uint8_t next_id;
static uint32_t *secure_hosts, host_at;
static bool tls_ready, tls_failed;
static struct { uint32_t pages, secure, kept, kept_lost, errors, longest_ms, longest_state, bad_ca, images, refused, stuck, stuck_out, stuck_ms, ended, ended_state, ended_page, dos_reset, dos_slow, images_bad, clean_in, clean_out, menus, hidden, fills, sheets, sheets_bad, drawings, waited_ms; char last[64], why[220]; } stats;

// ---- Hosts that use https ----

static uint32_t hash(const char *s) { uint32_t h = 2166136261u; while (*s) h = (h ^ (uint8_t)*s++) * 16777619u; return h ? h : 1; }
static bool known(uint32_t h) { for (uint32_t i = 0; secure_hosts && i < HOSTS; i++) if (secure_hosts[i] == h) return true; return false; }
static void remember(const char *host)
{
    const uint32_t h = hash(host);
    if (secure_hosts && !known(h)) secure_hosts[host_at++ % HOSTS] = h;
}
static void forget(const char *host) { const uint32_t h = hash(host); for (uint32_t i = 0; secure_hosts && i < HOSTS; i++) if (secure_hosts[i] == h) secure_hosts[i] = 0; }

static void host_port(const conn_t *c, char *b, size_t size)
{
    if (c->req.port) snprintf(b, size, "%s:%u", c->req.host, (unsigned)c->req.port); else snprintf(b, size, "%s", c->req.host);
}

// ---- Style sheets and drawings ----

static uint32_t hash_n(const char *b, size_t n) { uint32_t h = 2166136261u; while (n--) h = (h ^ (uint8_t)*b++) * 16777619u; return h ? h : 1; }

static void sheet_drop(uint32_t i)
{
    px_sheet_free(store->sheet[i].t); px_free(store->sheet[i].link);
    memset(&store->sheet[i], 0, sizeof store->sheet[i]);
}

static void sheets_tidy(void)                 // The oldest ones go
{
    for (;;) {
        uint32_t all = 0;
        int old = -1;
        for (uint32_t i = 0; i < SHEETS; i++) {
            all += px_sheet_size(store->sheet[i].t);
            if (store->sheet[i].t && !store->sheet[i].refs && (old < 0 || store->sheet[i].used < store->sheet[old].used)) old = (int)i;
        }
        if (all <= SHEETS_KB * 1024u || old < 0) return;
        sheet_drop((uint32_t)old);
    }
}

static void on_sheet(void *arg, const char *link, size_t n)                   // The page needs this one
{
    conn_t *c = arg;
    char *b = c->piece_text;
    if (!store || c->needs >= sizeof c->need) return;
    memcpy(b, "GET ", 4);
    n = px_join(&c->req, c->secure, link, n, b + 4, 1200, remember);
    if (!n) return;
    n += 4;
    const uint32_t h = hash_n(b, n);
    int at = -1, old = -1;
    for (uint32_t i = 0; i < SHEETS; i++) {
        if (store->sheet[i].state == Q_READY && store->sheet[i].bad && !store->sheet[i].refs && px_ms() - store->sheet[i].at > 300000) sheet_drop(i);      // Try it again
        if (store->sheet[i].state && store->sheet[i].name == h) at = (int)i;
        else if (!store->sheet[i].refs && store->sheet[i].state != Q_LOADING && (old < 0 || store->sheet[i].used < store->sheet[old].used)) old = (int)i;
    }
    if (at < 0) {
        if (old < 0) return;
        sheet_drop((uint32_t)old);
        // As the browser itself, but without its cookies
        size_t agent = 0, k = 0;
        for (size_t i = 0; i + 12 < c->req.head_len; i++) if (c->request[i] == '\n' && px_begins(c->request + i + 1, 11, "user-agent:")) { agent = i + 1; break; }
        if (agent) while (agent + k < c->req.head_len && c->request[agent + k] != '\r' && c->request[agent + k] != '\n' && k < 200) k++;
        n += (size_t)snprintf(b + n, 400, " HTTP/1.1\r\nAccept: text/css,*/*;q=0.1\r\n%.*s%s\r\n", (int)k, agent ? c->request + agent : "", agent ? "\r\n" : "");
        if (!(store->sheet[old].link = px_malloc(n + 1))) return;
        memcpy(store->sheet[old].link, b, n + 1);
        store->sheet[old].name = h; store->sheet[old].state = Q_WANTED;
        at = old;
    }
    for (uint32_t i = 0; i < c->needs; i++) if (c->need[i] == at) return;
    store->sheet[at].refs++; store->sheet[at].used = ++store->used;
    c->need[c->needs++] = (uint8_t)at;
}

static void sheet_done(conn_t *c, bool good)  // Also with a part of it
{
    const uint32_t i = c->sheet - 1u;
    if (!c->sheet) return;
    px_sheet_t *t = c->css ? px_css_end(c->css) : NULL;
    c->css = NULL; c->sheet = 0; c->dos_gone = true;
    store->sheet[i].t = t; store->sheet[i].bad = !good; store->sheet[i].at = px_ms(); store->sheet[i].state = Q_READY;
    if (good) stats.sheets++; else stats.sheets_bad++;
    sheets_tidy();
}

static void sheet_start(void)                 // The next one, if nothing is loading
{
    if (!store || conns[CONNS]) return;
    int next = -1;
    for (uint32_t i = 0; i < SHEETS; i++) if (store->sheet[i].state == Q_WANTED) {
        if (!store->sheet[i].refs) sheet_drop(i);             // The page did not wait for it : when it comes again
        else if (next < 0 || store->sheet[i].used < store->sheet[next].used) next = (int)i;
    }
    if (next < 0) return;
    conn_t *c = px_calloc(1, sizeof *c);
    if (!c) return;
    c->l = &none; c->id = ++next_id; c->last = px_ms(); c->sheet = (uint8_t)(next + 1);
    c->req_n = strlen(store->sheet[next].link);
    memcpy(c->request, store->sheet[next].link, c->req_n);
    px_free(store->sheet[next].link); store->sheet[next].link = NULL;
    store->sheet[next].state = Q_LOADING;
    conns[CONNS] = c;
}

static bool colours_ready(conn_t *c)          // The page is at its body. False : wait
{
    const int64_t now = px_ms();
    if (!c->waits) c->waits = now;
    c->last = now;
    bool all = true;
    for (uint32_t i = 0; i < c->needs; i++) if (store->sheet[c->need[i]].state != Q_READY) all = false;
    if (!all && now - c->waits < STYLE_MS) return false;
    if (now - c->waits > stats.waited_ms) stats.waited_ms = (uint32_t)(now - c->waits);
    c->look.n = 0;
    for (uint32_t i = 0; i < c->needs; i++) if (store->sheet[c->need[i]].t) c->look.sheet[c->look.n++] = store->sheet[c->need[i]].t;
    if (c->clean.css) { c->inside = px_css_end(c->clean.css); c->clean.css = NULL; }
    if (c->inside) c->look.sheet[c->look.n++] = c->inside;
    c->clean.wait = false;
    return true;
}

static bool on_drawing(void *arg, const char *b, uint32_t n, uint32_t back, bool solid, char *to, size_t size)
{
    (void)arg;
    if (!store) return false;
    uint32_t all = n, at = 0;
    for (;;) {                                               // Room for it : the oldest ones go
        uint32_t old = PICS;
        all = n; at = PICS;
        for (uint32_t i = 0; i < PICS; i++) {
            if (!store->pic[i].b) { at = i; continue; }
            all += store->pic[i].n;
            if (old == PICS || store->pic[i].id < store->pic[old].id) old = i;
        }
        if (at < PICS && all <= PICS_KB * 1024u) break;
        if (old == PICS) return false;
        px_free(store->pic[old].b); memset(&store->pic[old], 0, sizeof store->pic[old]);
    }
    if (!(store->pic[at].b = px_malloc(n))) return false;
    memcpy(store->pic[at].b, b, n);
    store->pic[at].n = n; store->pic[at].back = back; store->pic[at].solid = solid; store->pic[at].id = ++store->pic_id;
    snprintf(to, size, "http://" PX_OWN "/svg/%lu.gif", (unsigned long)store->pic_id);
    stats.drawings++;
    return true;
}

static void colours_begin(conn_t *c)          // Before the first byte of a page for MicroWeb
{
    if (!store || !(c->clean.svg = px_malloc(SVG_ROOM))) return;             // Without them, as before
    c->clean.svg_max = SVG_ROOM; c->clean.css = px_css_open();
    c->clean.look = &c->look; c->clean.arg = c; c->clean.sheet = on_sheet; c->clean.picture = on_drawing;
}

static void colours_end(conn_t *c)
{
    px_css_close(c->clean.css); px_css_close(c->css); px_free(c->clean.svg); px_sheet_free(c->inside);
    c->clean.css = c->css = NULL; c->clean.svg = NULL; c->inside = NULL; c->clean.look = NULL;
    for (uint32_t i = 0; i < c->needs; i++) if (store->sheet[c->need[i]].refs) store->sheet[c->need[i]].refs--;
    c->needs = 0;
}

// ---- Connection with the site ----

static err_t site_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    link_t *l = arg;
    (void)err;
    if (!p) { l->closed = true; return ERR_OK; }
    if (p->tot_len > RING - (l->in - l->out)) return ERR_MEM;                // lwIP gives it again later
    for (struct pbuf *q = p; q; q = q->next)
        for (uint16_t i = 0; i < q->len; ) {
            const uint32_t at = l->in % RING;
            uint32_t n = q->len - i;
            if (n > RING - at) n = RING - at;
            memcpy(l->ring + at, (uint8_t *)q->payload + i, n);
            l->in += n; i = (uint16_t)(i + n);
        }
    pbuf_free(p);
    (void)pcb;
    return ERR_OK;
}
static err_t site_connected(void *arg, struct tcp_pcb *pcb, err_t err) { link_t *l = arg; (void)pcb; if (err == ERR_OK) l->connected = true; return ERR_OK; }
static void site_err(void *arg, err_t err) { link_t *l = arg; (void)err; l->pcb = NULL; l->failed = true; }

static int net_recv(void *arg, uint8_t *b, size_t n)
{
    link_t *l = arg;
    const uint32_t have = l->in - l->out, at = l->out % RING;
    if (!have) return l->closed ? PX_CLOSED : l->failed ? PX_ERROR : PX_WAIT;
    if (n > have) n = have;
    if (n > RING - at) n = RING - at;
    memcpy(b, l->ring + at, n);
    l->out += (uint32_t)n;
    if (l->pcb) tcp_recved(l->pcb, (uint16_t)n);
    return (int)n;
}

static int net_send(void *arg, const uint8_t *b, size_t n)
{
    link_t *l = arg;
    if (!l->pcb) return PX_ERROR;
    const size_t room = tcp_sndbuf(l->pcb);
    if (n > room) n = room;
    if (n > 2048) n = 2048;
    if (!n) return PX_WAIT;
    const err_t e = tcp_write(l->pcb, b, (uint16_t)n, TCP_WRITE_FLAG_COPY);
    if (e == ERR_MEM) return PX_WAIT;
    if (e != ERR_OK) return PX_ERROR;
    tcp_output(l->pcb);
    return (int)n;
}

static void link_close(uint32_t i)
{
    link_t *l = links[i];
    links[i] = NULL;
    px_tls_close(l->tls);
    if (l->pcb) {
        tcp_arg(l->pcb, NULL); tcp_recv(l->pcb, NULL); tcp_err(l->pcb, NULL);
        tcp_abort(l->pcb);
    }
    px_free(l);
}

static void site_end(conn_t *c)
{
    for (uint32_t i = 0; i < LINKS; i++) if (links[i] && links[i] == c->l) link_close(i);
    c->l = &none;
    c->dns_ok = c->dns_done = false;
}

bool web_proxy_spare(void)                    // More memory is needed : the oldest one without work goes
{
    int old = -1;
    for (uint32_t i = 0; i < LINKS; i++) if (links[i] && links[i]->parked && (old < 0 || links[i]->since < links[old]->since)) old = (int)i;
    if (old < 0) return false;
    link_close((uint32_t)old);
    return true;
}

static void links_tidy(void)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < LINKS; i++) {
        link_t *l = links[i];
        if (l && l->parked) { if (l->closed || l->failed || !l->pcb || px_ms() - l->since > KEEP_MS) link_close(i); else n++; }
    }
    while (n > LINKS - ALL && web_proxy_spare()) n--;
}

static void site_done(conn_t *c)              // The complete answer was read : the connection can be used again
{
    link_t *l = c->l;
    if (l == &none) return;
    if (!c->ans.keep || !c->body.done || c->body.bad || c->extra || c->raw_at < c->raw_n || l->closed || l->failed || !l->pcb ||
        (c->secure ? px_tls_left(l->tls) : l->in != l->out)) { site_end(c); return; }
    l->parked = l->again = true; l->since = px_ms();
    c->l = &none;
    links_tidy();
}

static bool link_take(conn_t *c)
{
    if (c->fresh || strcmp(c->req.method, "GET")) return false;                 // Only what can be asked twice
    for (uint32_t i = 0; i < LINKS; i++) {
        link_t *l = links[i];
        if (!l || !l->parked || l->closed || l->failed || !l->pcb || l->secure != c->secure || l->port != c->req.port || strcmp(l->host, c->req.host)) continue;
        if (px_ms() - l->since > KEEP_MS) continue;
        l->parked = false; c->l = l; stats.kept++;
        return true;
    }
    return false;
}

static void on_name(const char *name, const ip_addr_t *ip, void *arg)
{
    (void)name;
    const uint32_t id = (uint32_t)(uintptr_t)arg;
    conn_t *c = conns[id >> 8];
    if (!c || c->id != (id & 255) || c->state != S_DNS) return;
    if (ip) { c->ip = *ip; c->dns_ok = true; }
    c->dns_done = true;
}

// ---- Answers made here ----

static bool again(conn_t *c, bool plain);
static void begin(conn_t *c);

// The site closed the kept connection just now, or forgot it : once more with a new one
static bool once_more(conn_t *c)
{
    if (!c->l->again || c->fresh || c->head_n || c->sent_any) return false;
    site_end(c);
    c->fresh = true; stats.kept_lost++;
    begin(c);
    return true;
}

// A sign for a broken picture in the middle of a page helps nobody : nothing is better. False : too late
static bool image_blank(conn_t *c)
{
    static const char h[] = "HTTP/1.1 200 OK\r\nContent-Type: image/gif\r\nContent-Length: 43\r\nConnection: close\r\n\r\n";
    site_end(c);
    stats.images_bad++;
    if (c->img && px_img_blank(c->img)) { c->img_all = c->img_bad = true; c->last = px_ms(); return true; }      // DOS already knows its size
    px_img_close(c->img); c->img = NULL;
    if (c->sent_any) { c->dos_gone = true; return false; }
    memcpy(c->out, h, sizeof h - 1); memcpy(c->out + sizeof h - 1, px_blank, PX_BLANK);
    c->out_n = sizeof h - 1 + PX_BLANK; c->out_at = 0;
    c->state = S_FLUSH;
    return true;
}

static void error_page(conn_t *c, const char *what)
{
    site_end(c);
    if (c->guess == 1 && !c->sent_any) {                     // The site has no https : back to what it said without it
        c->guess = 0;
        if (again(c, true)) return;
    }
    if (c->sheet) { sheet_done(c, false); return; }
    stats.errors++;
    snprintf(stats.last, sizeof stats.last, "%s", what);
    if (c->state == S_IMAGE || (c->state != S_REQUEST && c->req.micro && !c->req.head && !c->sent_any && px_wants_picture(&c->req))) { image_blank(c); return; }
    if (c->sent_any) { c->dos_gone = true; return; }        // Too late for an error page : DOS must see that it is not complete
    char body[700];
    const int n = snprintf(body, sizeof body,
        "<html><head><title>PicoMEM: page not available</title></head><body><h1>This page can't be shown</h1><p>%s.</p>"
        "<p>Site: %s</p><hr><p>This message comes from the PicoMEM.</p></body></html>", what, c->req.host[0] ? c->req.host : "?");
    c->out_n = (size_t)snprintf((char *)c->out, OUT_MAX,
        "HTTP/1.1 502 Error\r\nContent-Type: text/html\r\nContent-Length: %d\r\nConnection: close\r\n\r\n%s", n, body);
    c->out_at = 0;
    c->state = S_FLUSH;
}

static void tls_error(conn_t *c)
{
    char why[80];
    px_tls_reason(c->l->tls, why, sizeof why);
    error_page(c, c->l->closed || c->l->failed ? "The site closed the secure connection" : why);
}

// ---- One step of a connection. True if something was done ----

static void begin(conn_t *c)                 // The request is complete : find the site
{
    char hp[PX_HOST + 8];
    host_port(c, hp, sizeof hp);
    c->secure = !c->plain_only && (c->guess || known(hash(hp)) || c->req.port == 443);
    c->q_n = px_build_request(&c->req, c->request, c->q, REQ_MAX + 512);
    if (!c->q_n) { error_page(c, "The request of the browser is too long"); return; }
    memcpy(c->q + c->q_n, c->request + c->req.head_len, c->req.body_len <= REQ_MAX + 512 - c->q_n ? c->req.body_len : 0);
    if (c->req.body_len > REQ_MAX + 512 - c->q_n) { error_page(c, "This form is too big"); return; }
    c->q_n += c->req.body_len;
    c->q_at = c->head_n = 0;
    c->last = px_ms();
    if (link_take(c)) { c->state = S_SEND; return; }
    c->state = S_DNS;
    uint32_t slot = 0;
    while (slot < ALL && conns[slot] != c) slot++;
    const err_t e = dns_gethostbyname(c->req.host, &c->ip, on_name, (void *)(uintptr_t)(c->id | slot << 8));
    if (e == ERR_OK) c->dns_ok = c->dns_done = true;
    else if (e != ERR_INPROGRESS) c->dns_done = true;
}

static bool again(conn_t *c, bool plain)     // The same page, with or without https
{
    if (c->hops >= 2) return false;
    c->hops++;
    c->plain_only = plain;
    site_end(c);
    begin(c);
    return true;
}

static void put_piece(conn_t *c, const uint8_t *b, size_t n)      // To DOS, as a chunk if needed
{
    if (!n) return;
    if (c->chunked) c->out_n += (size_t)snprintf((char *)c->out + c->out_n, 12, "%X\r\n", (unsigned)n);
    memcpy(c->out + c->out_n, b, n); c->out_n += n;
    if (c->chunked) { memcpy(c->out + c->out_n, "\r\n", 2); c->out_n += 2; }
}

static int site_read(conn_t *c, uint8_t *b, size_t n) { return c->secure ? px_tls_read(c->l->tls, b, n) : net_recv(c->l, b, n); }

static bool step_head(conn_t *c)
{
    if (c->head_n >= HEAD_MAX) { error_page(c, "The answer of the site is too long"); return true; }
    const int r = site_read(c, (uint8_t *)c->head + c->head_n, HEAD_MAX - c->head_n);
    if (r == PX_WAIT) return false;
    if (r < 0) { if (once_more(c)) return true; if (c->secure && r == PX_ERROR) tls_error(c); else error_page(c, "The site closed the connection"); return true; }
    c->head_n += (size_t)r;
    c->last = px_ms();
    for (;;) {
        const size_t h = px_head_end(c->head, c->head_n);
        if (!h) return true;
        const size_t n = px_answer(&c->req, c->head, h, &c->ans, (char *)c->out, OUT_MAX, &c->chunked, remember);
        if (!n) { error_page(c, "The answer of the site is not valid"); return true; }
        if (c->ans.status < 200) { memmove(c->head, c->head + h, c->head_n - h); c->head_n -= h; continue; }   // "Continue"
        if (c->ans.same && c->ans.to_https && !c->secure && again(c, false)) return true;
        if (c->ans.same && c->ans.to_http && c->secure) {
            char hp[PX_HOST + 8];
            host_port(c, hp, sizeof hp);
            forget(hp);
            if (again(c, true)) return true;
        }
        if (c->ans.status == 403 && !c->secure && !c->plain_only && !c->req.port && !strcmp(c->req.method, "GET") && !c->hops) {
            c->guess = 1;                                    // Some sites refuse everything without https
            if (again(c, false)) return true;
        }
        if (c->guess && c->secure) { if (c->ans.status < 400) remember(c->req.host); c->guess = 0; }
        if (c->ans.compressed && !c->ans.no_body) { if (c->ans.image) { image_blank(c); return true; } error_page(c, "The site only sends compressed pages"); return true; }
        if (c->ans.image && n > OUT_MAX - RAW - 32) { error_page(c, "The answer of the site is too long"); return true; }
        if (c->sheet && c->ans.status != 200) { error_page(c, ""); return true; }
        PX_TRACE(c, "head");
        c->out_n = c->sheet ? 0 : n; c->out_at = 0;
        px_body_start(&c->body, &c->ans);
        c->extra = false;
        memset(&c->links, 0, sizeof c->links);
        c->raw_at = h; c->raw_n = c->head_n;             // What came after the head
        memset(&c->clean, 0, sizeof c->clean);
        c->clean.store = (uint8_t *)c->q; c->clean.store_max = sizeof c->q; c->clean.plain_letters = true;            // The request was sent, its place is free
        if (c->ans.clean && c->ans.status == 200 && !c->sheet) colours_begin(c);
        if (c->sheet && !(c->css = px_css_open())) { error_page(c, ""); return true; }
        c->tmp_at = c->tmp_n = 0; c->page_end = false;
        c->state = S_BODY;
        if (c->ans.image) {
            c->img_head = n; c->out_n = 0; c->img_all = c->img_bad = false;
            c->state = S_IMAGE;
            if (c->ans.blank) image_blank(c);
        }
        return true;
    }
}

static bool step_image(conn_t *c)
{
    bool wait = false;                                       // One at a time : there is not memory for two. Its file can come in
    for (int i = 0; i < CONNS; i++) if (conns[i] && conns[i] != c && conns[i]->img && px_img_works(conns[i]->img)) wait = true;
    if (!c->img) {
        c->img = px_img_open(c->ans.length);
        if (!c->img) {
            for (int i = 0; i < CONNS; i++) if (conns[i] && conns[i] != c && conns[i]->img) { c->last = px_ms(); return false; }        // No memory : after the others
            image_blank(c);
            return true;
        }
        if (c->req.points) px_img_points(c->img);
        if (c->req.fit_w) px_img_fit(c->img, c->req.fit_w, c->req.fit_h, c->req.exact);
        if (c->drawing) {                                    // It is here already
            uint32_t k = 0;
            while (k < PICS && store->pic[k].id != c->drawing) k++;
            if (k >= PICS || !px_img_data(c->img, store->pic[k].b, store->pic[k].n)) { image_blank(c); return true; }
            px_img_back(c->img, store->pic[k].back, store->pic[k].solid);
            px_img_end(c->img); c->img_all = true;
        }
    }
    if (wait) {
        c->last = px_ms();
        if (c->img_all || px_img_size(c->img) > AHEAD) return false;
    }
    const int r = wait ? 0 : px_img_step(c->img);
    if (r == 2) for (int i = 0; i < CONNS; i++) if (conns[i] && conns[i] != c && conns[i]->img) { c->last = px_ms(); return false; }          // As above
    if (r < 0 || r == 2) { image_blank(c); return true; }
    const size_t n = wait ? 0 : px_img_read(c->img, c->piece, RAW);
    if (n) {                                                 // Nothing else is in out now, except the head
        c->out_n = c->img_head; c->img_head = 0; c->out_at = 0;
        put_piece(c, c->piece, n);
        if (px_img_done(c->img)) {
            if (c->chunked) { memcpy(c->out + c->out_n, "0\r\n\r\n", 5); c->out_n += 5; }
            PX_TRACE(c, "picture");
            if (!c->img_bad) stats.images++;
            px_img_close(c->img); c->img = NULL;
            c->state = S_FLUSH;
        }
        c->last = px_ms();
        return true;
    }
    if (c->img_all) { c->last = px_ms(); return true; }      // Only calculation
    if (!wait && px_img_full(c->img)) { c->last = px_ms(); return true; }                  // A large file : it is used first
    const uint8_t *b; size_t k, t = 0;
    bool end = false;
    if (!c->body.done && c->raw_at < c->raw_n) {
        b = (const uint8_t *)c->head + c->raw_at; k = c->raw_n - c->raw_at;
        if (k > RAW) k = RAW;
        c->raw_at += k;
    } else {
        const int g = c->body.done ? PX_CLOSED : site_read(c, c->raw, RAW);
        if (g == PX_WAIT) return r > 0;
        end = g < 0;                                         // Cut : what came can still be drawn
        b = c->raw; k = end ? 0 : (size_t)g;
    }
    if (k && px_body(&c->body, b, k, c->tmp, &t) < k) c->extra = true;
    c->last = px_ms();
    if (c->body.bad || (t && !px_img_data(c->img, c->tmp, t))) { image_blank(c); return true; }
    if (end || c->body.done) { PX_TRACE(c, "file"); px_img_end(c->img); c->img_all = true; site_done(c); }
    return true;
}

static void finish(conn_t *c)
{
    if (c->chunked) { memcpy(c->out + c->out_n, "0\r\n\r\n", 5); c->out_n += 5; }
    site_done(c);
    c->state = S_FLUSH;
}

static bool step_page(conn_t *c)             // The simple page can be larger than its source for a moment : a menu can come back
{
    while (OUT_MAX - c->out_n > sizeof c->piece + 32) {
        size_t s;
        bool last = false;
        if (c->clean.wait && !colours_ready(c)) return c->out_n > 0;
        if (c->tmp_at < c->tmp_n) {
            const size_t n = c->tmp_n - c->tmp_at;
            size_t used;
            s = px_reader(&c->clean, c->tmp + c->tmp_at, n < PART ? n : PART, &used, c->simple);
            c->tmp_at += used; stats.clean_in += (uint32_t)used;
        } else if (!c->page_end) return true;
        else { if (c->clean.wait) c->clean.wait = false; s = px_reader_end(&c->clean, c->simple); last = !s; }
        stats.clean_out += (uint32_t)s;
        put_piece(c, c->piece, px_links(&c->links, c->simple, s, c->piece, last, remember));
        if (last) { stats.menus += c->clean.count.menus; stats.hidden += c->clean.count.hidden; finish(c); return true; }
    }
    return true;
}

static bool step_body(conn_t *c)
{
    const uint8_t *b; size_t n;
    bool end = false;
    c->out_n = c->out_at = 0;
    if (c->ans.clean && (c->tmp_at < c->tmp_n || c->page_end)) { c->last = px_ms(); return step_page(c); }
    if (!c->body.done && c->raw_at < c->raw_n) {
        b = (const uint8_t *)c->head + c->raw_at;
        n = c->raw_n - c->raw_at;
        if (n > RAW) n = RAW;
        c->raw_at += n;
    } else {
        int r = c->body.done ? PX_CLOSED : site_read(c, c->raw, RAW);
        if (r == PX_WAIT) return false;
        if (r == PX_ERROR && !(c->body.mode == 0 && c->l->failed)) { if (c->secure) tls_error(c); else error_page(c, "The connection with the site was lost"); return true; }
        if (r < 0) { end = true; r = 0; if (!c->body.done && c->body.mode) { error_page(c, "The site stopped before the end"); return true; } }
        b = c->raw; n = (size_t)r;
    }
    size_t t = 0;
    c->last = px_ms();
    if (n && px_body(&c->body, b, n, c->tmp, &t) < n) c->extra = true;
    if (c->body.bad) { error_page(c, "The answer of the site is not valid"); return true; }
    const bool last = end || c->body.done;
    if (c->sheet) {
        px_css_data(c->css, c->tmp, t);
        c->css_n += (uint32_t)t;
        if (last || c->css_n > SHEET_MAX) { site_done(c); sheet_done(c, true); }
        return true;
    }
    if (c->ans.clean) {
        c->tmp_at = 0; c->tmp_n = t; c->page_end = last;
        return step_page(c);
    }
    if (c->ans.links) put_piece(c, c->piece, px_links(&c->links, c->tmp, t, c->piece, last, remember));
    else put_piece(c, c->tmp, t);
    if (last) finish(c);
    return true;
}

static err_t dos_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err);
static void dos_err(void *arg, err_t err);

static void conn_free(int i)
{
    conn_t *c = conns[i];
    site_end(c);
    sheet_done(c, false);
    colours_end(c);
    px_img_close(c->img);
    if (c->dos) {
        struct tcp_pcb *p = c->dos;
        tcp_arg(p, NULL); tcp_recv(p, NULL); tcp_err(p, NULL);
        if (c->dos_gone || tcp_close(p) != ERR_OK) tcp_abort(p);
    }
    conns[i] = NULL;
    px_free(c);
}

static bool step(int i)
{
    conn_t *c = conns[i];
    const int64_t now = px_ms();
    // MicroWeb only closes its side when it wants nothing more : it left the page. Else a picture that it does not read any more would stop all others for minutes
    if (c->dos_eof && c->req.micro && c->state != S_REQUEST) c->dos_gone = true;
    if (c->dos_gone || (!c->dos && !c->sheet)) { conn_free(i); return true; }
    // A page that does not go on : what is it waiting for ?
    if (c->dos && c->ans.clean && c->state >= S_BODY) {
        if (c->stuck && c->last > c->stuck) {
            if (c->last - c->stuck > stats.stuck_ms) stats.stuck_ms = (uint32_t)(c->last - c->stuck);
            c->stuck = 0;
        } else if (!c->stuck && now - c->last > 4000) {
            c->stuck = c->last ? c->last : 1;
            stats.stuck++;
            if (c->out_at < c->out_n) stats.stuck_out++;
            const int k = snprintf(stats.why, sizeof stats.why, "kind %u, %u waiting, from the site %lu%s%s, ", (unsigned)c->state, (unsigned)(c->out_n - c->out_at), (unsigned long)(c->l->in - c->l->out),
                                   c->l->closed ? " closed" : "", c->l->failed ? " failed" : "");
            web_proxy_line(c->dos, stats.why + k, sizeof stats.why - (size_t)k);
        }
    }
    if (c->dos && c->state >= S_BODY && now - c->last > 2000 && now - c->nudged > 1000) { c->nudged = now; web_proxy_nudge(c->dos); }
    if (c->out_at < c->out_n) {                              // First what DOS did not take yet
        size_t n = tcp_sndbuf(c->dos);
        if (n > c->out_n - c->out_at) n = c->out_n - c->out_at;
        if (n > 1460) n = 1460;
        // mTCP says that there is space again only if its buffer was full to the last byte. With a little space left
        // both sides would wait for a timer, after each 16 KB : so the end is filled exactly.
        const size_t room = web_proxy_room(c->dos);
        if (n > room && now - c->last < (room ? FILL_MS : LOST_MS)) return false;
        const bool fill = n > room && room;
        if (n > room) {
            if (!room && web_proxy_unsent(c->dos)) { if (now - c->last > 5 * DOS_MS) c->dos_gone = true; return false; }
            n = room ? room : 1;                             // More than one byte would not fit in a small space either
        }
        if (n && tcp_write(c->dos, c->out + c->out_at, (uint16_t)n, TCP_WRITE_FLAG_COPY) == ERR_OK) {
            c->out_at += n; c->sent_any = true; c->last = now;
            if (fill) stats.fills++;
            tcp_output(c->dos);
            return true;
        }
        if (now - c->last > DOS_MS) { c->dos_gone = true; stats.dos_slow++; }
        return false;
    }
    if (c->state == S_FLUSH) {
        struct tcp_pcb *p = c->dos;
        PX_TRACE(c, "end");
        tcp_arg(p, NULL); tcp_recv(p, NULL); tcp_err(p, NULL);
        if (tcp_close(p) == ERR_OK) { c->dos = NULL; conn_free(i); return true; }
        tcp_arg(p, c); tcp_recv(p, dos_recv); tcp_err(p, dos_err);         // No memory now : again later, or DOS loses the end
        if (now - c->last > DOS_MS) c->dos_gone = true;
        return false;
    }
    if (now - c->last > (c->state == S_REQUEST ? DOS_MS : c->l->again && !c->fresh && !c->head_n ? 4000 : SITE_MS)) {
        if (once_more(c)) return true;
        if (c->state == S_REQUEST) c->dos_gone = true; else error_page(c, "The site does not answer");
        return true;
    }
    switch (c->state) {
    case S_REQUEST: {
        const int r = px_parse_request(c->request, c->req_n, &c->req);
        if (c->dos_eof && (r == 0 || (r > 0 && c->req_n < c->req.head_len + c->req.body_len))) { c->dos_gone = true; return true; }
        if (r == 0) { if (c->req_n >= REQ_MAX) error_page(c, "The request of the browser is too long"); return false; }
        if (r < 0) { error_page(c, "The PicoMEM does not know this kind of request"); return true; }
        if (c->req.body_len > REQ_MAX - c->req.head_len) { error_page(c, "This form is too big"); return true; }
        if (c->req_n < c->req.head_len + c->req.body_len) return false;
        if (!strcmp(c->req.host, PX_OWN)) {                   // Not a site : one of the drawings
            c->drawing = 0;
            for (size_t k = 5; k < c->req.path_len && c->req.path[k] >= '0' && c->req.path[k] <= '9'; k++) c->drawing = c->drawing * 10 + (uint32_t)(c->req.path[k] - '0');
            uint32_t k = 0;
            while (k < PICS && !(store && c->drawing && store->pic[k].id == c->drawing)) k++;
            if (k >= PICS || c->req.head) { image_blank(c); return true; }
            c->ans.length = store->pic[k].n;
            c->chunked = c->req.http11; c->body.done = true; c->img_all = c->img_bad = false;
            c->img_head = (size_t)snprintf((char *)c->out, OUT_MAX, "HTTP/1.1 200 OK\r\nContent-Type: image/gif\r\n%sConnection: close\r\n\r\n", c->chunked ? "Transfer-Encoding: chunked\r\n" : "");
            c->state = S_IMAGE;
            return true;
        }
        if (!c->sheet) stats.pages++;
        PX_TRACE(c, "asked");
        begin(c);
        return true; }
    case S_DNS: {
        if (!c->dns_done) return false;
        if (!c->dns_ok) { error_page(c, "There is no site with this name, or the network is off"); return true; }
        static uint16_t port;
        links_tidy();
        uint32_t at = 0;
        while (at < LINKS && links[at]) at++;
        link_t *l = at < LINKS ? px_calloc(1, sizeof *l) : NULL;
        if (!l) { error_page(c, "Not enough memory for the connection"); return true; }
        if (!(l->pcb = tcp_new())) { px_free(l); error_page(c, "Too many connections. Try again"); return true; }
        links[at] = c->l = l;
        l->secure = c->secure; l->port = c->req.port; strcpy(l->host, c->req.host);
        tcp_arg(l->pcb, l); tcp_recv(l->pcb, site_recv); tcp_err(l->pcb, site_err);
        err_t e = ERR_USE;
        for (int k = 0; k < 8 && e == ERR_USE; k++) {
            if (!port) { uint8_t b[2] = { 0, 0 }; px_random(b, 2); port = (uint16_t)(b[0] | b[1] << 8); }
            port++;
            e = tcp_bind(l->pcb, IP_ANY_TYPE, (uint16_t)(60000u + port % 4000u));
        }
        if (e == ERR_OK) { web_proxy_port((int)at, (uint16_t)(60000u + port % 4000u)); e = tcp_connect(l->pcb, &c->ip, c->req.port ? c->req.port : c->secure ? 443 : 80, site_connected); }
        if (e != ERR_OK) { error_page(c, "The connection could not be started"); return true; }
        c->state = S_CONNECT;
        return true; }
    case S_CONNECT:
        if (c->l->failed) {
            // Nothing at the http door : some sites only have the other one
            if (!c->secure && !c->plain_only && !c->req.port && c->hops < 2) { c->guess = 2; again(c, false); return true; }
            error_page(c, "The site refused the connection"); return true;
        }
        if (!c->l->connected) return false;
        c->last = now;
        if (!c->secure) { c->state = S_SEND; return true; }
        c->state = S_TLS;
        return true;
    case S_TLS: {
        link_t *l = c->l;
        if (!l->tls) {
            if (!px_utc()) return false;                      // Waits for the clock, up to SITE_MS
            if (!tls_ready && !tls_failed) { const int r = px_tls_start(); if (r < 0) tls_failed = true; else { tls_ready = true; stats.bad_ca = (uint32_t)r; } c->last = px_ms(); return true; }
            const px_io_t io = { l, net_send, net_recv };
            l->tls = tls_ready ? px_tls_open(c->req.host, &io) : NULL;
            if (!l->tls) { error_page(c, "Not enough memory for a secure connection"); return true; }
            stats.secure++;
        }
        const uint32_t in = l->in, out = l->out;
        const int r = px_tls_handshake(l->tls);
        if (in != l->in || out != l->out) c->last = now;
        if (r == PX_OK) { c->state = S_SEND; return true; }
        if (r != PX_WAIT) { if (!px_tls_offered(l->tls) || !again(c, false)) tls_error(c); return true; }   // Once more without the remembered session
        return true; }                                        // Can be in the middle of a calculation
    case S_SEND: {
        const int r = c->secure ? px_tls_write(c->l->tls, (uint8_t *)c->q + c->q_at, c->q_n - c->q_at) : net_send(c->l, (uint8_t *)c->q + c->q_at, c->q_n - c->q_at);
        if (r == PX_WAIT) return false;
        if (r < 0) { if (!once_more(c)) error_page(c, "The site closed the connection"); return true; }
        c->q_at += (size_t)r; c->last = now;
        if (c->q_at >= c->q_n) { c->state = S_HEAD; PX_TRACE(c, "sent"); }
        return true; }
    case S_HEAD: return step_head(c);
    case S_BODY: return step_body(c);
    case S_IMAGE: return step_image(c);
    }
    return false;
}

// ---- Connection with DOS ----

static err_t dos_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    conn_t *c = arg;
    (void)err;
    if (!p) { c->dos_eof = true; return ERR_OK; }             // Nothing more to send, but it can still wait for the answer
    tcp_recved(pcb, p->tot_len);
    if (c->state == S_REQUEST) {                              // Nothing more is expected later
        const size_t room = REQ_MAX - c->req_n, n = p->tot_len < room ? p->tot_len : room;
        pbuf_copy_partial(p, c->request + c->req_n, (uint16_t)n, 0);
        c->req_n += n;
        c->last = px_ms();
    }
    pbuf_free(p);
    return ERR_OK;
}
static void dos_err(void *arg, err_t err) { conn_t *c = arg; (void)err; stats.dos_reset++; c->dos = NULL; c->dos_gone = true; }

static conn_t *next_conn;                    // While pages load : memory for one more connection, or a large picture takes all of it

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb) return ERR_VAL;
    int free_at = -1, old = -1;                               // All used : the browser was closed without the end of its pages
    for (int i = 0; i < CONNS; i++) {
        if (!conns[i]) free_at = i;
        else if (conns[i]->dos_eof && (old < 0 || conns[i]->last < conns[old]->last)) old = i;
    }
    if (free_at < 0) {
        for (int i = 0; old < 0 && i < CONNS; i++) if (px_ms() - conns[i]->last > 5000) old = i;
        if (old >= 0) {
            stats.ended++; stats.ended_state = conns[old]->state; stats.ended_page = conns[old]->dos && conns[old]->ans.clean && !conns[old]->dos_eof;
            conns[old]->dos_gone = true; conn_free(old);
        }
    }
    for (int i = 0; i < CONNS; i++) {
        if (conns[i]) continue;
        conn_t *c = px_calloc(1, sizeof *c);
        if (!c && next_conn) { c = next_conn; next_conn = NULL; memset(c, 0, sizeof *c); }
        if (!c) break;
        c->l = &none; c->dos = pcb; c->id = ++next_id; c->last = px_ms();
        conns[i] = c;
        tcp_arg(pcb, c); tcp_recv(pcb, dos_recv); tcp_err(pcb, dos_err);
        tcp_nagle_disable(pcb);
        return ERR_OK;
    }
    stats.refused++;
    tcp_abort(pcb);
    return ERR_ABRT;
}

bool web_proxy_start(struct netif *dos)
{
    if (!secure_hosts && !(secure_hosts = px_calloc(HOSTS, sizeof *secure_hosts))) return false;
    if (!store) store = px_calloc(1, sizeof *store);          // Without it : no colours
    struct tcp_pcb *p = tcp_new();
    if (!p) return false;
    if (dos) tcp_bind_netif(p, dos);
    if (tcp_bind(p, IP_ANY_TYPE, PROXY_PORT) != ERR_OK) { tcp_close(p); return false; }
    struct tcp_pcb *l = tcp_listen_with_backlog(p, CONNS);
    if (!l) { tcp_close(p); return false; }
    tcp_accept(l, on_accept);
    return true;
}

bool web_proxy_busy(void) { for (uint32_t i = 0; i < ALL; i++) if (conns[i]) return true; for (uint32_t i = 0; i < LINKS; i++) if (links[i]) return true; return false; }

void web_proxy_poll(void)
{
    bool any = false, room = false;
    for (int i = 0; i < CONNS; i++) if (conns[i]) any = true; else room = true;
    if (any && room && !next_conn) next_conn = px_malloc(sizeof *next_conn);
    else if (!any && next_conn) { px_free(next_conn); next_conn = NULL; }
    static int first;
    first = (first + 1) % (int)ALL;
    sheet_start();
    links_tidy();
    const int64_t start = px_ms();
    for (int k = 0; k < (int)ALL; k++) {
        const int i = (first + k) % (int)ALL;
        for (int n = 0; n < 8 && conns[i] && !web_proxy_hurry() && px_ms() - start < 4; n++) {
            const uint8_t state = conns[i]->state;
            const int64_t t = px_ms();
            const bool more = step(i);
            const uint32_t ms = (uint32_t)(px_ms() - t);
            if (ms > stats.longest_ms) { stats.longest_ms = ms; stats.longest_state = state; }
            if (!more || state == S_TLS) break;
        }
    }
}

int web_proxy_report(char *b, size_t size)
{
    const int n = snprintf(b, size, "Web helper: %lu pages, %lu secure connections (%lu short), %lu used again (%lu lost), %lu errors (last: %s), longest step %lu ms (kind %lu), authorities not read %lu\n",
                    (unsigned long)stats.pages, (unsigned long)stats.secure, (unsigned long)px_tls_resumed, (unsigned long)stats.kept, (unsigned long)stats.kept_lost, (unsigned long)stats.errors, stats.last[0] ? stats.last : "none",
                    (unsigned long)stats.longest_ms, (unsigned long)stats.longest_state, (unsigned long)stats.bad_ca);
    if (n < 0 || (size_t)n >= size) return n;
    const int m = n + snprintf(b + n, size - (size_t)n, "MicroWeb: %lu pictures, %lu not possible, pages %lu KB made %lu KB, %lu menus moved to the end, %lu hidden parts, buffer of DOS filled %lu times\n", (unsigned long)stats.images,
                        (unsigned long)stats.images_bad, (unsigned long)(stats.clean_in / 1024), (unsigned long)(stats.clean_out / 1024),
                        (unsigned long)stats.menus, (unsigned long)stats.hidden, (unsigned long)stats.fills);
    if (m < 0 || (size_t)m >= size) return m;
    uint32_t kept = 0;
    for (uint32_t i = 0; store && i < SHEETS; i++) kept += px_sheet_size(store->sheet[i].t);
    const int k = m + snprintf(b + m, size - (size_t)m, "Connections of DOS: %lu refused, %lu ended for a new one (last: kind %lu, page %lu), %lu reset by DOS, %lu too slow\n", (unsigned long)stats.refused,
                        (unsigned long)stats.ended, (unsigned long)stats.ended_state, (unsigned long)stats.ended_page, (unsigned long)stats.dos_reset, (unsigned long)stats.dos_slow);
    if (k < 0 || (size_t)k >= size) return k;
    const int s = k + snprintf(b + k, size - (size_t)k, "Pages that waited: %lu, for DOS %lu, longest %lu ms. Last: %s\n", (unsigned long)stats.stuck, (unsigned long)stats.stuck_out, (unsigned long)stats.stuck_ms, stats.why[0] ? stats.why : "none");
    if (s < 0 || (size_t)s >= size) return s;
    return s + snprintf(b + s, size - (size_t)s, "Colours: %lu style sheets, %lu not possible, tables %lu bytes, longest wait %lu ms, %lu drawings in pages\n", (unsigned long)stats.sheets,
                        (unsigned long)stats.sheets_bad, (unsigned long)kept, (unsigned long)stats.waited_ms, (unsigned long)stats.drawings);
}
