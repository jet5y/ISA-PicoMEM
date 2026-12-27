/* PicoMEM web page : small HTTP server on the lwIP raw API.
 *
 * Everything here (lwIP callbacks included) runs in the Core 0 main loop, like
 * the BIOS commands, so the SD and FatFs are never used by two codes at once.
 * Each poll does a small amount of work, to not delay the PC commands.
 */
#include "web_server.h"
#include "web_util.h"
#include <stdio.h>
#include <string.h>
#include "lwip/tcp.h"
#include "lwip/sys.h"
#include "ff.h"

// Provided by the board code : SD bus sharing with the PSRAM
extern bool PM_EnableSD(void);
extern bool PM_PICO_EnablePSRAM(void);

#define WEB_CONNS        4
#define WEB_OUT_SIZE     4096      // Multiple of 512 : The file sectors are read directly to it
#define WEB_LINE_SIZE    640
#define WEB_PATH_SIZE    512
#define WEB_ENTRIES_POLL 8         // Max directory entries read per poll
#define WEB_TIMEOUT_MS   15000     // Connection closed after this time without progress
#define WEB_FILE_TIMEOUT_MS 60000  // Same, during a download (Browser waiting for its user or disk)
#define WEB_MAX_FAILS    5         // Wrong passwords before a pause
#define WEB_LOCK_MS      30000

typedef enum { ST_FREE = 0, ST_HEADERS, ST_START, ST_LIST, ST_TAIL, ST_FILE, ST_FLUSH } web_state_t;

typedef struct {
    struct tcp_pcb *pcb;
    web_state_t state;
    uint32_t last_ms;              // Last progress
    bool first_line, is_get, bad, authed, auth_sent, dir_open, file_open, list_err;
    uint16_t line_len;
    bool line_long;
    char line[WEB_LINE_SIZE];
    char path[WEB_PATH_SIZE];
    union { DIR dir; FIL file; };  // See dir_open and file_open
    FSIZE_t left;                  // Bytes of the file still to read
    uint16_t out_len, out_pos;
    _Alignas(4) char out[WEB_OUT_SIZE];
} web_conn_t;

static web_conn_t conns[WEB_CONNS];
static char web_password[64];
static unsigned fails;
static uint32_t lock_start;
static bool locked;

#define SEC_HEADERS \
    "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n" \
    "Referrer-Policy: no-referrer\r\n" \
    "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'\r\n" \
    "Connection: close\r\n"

static const char page_head[] =
    "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n" SEC_HEADERS "\r\n"
    "<!DOCTYPE html><html lang=en><meta charset=utf-8><meta name=viewport content='width=device-width'>"
    "<title>PicoMEM SD card</title><style>"
    "body{font:16px system-ui,sans-serif;max-width:52rem;margin:2rem auto;padding:0 1rem;color:#1c2733;background:#f6f7f9}"
    "h1{font-size:1.3rem}nav{overflow-wrap:anywhere;margin-bottom:1rem}table{width:100%;border-collapse:collapse;background:#fff}"
    "td,th{padding:.5rem .7rem;border-bottom:1px solid #dde2e8;text-align:left;overflow-wrap:anywhere}"
    "td+td,th+th{text-align:right;white-space:nowrap}a{color:#0b5cad}"
    "@media(prefers-color-scheme:dark){body{color:#dde4ec;background:#14181d}table{background:#1c2229}"
    "td,th{border-color:#323b45}a{color:#7db8f5}}"
    "</style><h1>PicoMEM SD card</h1><nav>";

static const char page_table[] =
    "</nav><table><thead><tr><th>Name<th>Size<th>Modified</thead><tbody id=t>";

static const char page_tail[] =
    "</table><p>Click a file to download it. Don't use a disk image on the PC while it is downloading.</p><script>var t=document.getElementById('t'),r=[].slice.call(t.rows);"
    "r.sort(function(a,b){return b.dataset.d-a.dataset.d||"
    "a.cells[0].textContent.localeCompare(b.cells[0].textContent,undefined,{numeric:true})});"
    "r.forEach(function(x){t.appendChild(x)});</script>";

static bool expired(uint32_t since, uint32_t ms) { return (uint32_t)(sys_now() - since) >= ms; }

static void conn_release(web_conn_t *c)
{
    if (c->dir_open) { PM_EnableSD(); f_closedir(&c->dir); PM_PICO_EnablePSRAM(); c->dir_open = false; }
    if (c->file_open) { PM_EnableSD(); f_close(&c->file); PM_PICO_EnablePSRAM(); c->file_open = false; }
    c->pcb = NULL;
    c->state = ST_FREE;
}

static void pcb_detach(struct tcp_pcb *pcb)
{
    tcp_arg(pcb, NULL); tcp_recv(pcb, NULL); tcp_err(pcb, NULL);
}

static void conn_close(web_conn_t *c)
{
    struct tcp_pcb *pcb = c->pcb;
    pcb_detach(pcb);
    conn_release(c);
    if (tcp_close(pcb) != ERR_OK) tcp_abort(pcb);
}

// Cut the connection : The browser reports a failed download, not a complete file
static void conn_abort(web_conn_t *c)
{
    struct tcp_pcb *pcb = c->pcb;
    pcb_detach(pcb);
    conn_release(c);
    tcp_abort(pcb);
}

static void set_out(web_conn_t *c, const web_out_t *o) { c->out_len = (uint16_t)o->len; c->out_pos = 0; }

static void reply_error(web_conn_t *c, const char *status, const char *extra, const char *text)
{
    int n = snprintf(c->out, sizeof c->out,
                     "HTTP/1.1 %s\r\nContent-Type: text/plain; charset=utf-8\r\n%s" SEC_HEADERS "\r\n%s\n",
                     status, extra, text);
    c->out_len = (uint16_t)n; c->out_pos = 0;
    c->state = ST_FLUSH;
}

static void build_head(web_conn_t *c)
{
    web_out_t o;
    web_out_init(&o, c->out, sizeof c->out);
    web_out_str(&o, page_head);
    web_out_html(&o, c->path);
    if (c->path[1]) {                        // Not the root : Link to the parent folder
        static char up[WEB_PATH_SIZE];       // Not on the stack : 2KB only
        strcpy(up, c->path);
        char *s = strrchr(up, '/');
        if (s == up) s++;
        *s = 0;
        web_out_str(&o, " &nbsp; <a href=\"/?d=");
        web_out_url(&o, up);
        web_out_str(&o, "\">Up one folder</a>");
    }
    web_out_str(&o, page_table);
    if (!o.ok) { reply_error(c, "400 Bad Request", "", "Folder name too long"); return; }
    c->state = ST_LIST;
    set_out(c, &o);
}

static void num_text(char *t, unsigned long long v)   // The small printf may not support 64 bits
{
    char d[24]; int n = 0;
    do { d[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) *t++ = d[--n];
    *t = 0;
}

// Open the file "full" and prepare the answer header
static void start_file(web_conn_t *c, const char *full)
{
    static FILINFO fi;                       // Too big for the stack
    char size[24];
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) {
        fr = c->path[1] ? f_stat(full, &fi) : FR_NO_FILE;
        // Checked with the real name on the SD, not with the requested one
        if (fr == FR_OK && ((fi.fattrib & AM_DIR) || web_name_hidden(fi.fname) || web_name_hidden(fi.altname))) fr = FR_NO_FILE;
        if (fr == FR_OK) fr = f_open(&c->file, full, FA_READ);
        c->file_open = fr == FR_OK;
    }
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK) {
        if (fr == FR_NO_PATH || fr == FR_NO_FILE || fr == FR_INVALID_NAME) reply_error(c, "404 Not Found", "", "File not found");
          else reply_error(c, "503 Service Unavailable", "", "The SD card can't be read");
        return;
    }
    c->left = f_size(&c->file);
    num_text(size, c->left);

    web_out_t o;
    web_out_init(&o, c->out, sizeof c->out);
    web_out_str(&o, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n" SEC_HEADERS "Content-Length: ");
    web_out_str(&o, size);
    web_out_str(&o, "\r\nContent-Disposition: attachment; filename*=UTF-8''");
    web_out_url(&o, fi.fname);               // Everything special is escaped
    web_out_str(&o, "\r\n\r\n");
    if (!o.ok) { reply_error(c, "400 Bad Request", "", "File name too long"); return; }
    c->state = c->left ? ST_FILE : ST_FLUSH;
    set_out(c, &o);
}

// Read the next part of the file. False if the SD can't be read
static bool build_file(web_conn_t *c)
{
    UINT want = c->left < sizeof c->out ? (UINT)c->left : sizeof c->out, got = 0;
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) fr = f_read(&c->file, c->out, want, &got);
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK || got != want) return false;
    c->left -= got;
    c->out_len = (uint16_t)got; c->out_pos = 0;
    if (!c->left) c->state = ST_FLUSH;
    return true;
}

static void start_response(web_conn_t *c)
{
    if (c->bad)     { reply_error(c, "400 Bad Request", "", "Bad request"); return; }
    if (!c->is_get) { reply_error(c, "405 Method Not Allowed", "Allow: GET\r\n", "This page is read only"); return; }
    if (locked && expired(lock_start, WEB_LOCK_MS)) { locked = false; fails = 0; }
    if (locked)     { reply_error(c, "429 Too Many Requests", "Retry-After: 30\r\n", "Too many wrong passwords, wait 30 seconds"); return; }
    if (!c->authed) {
        if (c->auth_sent && ++fails >= WEB_MAX_FAILS) { locked = true; lock_start = sys_now(); }
        reply_error(c, "401 Unauthorized", "WWW-Authenticate: Basic realm=\"PicoMEM\", charset=\"UTF-8\"\r\n", "Password needed");
        return;
    }
    fails = 0;
    // The request line was "/path?query", now in c->path
    char *q = strchr(c->path, '?');
    if (q) *q++ = 0;
    if (strcmp(c->path, "/") != 0) { reply_error(c, "404 Not Found", "", "Not found"); return; }
    bool file = q && strncmp(q, "f=", 2) == 0;
    if (file || (q && strncmp(q, "d=", 2) == 0)) {
        char *amp = strchr(q, '&');
        if (amp) *amp = 0;
        memmove(c->path, q + 2, strlen(q + 2) + 1);
        if (!web_url_decode(c->path) || !web_path_ok(c->path)) { reply_error(c, "400 Bad Request", "", "Bad file or folder name"); return; }
    }

    static char full[WEB_PATH_SIZE + 2];     // Not on the stack : 2KB only
    strcpy(full, "0:");
    strcat(full, c->path);
    if (file) { start_file(c, full); return; }
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) fr = f_opendir(&c->dir, full);
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK) {
        if (fr == FR_NO_PATH || fr == FR_NO_FILE || fr == FR_INVALID_NAME) reply_error(c, "404 Not Found", "", "Folder not found");
          else reply_error(c, "503 Service Unavailable", "", "The SD card can't be read");
        return;
    }
    c->dir_open = true;
    build_head(c);
}

// False if there is not enough space left in the buffer : Retry with an empty one
static bool add_entry(web_conn_t *c, web_out_t *o, const FILINFO *f)
{
    if (web_name_hidden(f->fname) || web_name_hidden(f->altname)) return true;
    bool dir = (f->fattrib & AM_DIR) != 0;
    size_t mark = o->len;
    char t[48];

    web_out_str(o, dir ? "<tr data-d=1><td><a href=\"/?d=" : "<tr data-d=0><td><a href=\"/?f=");
    if (c->path[1]) web_out_url(o, c->path);
    web_out_str(o, "/");
    web_out_url(o, f->fname);
    web_out_str(o, "\">");
    web_out_html(o, f->fname);
    web_out_str(o, dir ? "/</a><td>" : "</a><td>");
    if (!dir) {
        unsigned long long s = (unsigned long long)f->fsize;
        if (s < 1024)              snprintf(t, sizeof t, "%u B", (unsigned)s);
        else if (s < 1024 * 1024)  snprintf(t, sizeof t, "%u KB", (unsigned)((s + 1023) / 1024));
        else                       snprintf(t, sizeof t, "%u.%u MB", (unsigned)(s >> 20), (unsigned)(((s & 0xFFFFF) * 10) >> 20));
        web_out_str(o, t);
    }
    if (f->fdate) snprintf(t, sizeof t, "<td>%04u-%02u-%02u %02u:%02u\n", (f->fdate >> 9) + 1980u, (f->fdate >> 5) & 15u,
                           f->fdate & 31u, (f->ftime >> 11) & 31u, (f->ftime >> 5) & 63u);
      else strcpy(t, "<td>\n");
    web_out_str(o, t);

    if (!o->ok) {
        o->len = mark; o->ok = true;
        if (mark) return false;
        web_out_str(o, "<tr data-d=0><td>(Name too long to display)<td><td>\n");
    }
    return true;
}

static void build_tail(web_conn_t *c, web_out_t *o)
{
    if (c->list_err) web_out_str(o, "<tr data-d=0><td>SD card error, the list is not complete<td><td>");
    web_out_str(o, page_tail);
    c->state = ST_FLUSH;
}

// Read some more of the folder
static void build_list(web_conn_t *c)
{
    static FILINFO fi;                       // Too big for the stack
    web_out_t o;
    web_out_init(&o, c->out, sizeof c->out);
    if (c->state == ST_TAIL) { build_tail(c, &o); set_out(c, &o); return; }
    FRESULT fr = FR_NOT_READY;
    bool end = false;

    if (PM_EnableSD()) {
        for (int i = 0; i < WEB_ENTRIES_POLL; i++) {
            DIR before = c->dir;
            fr = f_readdir(&c->dir, &fi);
            if (fr != FR_OK || fi.fname[0] == 0) { end = true; break; }
            if (!add_entry(c, &o, &fi)) { c->dir = before; break; }
        }
        if (end) { f_closedir(&c->dir); c->dir_open = false; }
    } else end = true;
    PM_PICO_EnablePSRAM();

    if (end) {
        if (o.size - o.len < sizeof page_tail + 100) { set_out(c, &o); c->list_err = fr != FR_OK; c->state = ST_TAIL; return; }
        c->list_err = fr != FR_OK;
        build_tail(c, &o);
    }
    set_out(c, &o);
}

static void parse_line(web_conn_t *c)
{
    char *l = c->line;
    if (c->first_line) {
        c->first_line = false;
        char *url = strchr(l, ' ');
        if (c->line_long || !url) { c->bad = true; return; }
        *url++ = 0;
        c->is_get = strcmp(l, "GET") == 0;
        char *end = strchr(url, ' ');
        if (!end || strncmp(end + 1, "HTTP/1.", 7) != 0) { c->bad = true; return; }
        *end = 0;
        if (url[0] != '/' || strlen(url) >= sizeof c->path) { c->bad = true; return; }
        strcpy(c->path, url);
        return;
    }
    static const char h[] = "authorization:";
    for (int i = 0; h[i]; i++) {
        char ch = l[i];
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
        if (ch != h[i]) return;
    }
    l += sizeof h - 1;
    while (*l == ' ') l++;
    c->auth_sent = true;
    c->authed = !c->line_long && web_password_ok(l, web_password);
}

static void feed(web_conn_t *c, const char *d, size_t n)
{
    for (; n && c->state == ST_HEADERS; n--, d++) {
        if (*d == '\n') {
            if (c->line_len && c->line[c->line_len - 1] == '\r') c->line_len--;
            c->line[c->line_len] = 0;
            if (c->line_len == 0 && !c->line_long && !c->first_line) c->state = ST_START;   // End of the headers : Answer from the poll
              else if (c->line_len || c->line_long) parse_line(c);
            c->line_len = 0; c->line_long = false;
        } else if (c->line_len < sizeof c->line - 1) c->line[c->line_len++] = *d;
          else c->line_long = true;
    }
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    web_conn_t *c = (web_conn_t *)arg;
    (void)err;
    if (!p) {                                // Closed by the browser
        if (c && c->state == ST_HEADERS) c->state = ST_FLUSH;   // Nothing to send : Closed by the next poll
        return ERR_OK;                       // Otherwise, finish to send the answer
    }
    tcp_recved(pcb, p->tot_len);
    if (c) {
        if (c->state == ST_HEADERS) c->last_ms = sys_now();
        for (struct pbuf *q = p; q; q = q->next) feed(c, (const char *)q->payload, q->len);
    }
    pbuf_free(p);
    return ERR_OK;
}

static void on_err(void *arg, err_t err)     // The pcb is already freed by lwIP
{
    (void)err;
    if (arg) conn_release((web_conn_t *)arg);
}

static err_t on_accept(void *arg, struct tcp_pcb *pcb, err_t err)
{
    (void)arg;
    if (err != ERR_OK || !pcb) return ERR_VAL;
    for (int i = 0; i < WEB_CONNS; i++) {
        web_conn_t *c = &conns[i];
        if (c->state != ST_FREE) continue;
        memset(c, 0, sizeof *c);
        c->pcb = pcb; c->state = ST_HEADERS; c->first_line = true; c->last_ms = sys_now();
        tcp_arg(pcb, c); tcp_recv(pcb, on_recv); tcp_err(pcb, on_err);
        return ERR_OK;
    }
    tcp_abort(pcb);
    return ERR_ABRT;
}

bool web_server_start(const char *password)
{
    if (!password || !password[0] || strlen(password) >= sizeof web_password) return false;
    strcpy(web_password, password);
    struct tcp_pcb *l = tcp_new_ip_type(IPADDR_TYPE_V4);
    if (!l) return false;
    if (tcp_bind(l, IP4_ADDR_ANY, 80) != ERR_OK) { tcp_abort(l); return false; }
    struct tcp_pcb *ll = tcp_listen_with_backlog(l, WEB_CONNS);
    if (!ll) { tcp_abort(l); return false; }
    tcp_accept(ll, on_accept);
    return true;
}

void web_server_poll(void)
{
    static int turn;
    for (int i = 0; i < WEB_CONNS; i++) {    // One connection per poll, the next one in use
        turn = (turn + 1) % WEB_CONNS;
        if (conns[turn].state != ST_FREE) break;
    }
    web_conn_t *c = &conns[turn];
    if (c->state == ST_FREE) return;

    if (expired(c->last_ms, c->file_open ? WEB_FILE_TIMEOUT_MS : WEB_TIMEOUT_MS)) {
        conn_abort(c);
        return;
    }
    if (c->state == ST_HEADERS) return;
    if (c->state == ST_START) { start_response(c); return; }

    if (c->out_pos == c->out_len) {
        if (c->state == ST_FLUSH) { conn_close(c); return; }
        if (c->state == ST_FILE) { if (!build_file(c)) { conn_abort(c); return; } }
          else build_list(c);
    }
    uint16_t n = c->out_len - c->out_pos, room = tcp_sndbuf(c->pcb);
    if (n > room) n = room;
    if (n && tcp_write(c->pcb, c->out + c->out_pos, n, TCP_WRITE_FLAG_COPY) == ERR_OK) {
        c->out_pos += n;
        c->last_ms = sys_now();
        tcp_output(c->pcb);
    }
}
