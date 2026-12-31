/* PicoMEM web page : small HTTP server on the lwIP raw API.
 *
 * Everything here (lwIP callbacks included) runs in the Core 0 main loop, like
 * the BIOS commands, so the SD and FatFs are never used by two codes at once.
 * Each poll does a small amount of work, to not delay the PC commands.
 */
#if PM_WEB_PSRAM
#include "psram_cached.h"
#endif
#include "web_server.h"
#include "web_util.h"
#include "web_guard.h"
#include "web_floppy.h"
#include "../pm_libs/pm_soundcfg.h"
#include "../pm_libs/pm_update.h"
#include "../pm_libs/pm_uf2.h"
#include "../pm_libs/pm_undo.h"
#include "web_samefile.h"
#include "web_blank.h"
#include "web_screen.h"
#include "../pm_libs/pm_setcfg.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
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
#define WEB_DRAIN_MS     5000      // Refused upload : closed if the browser sends nothing during this time
#define WEB_DRAIN_MAX_MS 90000     // Same, max time if it is still sending. Closed before the end, the browser does not show the reason
#define UP_RING          8192      // Power of 2, more than the TCP window
#define UP_BLOCK         4096      // Written to the SD at once
#define UP_TMP           "0:/" WEB_TMP_NAME
#define MK_STEP          8192u     // New image : sectors reserved in one poll (4 MB)
#define BK_AREA          65536u    // Backup : the browser can ask to skip areas of this size (Free space of DOS)
#define BK_EMPTY_MS      8         // Backup : max time reading empty blocks in one poll

typedef enum { ST_FREE = 0, ST_HEADERS, ST_START, ST_PAGE, ST_HEAD, ST_LIST, ST_TAIL, ST_FILE, ST_BACKUP, ST_UPLOAD, ST_MAKE, ST_COPY, ST_CHECK, ST_SCREEN, ST_FLUSH } web_state_t;

typedef struct {
    struct tcp_pcb *pcb;
    web_state_t state;
    uint32_t last_ms;              // Last progress
    uint32_t drain_ms;             // Start of the wait for the end of a refused upload, 0 if not started
    bool first_line, is_get, bad, authed, auth_sent, dir_open, file_open, list_err;
    bool is_post, our_page, has_len, eof, bk_send, part;
    uint16_t line_len;
    bool line_long;
    char line[WEB_LINE_SIZE];
    char path[WEB_PATH_SIZE];
    union { DIR dir; FIL file; };  // See dir_open and file_open
    uint64_t left;                 // Bytes of the file still to read, or to write (Upload)
    uint64_t bk_end;               // Backup : end of the part in the file
    uint64_t body_in;              // Bytes of the request body still to receive
    uint16_t out_len, out_pos;
    uint32_t tail_pos;             // The page can be bigger than 64 KB
    _Alignas(4) char bk_head[4];   // Backup : before the data in out
    uint8_t bk_map[WEB_BACKUP_PART / BK_AREA / 8];  // Backup : areas to read, the others are free space
    _Alignas(4) char out[WEB_OUT_SIZE];
} web_conn_t;

static web_conn_t conns[WEB_CONNS];

/* One upload at a time. The data goes to a temporary file, renamed when complete,
 * and an existing file is never replaced : A disk image used by the PC can't be damaged.
 * The received data is acknowledged once written, so the ring can't overflow. */
static web_conn_t *up_owner;
static FIL up_file;
static bool up_open;
static web_blank_t mk;                       // New hard disk image, made with up_file
static uint32_t mk_size, mk_done;            // Sectors reserved on the SD, sectors written
static uint32_t up_head, up_tail;
/* Disk image sent without the free space of DOS, or copied on the SD. up_map : areas of BK_AREA to write */
#define UP_MAP 4096u                         // 2 GB
static uint8_t (*cp_maps)[UP_MAP];           // 2 maps, only during a copy : the RAM is also needed by the CD images
                                             // Also the data buffer of the copy to a bigger disk
#define CP_BYTES (2 * UP_MAP)
#define up_map  cp_maps[0]
#define cp_done cp_maps[1]
static uint32_t up_size, up_pos, up_room;    // Image, position in it, space already reserved. In bytes
static uint8_t up_step;                      // 0 : Normal upload
static bool cp_live;                         // The PC uses the image that is copied
static bool cp_grow;                         // Copy to a bigger disk
static uint32_t gr_src, gr_dst, gr_left;     // Record in progress, in sectors
static uint32_t gr_total, gr_done;           // Sectors of the files to copy, copied
static uint8_t gr_type;
static uint64_t cp_total;                    // Bytes copied
static uint32_t cp_ms;
_Alignas(4) static uint8_t up_ring[UP_RING];
#if TCP_WND > UP_RING
#error "UP_RING too small"
#endif
static pm_uf2_t fw;                          // Firmware file being checked
static web_conn_t *fw_owner;
static bool fw_go;                           // Checked : Restart when the answer is sent
static uint32_t fw_go_ms;
static char web_password[64];
static unsigned fails;
static uint32_t lock_start;
static bool locked;

#define SEC_HEADERS \
    "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\n" \
    "Referrer-Policy: no-referrer\r\n" \
    "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self' https://api.github.com/repos/jet5y/ISA-PicoMEM/releases/latest https://raw.githubusercontent.com/jet5y/ISA-PicoMEM/firmware/\r\n" \
    "Connection: close\r\n"

#define HTTP_PAGE "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n" SEC_HEADERS "\r\n"
#include "web_page.h"                        // page_head ... page_tail, from page.html

static bool expired(uint32_t since, uint32_t ms) { return (uint32_t)(sys_now() - since) >= ms; }

// Forget the upload and delete the temporary file
static void up_cancel(void)
{
    if (up_open) {
        PM_EnableSD();
        f_close(&up_file);
        f_unlink(UP_TMP);
        PM_PICO_EnablePSRAM();
        up_open = false;
    }
    free(cp_maps);
    cp_maps = NULL;
    up_owner = NULL;
}

static void conn_release(web_conn_t *c)
{
    if (c->dir_open) { PM_EnableSD(); f_closedir(&c->dir); PM_PICO_EnablePSRAM(); c->dir_open = false; }
    if (c->file_open) { PM_EnableSD(); f_close(&c->file); PM_PICO_EnablePSRAM(); c->file_open = false; }
    if (up_owner == c) up_cancel();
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
    if (n >= (int)sizeof c->out) n = sizeof c->out - 1;      // Long report : cut
    c->out_len = (uint16_t)n; c->out_pos = 0;
    c->state = ST_FLUSH;
    if (up_owner == c) {                     // Upload refused or failed : Drop the data
        uint32_t n = up_head - up_tail;
        up_cancel();
        if (n) tcp_recved(c->pcb, (uint16_t)n);
    }
}

// Start of the page, the same for all the folders. Too big for the buffer : in more than one time
static void build_start(web_conn_t *c)
{
    web_out_t o;
    web_out_init(&o, c->out, sizeof c->out);
    if (!c->tail_pos) web_out_str(&o, HTTP_PAGE);
    size_t left = sizeof page_head - 1 - c->tail_pos, room = o.size - o.len - 1;
    if (left > room) left = room;
    memcpy(o.buf + o.len, page_head + c->tail_pos, left);
    o.len += left;
    c->tail_pos += left;
    c->state = ST_PAGE;
    if (c->tail_pos == sizeof page_head - 1) { c->tail_pos = 0; c->state = ST_HEAD; }
    set_out(c, &o);
}

// Second part of the head : the folder
static void build_path(web_conn_t *c, web_out_t *o)
{
    c->tail_pos = 0;
    web_out_html(o, c->path);
    if (c->path[1]) {                        // Not the root : Link to the parent folder
        static char up[WEB_PATH_SIZE];       // Not on the stack : 2KB only
        strcpy(up, c->path);
        char *e = strrchr(up, '/');
        if (e == up) e++;
        *e = 0;
        web_out_str(o, " &nbsp; <a href=\"/?d=");
        web_out_url(o, up);
        web_out_str(o, "\">Up one folder</a>");
    }
    web_out_str(o, page_path);
    c->state = ST_LIST;
    if (!o->ok) {                            // Path too long. The answer has started : end the page
        web_out_init(o, c->out, sizeof c->out);
        web_out_str(o, "</section><p>Folder name too long");
        c->state = ST_FLUSH;
    }
}

// In several parts (tail_pos), each one far smaller than the buffer : with a cut part, the page does not work at all
_Static_assert(sizeof page_result + sizeof page_name + sizeof page_sound + sizeof page_setup < WEB_OUT_SIZE - 800, "First part of the page too big");
_Static_assert(sizeof page_undo < WEB_OUT_SIZE - 100, "page_undo too big");
_Static_assert(sizeof page_drives < WEB_OUT_SIZE - 100, "page_drives too big");

static void build_head(web_conn_t *c)
{
    enum { P_SETTINGS = 0, P_DRIVES, P_CD = P_DRIVES + 4, P_FORMS, P_UNDO, P_PATH };
    static char s[200];                      // Not on the stack : 2KB only
    web_out_t o;
    web_out_init(&o, c->out, sizeof c->out);
    const uint32_t part = c->tail_pos++;
    if (part == P_PATH) { build_path(c, &o); set_out(c, &o); return; }
    if (part == P_FORMS) {
        web_out_str(&o, page_drives);
        if (PM_EnableSD()) web_undo_text(s, sizeof s); else s[0] = 0;
        PM_PICO_EnablePSRAM();
        web_out_html(&o, s);
        set_out(c, &o);
        return;
    }
    if (part == P_UNDO) { web_out_str(&o, page_undo); set_out(c, &o); return; }
    if (part == P_SETTINGS) {
    web_out_html(&o, pm_update_result());
    web_out_str(&o, page_result);
    web_out_str(&o, PM_FW_NAME);
    web_out_str(&o, page_name);
    pm_soundcfg_text(s, sizeof s);
    web_out_str(&o, s);
    if (!pm_soundcfg_enabled()) web_out_str(&o, "-off");
    web_out_str(&o, page_sound);
    pm_setcfg_text(false, s, sizeof s);
    web_out_str(&o, s);
    web_out_str(&o, " ");
    pm_setcfg_text(true, s, sizeof s);
    web_out_str(&o, s);
    web_out_str(&o, " ");
    pm_setcfg_map(s, sizeof s);
    web_out_str(&o, s);
    web_out_str(&o, page_setup);
    }
    if (part >= P_DRIVES && part < P_CD) {   // A: B: C: D:
        const uint8_t i = (uint8_t)(part - P_DRIVES);
        static char disk[160];
        const uint8_t d = i & 1;
        bool used = true;
        if (i < 2) { web_floppy_name(d, disk, sizeof disk); used = strcmp(disk, "no image") != 0; }
          else web_hdd_name(d, false, disk, sizeof disk);
        web_out_str(&o, i < 2 ? "<div><b>Floppy " : "<div><b>Hard disk ");
        web_out_str(&o, i == 0 ? "A:" : i == 1 ? "B:" : i == 2 ? "C:" : "D:");
        web_out_str(&o, "</b><span>");
        web_out_html(&o, disk);
        if (i >= 2) {
            used = web_hdd_name(d, true, disk, sizeof disk);
            if (web_hdd_changed(d)) {
                web_out_str(&o, "<br><b class=t>AFTER A RESTART: ");
                web_out_html(&o, disk);
                web_out_str(&o, "</b>");
            }
            if (web_hdd_warning(d, disk, sizeof disk)) {
                web_out_str(&o, "<br><b class=t>");
                web_out_html(&o, disk);
                web_out_str(&o, "</b>");
            }
        }
        web_out_str(&o, "</span>");
        if (used && i != 2) web_out_str(&o, i == 0 ? "<button class=e value=a>Eject</button>" : i == 1 ? "<button class=e value=b>Eject</button>" : "<button class=e value=e>Remove</button>");
        web_out_str(&o, "</div>");
    }
    if (part == P_CD && web_cd_name(s, sizeof s)) {
        web_out_str(&o, "<div id=cd><b>CD drive:</b><span>");
        web_out_html(&o, s);
        web_out_str(&o, strcmp(s, "no disc") ? "</span><button class=e value=o>Eject</button></div>" : "</span></div>");
    }
    set_out(c, &o);                          // Can be empty : no CD drive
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
    if (fr == FR_OK && web_image_in_use(&c->file)) {   // The file is closed with the connection
        reply_error(c, "409 Conflict", "", "This disk image is in use by the PC");
        return;
    }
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
    if (!c->part && web_image_in_use(&c->file)) return false;      // Put in a drive during the download
    if (PM_EnableSD()) fr = f_read(&c->file, c->out, want, &got);
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK || got != want) return false;
    c->left -= got;
    c->out_len = (uint16_t)got; c->out_pos = 0;
    if (!c->left) c->state = ST_FLUSH;
    return true;
}

/* Backup of an image used by the PC. The answer has no length : blocks of 4 KB, each one after 4 bytes :
 * number of empty blocks (All 0) before it (16 bits), then 1 if a block follows, 0 at the end, then 'B'.
 * The page knows the size of the part, and asks it again if it is not complete.
 * GET  /?i=<path>&o=<part>  One part of 16 MB
 * POST /?k=<path>           Start : answers the size of the image
 * POST /?j=<path>           End : answers the numbers of the parts changed by the PC, to read again */
static void reply_fr(web_conn_t *c, FRESULT fr);

static void start_backup(web_conn_t *c, char op, const char *name, const char *part)
{
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) {
        fr = f_open(&c->file, name, FA_READ);
        c->file_open = fr == FR_OK;
    }
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK) { reply_error(c, "404 Not Found", "", "The disk image can't be read"); return; }
    web_out_t o;
    web_out_init(&o, c->out, sizeof c->out);
    web_out_str(&o, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n" SEC_HEADERS "\r\n");
    char s[24];
    if (op == 'k') {
        for (int i = 0; i < WEB_CONNS; i++)
            if (conns[i].state == ST_BACKUP || conns[i].state == ST_COPY) { reply_error(c, "409 Conflict", "", "Another backup is in progress"); return; }
        if (!web_backup_begin(&c->file)) { reply_error(c, "409 Conflict", "", "Not possible with this disk image"); return; }
        num_text(s, f_size(&c->file));
        web_out_str(&o, s);
        c->state = ST_FLUSH;
    } else {
        if (!web_backup_is(&c->file)) { reply_error(c, "409 Conflict", "", "The card has restarted, or the disk image was changed"); return; }
        if (op == 'j') {
            for (int i = web_backup_dirty(0); i >= 0; i = web_backup_dirty(i + 1)) {
                snprintf(s, sizeof s, "%d ", i);
                web_out_str(&o, s);
            }
            c->state = ST_FLUSH;
        } else {
            char *end;
            unsigned long n = strtoul(part, &end, 10);
            memset(c->bk_map, 0xFF, sizeof c->bk_map);
            if (*end == '-' && strlen(end + 1) == 2 * sizeof c->bk_map) {     // Optional : areas to read, in hexadecimal
                for (end++; *end; end++) {
                    static const char hex[] = "0123456789abcdef";
                    const char *h = strchr(hex, *end);
                    if (!h) break;
                    unsigned i = 2 * sizeof c->bk_map - (unsigned)strlen(end);
                    c->bk_map[i / 2] = (uint8_t)(c->bk_map[i / 2] << 4 | (h - hex));
                }
            }
            uint64_t pos = (uint64_t)n * WEB_BACKUP_PART, size = f_size(&c->file);
            if (*part < '0' || *part > '9' || *end || n >= WEB_BACKUP_PARTS || pos >= size) { reply_error(c, "400 Bad Request", "", "Bad request"); return; }
            fr = FR_NOT_READY;
            if (PM_EnableSD()) fr = f_lseek(&c->file, (FSIZE_t)pos);
            PM_PICO_EnablePSRAM();
            if (fr != FR_OK) { reply_fr(c, fr); return; }
            c->left = size - pos < WEB_BACKUP_PART ? size - pos : WEB_BACKUP_PART;
            c->bk_end = pos + c->left;
            web_backup_part((unsigned)n);    // Before the first read : a write of the PC from now marks it again
            c->state = ST_BACKUP;
            c->tail_pos = 0;                 // Empty blocks not yet sent
        }
    }
    set_out(c, &o);
}

static bool empty_block(const char *b, UINT n)
{
    const uint32_t *p = (const uint32_t *)b;
    for (n /= 4; n; n--) if (*p++) return false;
    return true;
}

// Read until a block with data. False if the SD can't be read
static bool build_backup(web_conn_t *c)
{
    uint32_t start = sys_now();
    if (!web_backup_is(&c->file)) return false;
    c->out_len = c->out_pos = 0;
    while (c->left) {
        const FSIZE_t at = (FSIZE_t)(c->bk_end - c->left);
        const uint32_t area = (uint32_t)(at % WEB_BACKUP_PART) / BK_AREA;
        if (at % BK_AREA == 0 && !(c->bk_map[area / 8] & (1u << (area % 8)))) {
            uint32_t skip = c->left < BK_AREA ? (uint32_t)c->left : BK_AREA;
            c->tail_pos += (uint16_t)((skip + WEB_OUT_SIZE - 1) / WEB_OUT_SIZE);
            c->left -= skip;
            c->last_ms = sys_now();
            continue;
        }
        UINT want = c->left < sizeof c->out ? (UINT)c->left : sizeof c->out, got = 0;
        FRESULT fr = FR_NOT_READY;
        if (PM_EnableSD()) {
            fr = f_tell(&c->file) == at ? FR_OK : f_lseek(&c->file, at);
            if (fr == FR_OK) fr = f_read(&c->file, c->out, want, &got);
        }
        PM_PICO_EnablePSRAM();
        if (fr != FR_OK || got != want) return false;
        c->left -= got;
        c->last_ms = sys_now();
        if (!empty_block(c->out, got)) { c->out_len = (uint16_t)got; break; }
        c->tail_pos++;                       // 4096 maximum in a part
        if (c->left && expired(start, BK_EMPTY_MS)) return true;     // Let the PC and the sound work
    }
    c->bk_head[0] = (char)c->tail_pos; c->bk_head[1] = (char)(c->tail_pos >> 8);
    c->bk_head[2] = c->out_len != 0; c->bk_head[3] = 'B';
    c->bk_send = true;
    c->tail_pos = 0;
    if (!c->left) c->state = ST_FLUSH;
    return true;
}

/* Look inside a disk image : some bytes of the file, also when the PC uses it. Only reading.
 * GET /?g=<path>&o=<offset>-<length>
 * X-Writes changes when the PC writes to the image : the page reads again */
static void start_part(web_conn_t *c, const char *name, const char *part)
{
    static FILINFO fi;                       // Too big for the stack
    char *end, size[24], from[24];
    unsigned long long pos = strtoull(part, &end, 10), len = 0;
    bool ok = *part >= '0' && *part <= '9' && *end == '-' && end[1] >= '0' && end[1] <= '9';
    if (ok) { len = strtoull(end + 1, &end, 10); ok = !*end && len; }
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) {
        fr = f_stat(name, &fi);
        // Checked with the real name on the SD, not with the requested one
        if (fr == FR_OK && ((fi.fattrib & AM_DIR) || web_name_hidden(fi.fname) || web_name_hidden(fi.altname))) fr = FR_NO_FILE;
        if (fr == FR_OK) fr = f_open(&c->file, name, FA_READ);
        c->file_open = fr == FR_OK;
        if (fr == FR_OK) {
            ok = ok && pos < f_size(&c->file) && len <= f_size(&c->file) - pos;
            if (ok) fr = f_lseek(&c->file, (FSIZE_t)pos);
        }
    }
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK && !c->file_open) { reply_error(c, "404 Not Found", "", "The disk image can't be read"); return; }
    if (fr != FR_OK) { reply_error(c, "503 Service Unavailable", "", "SD card error"); return; }
    if (!ok) { reply_error(c, "400 Bad Request", "", "Outside of the disk image"); return; }
    web_out_t o;
    web_out_init(&o, c->out, sizeof c->out);
    num_text(size, len);
    num_text(from, f_size(&c->file));
    web_out_str(&o, "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n" SEC_HEADERS "Content-Length: ");
    web_out_str(&o, size);
    web_out_str(&o, "\r\nX-Size: ");
    web_out_str(&o, from);
    num_text(size, web_image_writes(&c->file));
    web_out_str(&o, "\r\nX-Writes: ");
    web_out_str(&o, size);
    web_out_str(&o, "\r\n\r\n");
    c->left = len;
    c->part = true;
    c->state = ST_FILE;
    set_out(c, &o);
}

static char full[WEB_PATH_SIZE + 2];         // Not on the stack : 2KB only
static void make_full(web_conn_t *c) { strcpy(full, "0:"); strcat(full, c->path); }

static void reply_fr(web_conn_t *c, FRESULT fr)
{
    switch (fr) {
    case FR_OK:           reply_error(c, "201 Created", "", "Done"); break;
    case FR_EXIST:        reply_error(c, "409 Conflict", "", "This name already exists"); break;
    case FR_NO_PATH:      reply_error(c, "404 Not Found", "", "Folder not found"); break;
    case FR_INVALID_NAME: reply_error(c, "400 Bad Request", "", "This name can't be used"); break;
    case FR_DENIED:       reply_error(c, "507 Insufficient Storage", "", "The SD card or the folder is full"); break;
    default:              reply_error(c, "503 Service Unavailable", "", "SD card error"); break;
    }
}

// Reserve some more of the space. FR_OK with up_room == up_size : Finished
static FRESULT up_reserve(void)
{
    up_room = up_size - up_room > MK_STEP * 512 ? up_room + MK_STEP * 512 : up_size;
    FRESULT fr = f_lseek(&up_file, up_room);
    if (fr == FR_OK && f_tell(&up_file) != up_room) fr = FR_DENIED;      // SD full
    return fr;
}

static bool map_bit(const uint8_t *m, uint32_t area) { return m[area / 8] >> (area % 8) & 1; }

// Next bytes of the image to write, from up_pos. 0 : Finished
static uint32_t up_next(uint32_t max)
{
    while (up_pos < up_size && !map_bit(up_map, up_pos / BK_AREA)) up_pos = (up_pos / BK_AREA + 1) * BK_AREA;
    if (up_pos >= up_size) return 0;
    uint32_t n = BK_AREA - up_pos % BK_AREA;
    if (n > up_size - up_pos) n = up_size - up_pos;
    return n < max ? n : max;
}

// RAM for the maps. False : refused, c has the answer
static bool maps_ok(web_conn_t *c)
{
    extern bool pm_ram_available(uint32_t size);     // malloc does stop the Pico if there is not enough
    if (!cp_maps && pm_ram_available(CP_BYTES)) cp_maps = malloc(CP_BYTES);
    if (!cp_maps) reply_error(c, "503 Service Unavailable", "", "The card has not enough free memory. Eject the CD, then try again");
    return cp_maps != NULL;
}

static void start_upload(web_conn_t *c, const char *part)
{
    if (up_owner != c)    { reply_error(c, "503 Service Unavailable", "", "Another file is being added, try again later"); return; }   // First : the values below are the ones of the other upload
    up_step = 0;
    if (part[0]) {                           // POST /?v=<path>&o=<size> : the map, then the areas of the map
        char *end;
        unsigned long long s = strtoull(part, &end, 10);
        if (*part < '0' || *part > '9' || *end || !s || s % 512 || s > (uint64_t)UP_MAP * 8 * BK_AREA - 512 || c->left < UP_MAP) {
            reply_error(c, "400 Bad Request", "", "Bad request"); return;
        }
        if (!maps_ok(c)) return;
        up_step = 1; up_size = (uint32_t)s; up_pos = up_room = 0;
    }
    static FILINFO fi;                       // Too big for the stack
    if (!c->has_len)      { reply_error(c, "411 Length Required", "", "File size missing"); return; }
    FRESULT fr = FR_NOT_READY;
    bool big = false;
    if (PM_EnableSD()) {
        fr = f_stat(full, &fi);
        if (fr == FR_OK) fr = FR_EXIST;
        else if (fr == FR_NO_FILE) {
            fr = f_open(&up_file, UP_TMP, FA_WRITE | FA_CREATE_ALWAYS);
            up_open = fr == FR_OK;
            big = up_open && up_file.obj.fs->fs_type != FS_EXFAT && c->left > 0xFFFFFFFFu;
        }
    }
    PM_PICO_EnablePSRAM();
    if (big)              { reply_error(c, "413 Content Too Large", "", "Too big for a FAT32 SD card"); return; }
    if (fr != FR_OK)      { reply_fr(c, fr); return; }
    c->state = ST_UPLOAD;
}

// Write some more of the received file
static void do_upload(web_conn_t *c)
{
    uint32_t n = up_head - up_tail;
    if (up_step == 1) {                      // The map
        if (n < UP_MAP) { if (c->eof) conn_abort(c); return; }
        memcpy(up_map, up_ring, UP_MAP);
        up_tail += UP_MAP;
        c->left -= UP_MAP;
        tcp_recved(c->pcb, UP_MAP);
        uint64_t sum = 0;
        for (uint32_t a = 0; a < UP_MAP * 8; a++) if (map_bit(up_map, a)) {
            if ((uint64_t)a * BK_AREA >= up_size) { sum = ~0ull; break; }
            sum += up_size - a * BK_AREA < BK_AREA ? up_size - a * BK_AREA : BK_AREA;
        }
        if (sum != c->left) { reply_error(c, "400 Bad Request", "", "Bad request"); return; }
        up_step = 2;
        return;
    }
    if (up_step == 2) {
        FRESULT fr = FR_NOT_READY;
        if (PM_EnableSD()) fr = up_reserve();
        PM_PICO_EnablePSRAM();
        c->last_ms = sys_now();
        if (fr != FR_OK) reply_fr(c, fr);
          else if (up_room == up_size) up_step = 3;
        return;
    }
    if (c->left) {
        if (n < UP_BLOCK && n < c->left) {   // Wait for more
            if (c->eof) conn_abort(c);
            return;
        }
        if (n > UP_BLOCK) n = UP_BLOCK;      // up_tail is always a multiple of UP_BLOCK here : No wrap
        UINT done = 0;
        FRESULT fr = FR_NOT_READY;
        if (PM_EnableSD()) {
            fr = FR_OK;
            if (up_step) {                   // The blocks have the same size as in the ring : only the last area can be shorter
                n = up_next(n);
                if (f_tell(&up_file) != up_pos) fr = f_lseek(&up_file, up_pos);
                up_pos += n;
            }
            if (fr == FR_OK) fr = f_write(&up_file, up_ring + up_tail % UP_RING, n, &done);
        }
        PM_PICO_EnablePSRAM();
        if (fr != FR_OK || done != n) { reply_fr(c, fr == FR_OK ? FR_DENIED : fr); return; }
        up_tail += n;
        c->left -= n;
        c->last_ms = sys_now();
        tcp_recved(c->pcb, (uint16_t)n);
        return;
    }
    make_full(c);
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) {
        fr = f_close(&up_file);
        if (fr == FR_OK) fr = f_rename(UP_TMP, full);    // Refused if the name exists
        if (fr == FR_OK) up_open = false;                // Nothing to delete
        else if (fr == FR_NO_FILE) fr = FR_INT_ERR;
    }
    PM_PICO_EnablePSRAM();
    reply_fr(c, fr);
}

/* New hard disk image, partitioned and formatted. POST /?h=<path>&o=<MB>
 * Made here and not by the browser : it would take minutes to send. In small steps, to not stop the PC commands */
static void start_make(web_conn_t *c, const char *part)
{
    static FILINFO fi;                       // Too big for the stack
    char *end;
    unsigned long mb = strtoul(part, &end, 10);
    if (*part < '0' || *part > '9' || *end || mb < WEB_BLANK_MIN || mb > WEB_BLANK_MAX) { reply_error(c, "400 Bad Request", "", "The size must be from 17 to 2047 MB"); return; }
    if (!web_hdd_new_ok(c->path)) { reply_error(c, "400 Bad Request", "", "This name can't be used: 48 characters maximum before .IMG"); return; }
    if (up_owner) { reply_error(c, "503 Service Unavailable", "", "Another file is being added, try again later"); return; }
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) {
        fr = f_stat(full, &fi);
        if (fr == FR_OK) fr = FR_EXIST;
        else if (fr == FR_NO_FILE) {
            fr = f_open(&up_file, UP_TMP, FA_WRITE | FA_CREATE_ALWAYS);
            up_open = fr == FR_OK;
        }
    }
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK) { reply_fr(c, fr); return; }
    up_owner = c;
    up_head = up_tail = 0;
    web_blank_init(&mk, (uint32_t)mb, sys_now() * 2654435761u);
    mk_size = mk_done = 0;
    c->last_ms = sys_now();
    c->state = ST_MAKE;
}

static void do_make(web_conn_t *c)
{
    FRESULT fr = FR_NOT_READY;
    bool end = false;
    if (PM_EnableSD()) {
        if (mk_size < mk.total) {            // Reserve the space
            mk_size = mk.total - mk_size > MK_STEP ? mk_size + MK_STEP : mk.total;
            fr = f_lseek(&up_file, (FSIZE_t)mk_size * 512);
            if (fr == FR_OK && f_tell(&up_file) != (FSIZE_t)mk_size * 512) fr = FR_DENIED;   // SD full
            if (fr == FR_OK && mk_size == mk.total) fr = f_lseek(&up_file, 0);
        } else if (mk_done < mk.meta) {
            UINT n = 0, done = 0;
            for (; n < sizeof c->out && mk_done < mk.meta; n += 512) web_blank_sector(&mk, mk_done++, (uint8_t *)c->out + n);
            fr = f_write(&up_file, c->out, n, &done);
            if (fr == FR_OK && done != n) fr = FR_DENIED;
        } else {
            make_full(c);
            end = true;
            fr = f_close(&up_file);
            if (fr == FR_OK) fr = f_rename(UP_TMP, full);    // Refused if the name exists
            if (fr == FR_OK) up_open = false;
        }
    }
    PM_PICO_EnablePSRAM();
    c->last_ms = sys_now();
    if (fr != FR_OK || end) reply_fr(c, fr);
}

/* Copy of a disk image on the SD, also while the PC uses it. POST /?y=<path>&n=<new name>, with the map of the areas used by DOS.
 * The answer is the progress, "<done> <total>" lines, and "OK" at the end only if the copy is good.
 * PC image : the page has started a backup (k) before it made the map. After any write of the PC since then the map can
 * be wrong (Data written before, the FAT after), so all the image is copied, and the written parts again. */
static char copy_to[WEB_PATH_SIZE * 2];

static void start_copy(web_conn_t *c, const char *new_name, bool grow)
{
    static FILINFO fi;                       // Too big for the stack
    if (up_owner != c) { reply_error(c, "503 Service Unavailable", "", "Another file is being added, try again later"); return; }
    if (!c->has_len || (grow ? c->left < 9 : c->left != UP_MAP)) { reply_error(c, "400 Bad Request", "", "Bad request"); return; }
    strcpy(copy_to, full);
    strcpy(strrchr(copy_to, '/') + 1, new_name);
    if (grow && !web_hdd_new_ok(copy_to + 2)) { reply_error(c, "400 Bad Request", "", "This name can't be used: 48 characters maximum before .IMG"); return; }
    if (!maps_ok(c)) return;
    FRESULT fr = FR_NOT_READY;
    const char *no = NULL;
    if (PM_EnableSD()) {
        fr = f_stat(full, &fi);
        if (fr == FR_OK && ((fi.fattrib & AM_DIR) || web_name_hidden(fi.fname) || web_name_hidden(fi.altname))) fr = FR_NO_FILE;
        if (fr == FR_OK) fr = f_open(&c->file, full, FA_READ);
        c->file_open = fr == FR_OK;
        if (fr == FR_OK) {
            cp_live = web_image_in_use(&c->file);
            if (cp_live ? !web_backup_is(&c->file) : web_file_busy(&c->file) && !web_hdd_next(&c->file)) no = "In use by the PC";
            for (int i = 0; i < WEB_CONNS; i++) if (conns[i].state == ST_BACKUP) no = "A backup is in progress";
            if (!f_size(&c->file) || f_size(&c->file) > (FSIZE_t)UP_MAP * 8 * BK_AREA - 512) no = "Only files up to 2 GB can be copied";
        }
        if (fr == FR_OK && !no) {
            fr = f_stat(copy_to, &fi);
            if (fr == FR_OK) fr = FR_EXIST;
            else if (fr == FR_NO_FILE) {
                fr = f_open(&up_file, UP_TMP, FA_WRITE | FA_CREATE_ALWAYS);
                up_open = fr == FR_OK;
            }
        }
    }
    PM_PICO_EnablePSRAM();
    if (no) { reply_error(c, "409 Conflict", "", no); return; }
    if (fr == FR_NO_FILE) { reply_error(c, "404 Not Found", "", "File not found"); return; }
    if (fr != FR_OK) { reply_fr(c, fr); return; }
    up_size = (uint32_t)f_size(&c->file);
    up_pos = up_room = 0;
    up_step = 1;
    cp_total = 0;
    cp_grow = grow;
    gr_left = gr_total = gr_done = 0;
    cp_ms = sys_now();
    memset(cp_done, 0, sizeof cp_done);
    static const char h[] = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\n" SEC_HEADERS "\r\n";
    if (tcp_write(c->pcb, h, sizeof h - 1, TCP_WRITE_FLAG_COPY) != ERR_OK) { conn_abort(c); return; }
    tcp_output(c->pcb);
    c->state = ST_COPY;
}

static void copy_end(web_conn_t *c, const char *error)
{
    c->out_len = (uint16_t)snprintf(c->out, sizeof c->out, "%s\n", error ? error : "OK");
    c->out_pos = 0;
    uint32_t n = up_head - up_tail;
    up_cancel();                             // Deletes the temporary file, if it was not renamed
    if (n) tcp_recved(c->pcb, (uint16_t)n);  // Otherwise the connection is reset, and the browser does not see the answer
    c->state = ST_FLUSH;
}

static const char *copy_error(FRESULT fr) { return fr == FR_DENIED ? "The SD card is full" : fr == FR_EXIST ? "This name already exists" : "SD card error"; }

/* Copy to a bigger disk. POST /?z=<path>&n=<new name>. The page has read the FAT and the folders, and made the new ones.
 * The body, all the numbers on 32 bits : sectors of the new image, sectors of the files, then the records :
 *   'D' <to> <count> <data>    Boot sectors, FATs and folders
 *   'C' <from> <to> <count>    Part of a file, copied here from the old image
 *   'E'                        End
 * The answer is the same as for a copy. Any write of the PC to the old image since the start (k) stops it */
static bool gr_get(uint8_t *d, uint32_t n)
{
    if (up_head - up_tail < n) return false;
    for (uint32_t i = 0; i < n; i++) d[i] = up_ring[(up_tail + i) % UP_RING];
    return true;
}
static uint32_t gr_u32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void gr_used(web_conn_t *c, uint32_t n) { up_tail += n; tcp_recved(c->pcb, (uint16_t)n); }

static void do_grow(web_conn_t *c)
{
    uint8_t r[13];
    if (expired(cp_ms, 500)) {               // Progress
        char t[32];
        int n = snprintf(t, sizeof t, "%u %u\n", (unsigned)gr_done, (unsigned)(gr_total ? gr_total : 1));
        cp_ms = sys_now();
        if (tcp_sndbuf(c->pcb) > 256 && tcp_write(c->pcb, t, (uint16_t)n, TCP_WRITE_FLAG_COPY) == ERR_OK) tcp_output(c->pcb);
    }
    if (cp_live ? !web_backup_is(&c->file) : web_image_in_use(&c->file)) { copy_end(c, "The PC has changed its disks"); return; }
    if (cp_live && web_backup_touched()) { copy_end(c, "The PC has written to this disk. Exit all programs, go to the DOS prompt and try again"); return; }
    const uint32_t old = (uint32_t)(f_size(&c->file) / 512), all = up_size / 512;
    FRESULT fr = FR_NOT_READY;
    if (up_step == 1) {
        if (!gr_get(r, 8)) goto wait;
        const uint32_t s = gr_u32(r);
        gr_total = gr_u32(r + 4);
        gr_used(c, 8);
        if (!s || s >= UP_MAP * 8 * (BK_AREA / 512) || gr_total > s) { copy_end(c, "Bad request"); return; }
        up_size = s * 512;
        up_step = 2;
        c->last_ms = sys_now();
        return;
    }
    if (up_step == 2) {
        if (PM_EnableSD()) fr = up_reserve();
        PM_PICO_EnablePSRAM();
        c->last_ms = sys_now();
        if (fr != FR_OK) copy_end(c, copy_error(fr));
          else if (up_room == up_size) up_step = 3;
        return;
    }
    if (!gr_left) {                          // Next record
        if (!gr_get(r, 1)) goto wait;
        gr_type = r[0];
        const uint32_t len = gr_type == 'E' ? 1 : gr_type == 'D' ? 9 : 13;
        if (gr_type != 'E' && gr_type != 'D' && gr_type != 'C') { copy_end(c, "Bad request"); return; }
        if (!gr_get(r, len)) goto wait;
        gr_used(c, len);
        c->last_ms = sys_now();
        if (gr_type == 'E') {
            if (gr_done != gr_total || c->body_in || up_head != up_tail) { copy_end(c, "Bad request"); return; }
            if (PM_EnableSD()) {
                fr = f_close(&up_file);
                if (fr == FR_OK) fr = f_rename(UP_TMP, copy_to);         // Refused if the name exists
                if (fr == FR_OK) up_open = false;
            }
            PM_PICO_EnablePSRAM();
            copy_end(c, fr == FR_OK ? NULL : copy_error(fr));
            return;
        }
        gr_src = gr_type == 'C' ? gr_u32(r + 1) : 0;
        gr_dst = gr_u32(r + len - 8);
        gr_left = gr_u32(r + len - 4);
        if (!gr_left || gr_left > all || gr_dst > all - gr_left ||
            (gr_type == 'C' && (gr_left > old || gr_src > old - gr_left || gr_left > gr_total - gr_done))) copy_end(c, "Bad request");
        return;
    }
    uint8_t *const buf = cp_maps[0];
    uint32_t n = gr_left < CP_BYTES / 512 ? gr_left : CP_BYTES / 512;
    if (gr_type == 'D') {
        if (n > UP_BLOCK / 512) n = UP_BLOCK / 512;
        if (!gr_get(buf, n * 512)) goto wait;
        gr_used(c, n * 512);
    }
    UINT got = 0, done = 0;
    if (PM_EnableSD()) {
        fr = FR_OK;
        if (gr_type == 'C') {
            if (f_tell(&c->file) != (FSIZE_t)gr_src * 512) fr = f_lseek(&c->file, (FSIZE_t)gr_src * 512);
            if (fr == FR_OK) fr = f_read(&c->file, buf, n * 512, &got);
            if (fr == FR_OK && got != n * 512) fr = FR_DISK_ERR;
        }
        if (fr == FR_OK && f_tell(&up_file) != (FSIZE_t)gr_dst * 512) fr = f_lseek(&up_file, (FSIZE_t)gr_dst * 512);
        if (fr == FR_OK) fr = f_write(&up_file, buf, n * 512, &done);
        if (fr == FR_OK && done != n * 512) fr = FR_DENIED;
    }
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK) { copy_end(c, copy_error(fr)); return; }
    if (gr_type == 'C') { gr_src += n; gr_done += n; }
    gr_dst += n;
    gr_left -= n;
    c->last_ms = sys_now();
    return;
wait:                                        // last_ms is not changed : closed if the browser sends nothing
    if (!c->body_in) copy_end(c, "Bad request");
}

static void do_copy(web_conn_t *c)
{
    if (cp_grow) { if (c->eof) conn_abort(c); else do_grow(c); return; }
    uint32_t areas = (up_size + BK_AREA - 1) / BK_AREA;
    if (c->eof) { conn_abort(c); return; }
    if (up_step == 1) {
        if (up_head - up_tail < UP_MAP) return;
        memcpy(up_map, up_ring, UP_MAP);
        up_tail += UP_MAP;
        tcp_recved(c->pcb, UP_MAP);
        up_step = 2;
        return;
    }
    c->last_ms = sys_now();
    if (expired(cp_ms, 500)) {               // Progress
        uint32_t all = 0, ok = 0;
        for (uint32_t a = 0; a < areas; a++) { all += map_bit(up_map, a); ok += map_bit(up_map, a) && map_bit(cp_done, a); }
        char t[32];
        int n = snprintf(t, sizeof t, "%u %u\n", (unsigned)ok, (unsigned)all);
        cp_ms = sys_now();
        if (tcp_sndbuf(c->pcb) > 256 && tcp_write(c->pcb, t, (uint16_t)n, TCP_WRITE_FLAG_COPY) == ERR_OK) tcp_output(c->pcb);
    }
    if (cp_live ? !web_backup_is(&c->file) : web_image_in_use(&c->file)) { copy_end(c, "The PC has changed its disks"); return; }
    FRESULT fr = FR_NOT_READY;
    if (up_step == 2) {
        if (PM_EnableSD()) fr = up_reserve();
        PM_PICO_EnablePSRAM();
        if (fr != FR_OK) copy_end(c, copy_error(fr));
          else if (up_room == up_size) up_step = 3;
        return;
    }
    if (cp_live && web_backup_touched()) {
        memset(up_map, 0xFF, sizeof up_map);
        for (int p = web_backup_dirty(0); p >= 0; p = web_backup_dirty(p + 1)) {
            web_backup_part((unsigned)p);
            const uint32_t each = WEB_BACKUP_PART / BK_AREA / 8;
            if ((p + 1) * each <= sizeof cp_done) memset(cp_done + p * each, 0, each);
            if (up_pos / WEB_BACKUP_PART == (uint32_t)p) up_pos -= up_pos % BK_AREA;     // This area again
        }
    }
    if (up_pos % BK_AREA == 0) {             // Next area
        uint32_t a = up_pos / BK_AREA, i;
        for (i = 0; i < areas; i++, a++) {
            if (a >= areas) a = 0;
            if (map_bit(up_map, a) && !map_bit(cp_done, a)) break;
        }
        if (i == areas) {
            if (PM_EnableSD()) {
                fr = f_close(&up_file);
                if (fr == FR_OK) fr = f_rename(UP_TMP, copy_to);         // Refused if the name exists
                if (fr == FR_OK) up_open = false;
            }
            PM_PICO_EnablePSRAM();
            copy_end(c, fr == FR_OK ? NULL : copy_error(fr));
            return;
        }
        up_pos = a * BK_AREA;
        if (cp_total > 4ull * up_size + WEB_BACKUP_PART) { copy_end(c, "The PC keeps writing to this disk. Go to the DOS prompt and try again"); return; }
    }
    UINT n = BK_AREA - up_pos % BK_AREA, got = 0, done = 0;
    if (n > up_size - up_pos) n = up_size - up_pos;
    if (n > UP_RING) n = UP_RING;
    if (PM_EnableSD()) {
        fr = f_tell(&c->file) == up_pos ? FR_OK : f_lseek(&c->file, up_pos);
        if (fr == FR_OK) fr = f_read(&c->file, up_ring, n, &got);
        if (fr == FR_OK && got != n) fr = FR_DISK_ERR;
        if (fr == FR_OK && f_tell(&up_file) != up_pos) fr = f_lseek(&up_file, up_pos);
        if (fr == FR_OK) fr = f_write(&up_file, up_ring, n, &done);
        if (fr == FR_OK && done != n) fr = FR_DENIED;
    }
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK) { copy_end(c, copy_error(fr)); return; }
    cp_total += n;
    up_pos += n;
    if (up_pos % BK_AREA == 0 || up_pos == up_size) {
        uint32_t a = (up_pos - 1) / BK_AREA;
        cp_done[a / 8] |= (uint8_t)(1u << (a % 8));
        up_pos = a + 1 < areas ? (a + 1) * BK_AREA : 0;
    }
}

static void change_cd(web_conn_t *c)
{
    static const struct { const char *status, *text; } t[] = {
        [WF_OK]        = { "200 OK", "Done" },
        [WF_NOT_FOUND] = { "404 Not Found", "File not found" },
        [WF_NAME]      = { "400 Bad Request", "Not possible with this name or folder: 48 characters maximum before .ISO or .CUE" },
        [WF_BUSY]      = { "409 Conflict", "The CD drive is off: turn it on in Settings, then restart the PC" },
        [WF_TWIN]      = { "409 Conflict", "There is an .ISO file with the same name: rename one of them" },
        [WF_SD]        = { "503 Service Unavailable", "SD card error" },
        [WF_NOT_SAVED] = { "503 Service Unavailable", "Changed, but not saved: the old CD is back after a restart" },
    };
    web_floppy_res_t res = WF_SD;
    if (PM_EnableSD()) res = web_cd_set(c->path);
    PM_PICO_EnablePSRAM();
    reply_error(c, t[res].status, "", t[res].text);
}

static void change_setup(web_conn_t *c)
{
    static const struct { const char *status, *text; } t[] = {
        [ST_CFG_OK]    = { "200 OK", "Saved" },
        [ST_CFG_BAD]   = { "400 Bad Request", "Not possible" },
        [ST_CFG_PSRAM] = { "409 Conflict", "The slower RAM of this card does not work: no slower RAM and no EMS" },
        [ST_CFG_EMS]   = { "409 Conflict", "This EMS address is already used by the PC, choose the other one" },
        [ST_CFG_PORT]  = { "409 Conflict", "This port is already used by a sound card or another setting" },
        [ST_CFG_SD]    = { "503 Service Unavailable", "SD card error, or no settings saved yet in the PicoMEM setup menu" },
    };
    pm_setcfg_res_t res = pm_setcfg_set(c->path + 1);
    reply_error(c, t[res].status, "", t[res].text);
}

static void change_floppy(web_conn_t *c, uint8_t drive)
{
    static const struct { const char *status, *text; } t[] = {
        [WF_OK]          = { "200 OK", "Done" },
        [WF_NOT_FOUND]   = { "404 Not Found", "File not found" },
        [WF_NAME]        = { "400 Bad Request", "Not possible with this name or folder: 48 characters maximum before .IMG" },
        [WF_SIZE]        = { "400 Bad Request", "This is not the size of a floppy image" },
        [WF_OTHER_DRIVE] = { "409 Conflict", "This image is already in the other drive" },
        [WF_BUSY]        = { "409 Conflict", "Drive A: is used by the CD-ROM boot" },
        [WF_SD]          = { "503 Service Unavailable", "SD card error" },
        [WF_NOT_SAVED]   = { "503 Service Unavailable", "Changed, but not saved: the PicoMEM setup image is back after a restart" },
    };
    web_floppy_res_t res = WF_SD;
    if (PM_EnableSD()) res = web_floppy_set(drive, c->path);
    PM_PICO_EnablePSRAM();
    reply_error(c, t[res].status, "", t[res].text);
}

// Hard disk image used after the next start of the PC
static void change_disk(web_conn_t *c, uint8_t disk)
{
    static const struct { const char *status, *text; } t[] = {
        [WF_OK]          = { "200 OK", "Done" },
        [WF_NOT_FOUND]   = { "404 Not Found", "File not found" },
        [WF_NAME]        = { "400 Bad Request", "Not possible with this name or folder: 48 characters maximum before .IMG" },
        [WF_SIZE]        = { "400 Bad Request", "This is not the size of a hard disk image" },
        [WF_OTHER_DRIVE] = { "409 Conflict", "This image is already chosen for another disk" },
        [WF_BUSY]        = { "409 Conflict", "Not possible now" },
        [WF_SD]          = { "503 Service Unavailable", "Not saved: SD card error, or no settings saved yet in the PicoMEM setup menu" },
        [WF_NOT_SAVED]   = { "503 Service Unavailable", "Not saved" },
        [WF_VHD]         = { "400 Bad Request", "Only fixed size VHD images can be used" },
        [WF_TWIN]        = { "409 Conflict", "There is an .IMG file with the same name: rename one of them" },
        [WF_READ_ONLY]   = { "409 Conflict", "This file is read only" },
    };
    web_floppy_res_t res = WF_SD;
    if (PM_EnableSD()) res = web_hdd_set(disk, c->path);
    PM_PICO_EnablePSRAM();
    reply_error(c, t[res].status, "", t[res].text);
}

static void change_sound(web_conn_t *c)
{
    static const struct { const char *status, *text; } t[] = {
        [SC_OK]      = { "200 OK", "Saved" },
        [SC_BAD]     = { "400 Bad Request", "Not possible" },
        [SC_IRQ_PM]  = { "409 Conflict", "This IRQ is used by the PicoMEM itself, choose another one" },
        [SC_IRQ_NET] = { "409 Conflict", "This IRQ is used by the network, choose another one" },
        [SC_START]   = { "409 Conflict", "The sound card can't start: port already used" },
        [SC_PORT]    = { "409 Conflict", "Two devices would use the same port, choose another port" },
        [SC_SD]      = { "503 Service Unavailable", "Started, but not saved: SD card error" },
    };
    pm_soundcfg_res_t res = pm_soundcfg_set(c->path + 1);
    reply_error(c, t[res].status, "", t[res].text);
}

// Check the firmware file, then restart to install it
static void start_check(web_conn_t *c)
{
    if (fw_go || (fw_owner && fw_owner->state == ST_CHECK)) { reply_error(c, "409 Conflict", "", "An update is already in progress"); return; }
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) {
        fr = f_open(&c->file, PM_UPDATE_FILE, FA_READ);
        c->file_open = fr == FR_OK;
    }
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK) { reply_fr(c, fr == FR_NO_FILE ? FR_NO_PATH : fr); return; }
    fw_owner = c;
    pm_uf2_start(&fw);
    c->last_ms = sys_now();
    c->state = ST_CHECK;
}

static void do_check(web_conn_t *c)
{
    UINT got = 0;
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) fr = f_read(&c->file, c->out, sizeof c->out, &got);
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK) { reply_fr(c, fr); return; }
    c->last_ms = sys_now();
    if (got % 512) fw.bad = true;
    for (UINT i = 0; i < got && !fw.bad; i += 512) pm_uf2_block(&fw, (const uint8_t *)c->out + i);
    if (got == sizeof c->out && !fw.bad) return;
    if (!pm_uf2_ok(&fw)) { reply_error(c, "400 Bad Request", "", "This is not a complete PicoMEM 2 firmware. Nothing was changed"); return; }
    fw_go = true;
    fw_go_ms = sys_now();
    reply_error(c, "200 OK", "", "Done");
}

// Folders and files with a fixed name in the firmware
static bool needed_by_picomem(const char *path)
{
    static const char *const w[] = { "/FLOPPY", "/HDD", "/CDROM", "/SHARED", "/ROM", "/PICOMEM.CFG", "/CONFIG.TXT" };
    for (unsigned i = 0; i < sizeof w / sizeof w[0]; i++) if (strcasecmp(path, w[i]) == 0) return true;
    return false;
}

// Rename (new_name) or delete (NULL) the file or the empty folder "full"
static void change_name(web_conn_t *c, const char *new_name)
{
    static FILINFO fi;                       // Too big for the stack
    static FIL t;
    static char to[WEB_PATH_SIZE * 2];
    FRESULT fr = FR_NOT_READY;
    const char *busy = NULL;
    if (needed_by_picomem(c->path)) { reply_error(c, "403 Forbidden", "", "The PicoMEM needs this name"); return; }
    if (PM_EnableSD()) {
        fr = f_stat(full, &fi);
        // Checked with the real name on the SD, not with the requested one
        if (fr == FR_OK && (web_name_hidden(fi.fname) || web_name_hidden(fi.altname))) fr = FR_NO_FILE;
        if (fr == FR_OK && (fi.fattrib & AM_RDO)) busy = "Read only file";
        else if (fr == FR_OK && (fi.fattrib & AM_DIR)) {
            if (web_folder_busy(c->path)) busy = "A disk image of this folder is in use by the PC";
        } else if (fr == FR_OK) {
            fr = f_open(&t, full, FA_READ);
            if (fr == FR_OK) {
                if (web_file_busy(&t)) busy = "In use by the PC";
                if (!new_name && pm_undo_owns(&t)) busy = "This image has a snapshot: remove the snapshot first";
                for (int i = 0; i < WEB_CONNS; i++)
                    if (conns[i].file_open && web_same_file(&conns[i].file, &t)) busy = "This file is being downloaded";
                f_close(&t);
            }
        }
        if (fr == FR_OK && !busy) {
            if (new_name) {
                strcpy(to, full);
                strcpy(strrchr(to, '/') + 1, new_name);
                fr = f_rename(full, to);
            } else {
                fr = f_unlink(full);
                if (fr == FR_DENIED && (fi.fattrib & AM_DIR)) busy = "This folder is not empty";
            }
        }
    }
    PM_PICO_EnablePSRAM();
    if (busy)                  reply_error(c, "409 Conflict", "", busy);
    else if (fr == FR_NO_FILE) reply_error(c, "404 Not Found", "", "File not found");
    else if (fr == FR_OK)      reply_error(c, "200 OK", "", "Done");
    else                       reply_fr(c, fr);
}

// GET /?n=1 : the screen of the PC. The head, then the characters and their colours as in the video memory
static void start_screen(web_conn_t *c)
{
    static const char h[] = "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\n" SEC_HEADERS "\r\n";
    memcpy(c->out, h, sizeof h - 1);
    c->left = web_screen_head((uint8_t *)c->out + sizeof h - 1);
    c->out_len = sizeof h - 1 + SCREEN_HEAD;
    c->out_pos = 0;
    c->tail_pos = 0;
    c->state = c->left ? ST_SCREEN : ST_FLUSH;
}

static void build_screen(web_conn_t *c)
{
    const uint32_t n = c->left < sizeof c->out ? (uint32_t)c->left : sizeof c->out;
    memcpy(c->out, web_screen_text() + c->tail_pos, n);
    c->tail_pos += n;
    c->left -= n;
    c->out_len = (uint16_t)n;
    c->out_pos = 0;
    if (!c->left) c->state = ST_FLUSH;
}

static void start_response(web_conn_t *c)
{
    static char new_name[WEB_PATH_SIZE + 1];  // With a '/' before it
    if (c->bad)     { reply_error(c, "400 Bad Request", "", "Bad request"); return; }
    if (!c->is_get && !c->is_post) { reply_error(c, "405 Method Not Allowed", "Allow: GET, POST\r\n", "Not supported"); return; }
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
    // Another web site open in the same browser can't send this header
    if (c->is_post && !c->our_page) { reply_error(c, "403 Forbidden", "", "Use the PicoMEM page"); return; }
    if (strcmp(c->path, "/") != 0) { reply_error(c, "404 Not Found", "", "Not found"); return; }
    char op = q && q[0] && q[1] == '=' ? q[0] : 0;
    if (c->is_post && op != 'u' && op != 'm' && op != 'a' && op != 'b' && op != 'x' && op != 'r' && op != 's' && op != 'w' && op != 'k' && op != 'j' && op != 'c' && op != 'e' && op != 'h' && op != 'p' && op != 'v' && op != 'y' && op != 'z' && op != 'o' && op != 't' && op != 'n') { reply_error(c, "400 Bad Request", "", "Bad request"); return; }
    const char *part = "";
    if (op == 'f' || op == 'd' || op == 'i' || op == 'g' || c->is_post) {
        char *amp = strchr(q, '&');
        if (amp) *amp = 0;
        new_name[0] = 0;
        if ((op == 'i' || op == 'g' || op == 'h' || op == 'v') && amp && strncmp(amp + 1, "o=", 2) == 0) {
            snprintf(new_name, sizeof new_name, "%.80s", amp + 3);
            part = new_name;
        }
        if (op == 'r' || op == 'y' || op == 'z') {   // "/?r=<path>&n=<new name>"
            if (amp && strncmp(amp + 1, "n=", 2) == 0) {
                new_name[0] = '/';
                strcpy(new_name + 1, amp + 3);
            }
            if (!web_url_decode(new_name) || strchr(new_name + (new_name[0] != 0), '/') || !web_path_ok(new_name) || !new_name[1]) {
                reply_error(c, "400 Bad Request", "", "This name can't be used"); return;
            }
        }
        memmove(c->path, q + 2, strlen(q + 2) + 1);
        if (!web_url_decode(c->path) || !web_path_ok(c->path)) { reply_error(c, "400 Bad Request", "", "Bad file or folder name"); return; }
    }

    make_full(c);
    if (c->is_post && (op == 'a' || op == 'b')) { change_floppy(c, op == 'b'); return; }
    if (op == 'i' || op == 'g' || (c->is_post && (op == 'k' || op == 'j'))) {
        if (web_name_hidden(strrchr(c->path, '/') + 1)) reply_error(c, "404 Not Found", "", "File not found");
          else if (op == 'g') start_part(c, full, part);
          else start_backup(c, op, full, part);
        return;
    }
    if (c->is_post && (op == 'c' || op == 'e')) { change_disk(c, op == 'e'); return; }
    if (c->is_post && op == 'o') { change_cd(c); return; }
    if (c->is_post && op == 'n') {           // Keys : "/" and 4 digits each
        const bool ok = web_screen_keys(c->path + 1);
        reply_error(c, ok ? "200 OK" : "409 Conflict", "", ok ? "Done" : "The PC does not read its keyboard");
        return;
    }
    if (c->is_post && op == 't') {
        const char *e = "SD card error";
        if (PM_EnableSD()) e = web_undo_set(c->path);
        PM_PICO_EnablePSRAM();
        reply_error(c, e ? "409 Conflict" : "200 OK", "", e ? e : "Done");
        return;
    }
    if (c->is_post && op == 's') { change_sound(c); return; }
    if (c->is_post && op == 'p') { change_setup(c); return; }
    if (c->is_post && op == 'h') { start_make(c, part); return; }
    if (c->is_post && op == 'w') { start_check(c); return; }
    if (c->is_post) {
        const char *name = strrchr(c->path, '/') + 1;
        if (!name[0] || web_name_hidden(name) || ((op == 'r' || op == 'y' || op == 'z') && web_name_hidden(new_name + 1))) { reply_error(c, "400 Bad Request", "", "This name can't be used"); return; }
        if (op == 'v' && !part[0]) { reply_error(c, "400 Bad Request", "", "Bad request"); return; }
        if (op == 'u' || op == 'v') { start_upload(c, op == 'v' ? part : ""); return; }
        if (op == 'y' || op == 'z') { start_copy(c, new_name + 1, op == 'z'); return; }
        if (op == 'x' || op == 'r') { change_name(c, op == 'r' ? new_name + 1 : NULL); return; }
        FRESULT mk = FR_NOT_READY;
        if (PM_EnableSD()) mk = f_mkdir(full);
        PM_PICO_EnablePSRAM();
        reply_fr(c, mk);
        return;
    }
    if (op == 'n') { start_screen(c); return; }
    if (op == 'l') {
        static char t[200];
        t[0] = 0;
        if (PM_EnableSD()) web_undo_text(t, sizeof t);
        PM_PICO_EnablePSRAM();
        reply_error(c, "200 OK", "", t);
        return;
    }
    if (op == 'q' && q[2] == 's') { static char t[160]; pm_soundcfg_state(t, sizeof t); reply_error(c, "200 OK", "", t); return; }
    if (op == 'q' && q[2] == 'e') {
        static char t[160];
        t[0] = 0;
        if (PM_EnableSD()) web_edit_text(t, sizeof t);
        PM_PICO_EnablePSRAM();
        reply_error(c, "200 OK", "", t);
        return;
    }
    if (op == 'q') {
#if PM_WEB_PSRAM
        char *rep = psc_calloc(1, 5400);
        if (!rep) { reply_error(c, "500 Error", "", "Not enough memory"); return; }
        web_report(rep, 5400); reply_error(c, "200 OK", "", rep); psc_free(rep); return;
#else
        static char rep[3400]; web_report(rep, sizeof rep); reply_error(c, "200 OK", "", rep); return;
#endif
    }
    if (op == 'f') { start_file(c, full); return; }
    FRESULT fr = FR_NOT_READY;
    if (PM_EnableSD()) fr = f_opendir(&c->dir, full);
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK) {
        if (fr == FR_NO_PATH || fr == FR_NO_FILE || fr == FR_INVALID_NAME) reply_error(c, "404 Not Found", "", "Folder not found");
          else reply_error(c, "503 Service Unavailable", "", "The SD card can't be read");
        return;
    }
    c->dir_open = true;
    c->tail_pos = 0;
    build_start(c);
}

// Exact check of a file of the folder. The SD is already enabled
static bool entry_in_use(const web_conn_t *c, const FILINFO *f)
{
    static char p[WEB_PATH_SIZE + sizeof f->fname + 4];
    static FIL t;                            // Too big for the stack
    if (!web_image_maybe(f->fname, f->fsize)) return false;
    snprintf(p, sizeof p, "0:%s/%s", c->path[1] ? c->path : "", f->fname);
    if (f_open(&t, p, FA_READ) != FR_OK) return false;
    bool used = web_image_in_use(&t);
    f_close(&t);
    return used;
}

// False if there is not enough space left in the buffer : Retry with an empty one
static bool add_entry(web_conn_t *c, web_out_t *o, const FILINFO *f)
{
    if (web_name_hidden(f->fname) || web_name_hidden(f->altname)) return true;
    bool dir = (f->fattrib & AM_DIR) != 0;
    bool used = !dir && entry_in_use(c, f);
    size_t mark = o->len;
    char t[48];

    if (used) web_out_str(o, "<tr data-d=0 data-u=1><td><span>");
    else {
        web_out_str(o, dir ? "<tr data-d=1><td><a href=\"/?d=" : "<tr data-d=0><td><a href=\"/?f=");
        if (c->path[1]) web_out_url(o, c->path);
        web_out_str(o, "/");
        web_out_url(o, f->fname);
        web_out_str(o, "\">");
    }
    web_out_html(o, f->fname);
    web_out_str(o, dir ? "/</a><td>" : used ? "</span> (in use)<td>" : "</a><td>");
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
    size_t left = sizeof page_tail - 1 - c->tail_pos, room = o->size - o->len;
    if (left > room) left = room;
    memcpy(o->buf + o->len, page_tail + c->tail_pos, left);
    o->len += left;
    c->tail_pos += (uint16_t)left;
    c->list_err = false;
    c->state = c->tail_pos == sizeof page_tail - 1 ? ST_FLUSH : ST_TAIL;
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
        if (o.size - o.len < 200) { set_out(c, &o); c->list_err = fr != FR_OK; c->state = ST_TAIL; return; }
        c->list_err = fr != FR_OK;
        build_tail(c, &o);
    }
    set_out(c, &o);
}

// Value of the header, NULL if it is another one
static const char *header_value(const char *l, const char *name)
{
    for (; *name; name++, l++) {
        char ch = *l;
        if (ch >= 'A' && ch <= 'Z') ch = (char)(ch + 32);
        if (ch != *name) return NULL;
    }
    while (*l == ' ') l++;
    return l;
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
        c->is_post = strcmp(l, "POST") == 0;
        char *end = strchr(url, ' ');
        if (!end || strncmp(end + 1, "HTTP/1.", 7) != 0) { c->bad = true; return; }
        *end = 0;
        if (url[0] != '/' || strlen(url) >= sizeof c->path) { c->bad = true; return; }
        strcpy(c->path, url);
        return;
    }
    const char *v;
    if ((v = header_value(l, "authorization:"))) {
        c->auth_sent = true;
        c->authed = !c->line_long && web_password_ok(v, web_password);
    } else if (header_value(l, "x-picomem:")) c->our_page = true;
    else if (header_value(l, "transfer-encoding:")) c->bad = true;       // Not supported
    else if ((v = header_value(l, "content-length:"))) {
        uint64_t n = 0;
        if (c->has_len || *v < '0' || *v > '9') { c->bad = true; return; }
        for (; *v >= '0' && *v <= '9'; v++) {
            if (n > 0xFFFFFFFFFFFFull) { c->bad = true; return; }
            n = n * 10 + (uint64_t)(*v - '0');
        }
        while (*v == ' ') v++;
        if (*v) { c->bad = true; return; }
        c->has_len = true;
        c->body_in = n;
    }
}

// End of the headers. Answer from the poll
static void headers_done(web_conn_t *c)
{
    c->state = ST_START;
    c->left = c->body_in;
    if (c->is_post && c->authed && c->our_page && !c->bad && !up_owner && c->path[0] == '/' && c->path[1] == '?' &&
        (c->path[2] == 'u' || c->path[2] == 'v' || c->path[2] == 'y' || c->path[2] == 'z') && c->path[3] == '=') {
        up_owner = c;                        // The file data may already follow
        up_head = up_tail = 0;
    }
}

// Returns the number of bytes used
static size_t feed(web_conn_t *c, const char *d, size_t n)
{
    size_t all = n;
    for (; n && c->state == ST_HEADERS; n--, d++) {
        if (*d == '\n') {
            if (c->line_len && c->line[c->line_len - 1] == '\r') c->line_len--;
            c->line[c->line_len] = 0;
            if (c->line_len == 0 && !c->line_long && !c->first_line) headers_done(c);
              else if (c->line_len || c->line_long) parse_line(c);
            c->line_len = 0; c->line_long = false;
        } else if (c->line_len < sizeof c->line - 1) c->line[c->line_len++] = *d;
          else c->line_long = true;
    }
    return all - n;
}

// Request body. Returns the number of bytes kept for the SD
static size_t feed_body(web_conn_t *c, const char *d, size_t n)
{
    if (n > c->body_in) n = (size_t)c->body_in;
    c->body_in -= n;
    if (up_owner != c) {
        if (c->drain_ms && !expired(c->drain_ms, WEB_DRAIN_MAX_MS)) c->last_ms = sys_now();
        return 0;
    }
    c->last_ms = sys_now();
    for (size_t i = 0; i < n; i++) up_ring[up_head++ % UP_RING] = (uint8_t)d[i];   // Never more than TCP_WND bytes waiting
    return n;
}

static err_t on_recv(void *arg, struct tcp_pcb *pcb, struct pbuf *p, err_t err)
{
    web_conn_t *c = (web_conn_t *)arg;
    (void)err;
    if (!p) {                                // Closed by the browser
        if (c) c->eof = true;
        if (c && c->state == ST_HEADERS) c->state = ST_FLUSH;   // Nothing to send : Closed by the next poll
        return ERR_OK;                       // Otherwise, finish to send the answer
    }
    size_t kept = 0;
    if (c) {
        if (c->state == ST_HEADERS) c->last_ms = sys_now();
        for (struct pbuf *q = p; q; q = q->next) {
            size_t n = feed(c, (const char *)q->payload, q->len);
            if (n < q->len) kept += feed_body(c, (const char *)q->payload + n, q->len - n);
        }
    }
    if (p->tot_len > kept) tcp_recved(pcb, (uint16_t)(p->tot_len - kept));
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
    if (PM_EnableSD()) f_unlink(UP_TMP);     // Left by a power off during an upload
    PM_PICO_EnablePSRAM();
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
    if (fw_go && expired(fw_go_ms, 1500)) pm_update_restart(fw.crc);   // The answer is sent
    for (int i = 0; i < WEB_CONNS; i++) {    // One connection per poll, the next one in use
        turn = (turn + 1) % WEB_CONNS;
        if (conns[turn].state != ST_FREE) break;
    }
    web_conn_t *c = &conns[turn];
    if (c->state == ST_FREE) return;

    if (expired(c->last_ms, c->file_open || c->state == ST_UPLOAD || c->state == ST_MAKE ? WEB_FILE_TIMEOUT_MS : WEB_TIMEOUT_MS)) {
        conn_abort(c);
        return;
    }
    if (c->state == ST_HEADERS) return;
    if (c->state == ST_START) { start_response(c); return; }
    if (c->state == ST_UPLOAD) { do_upload(c); return; }
    if (c->state == ST_MAKE) { do_make(c); return; }
    if (c->state == ST_COPY) { do_copy(c); return; }
    if (c->state == ST_CHECK) { do_check(c); return; }

    if (c->out_pos == c->out_len && !c->bk_send) {
        if (c->state == ST_FLUSH) {
            // Closing during an upload would hide the answer from the browser
            if (c->body_in && !c->drain_ms) c->drain_ms = sys_now() | 1;
            if (c->body_in && !c->eof && !expired(c->last_ms, WEB_DRAIN_MS)) return;
            conn_close(c);
            return;
        }
        if (c->state == ST_FILE) { if (!build_file(c)) { conn_abort(c); return; } }
          else if (c->state == ST_BACKUP) { if (!build_backup(c)) { conn_abort(c); return; } }
          else if (c->state == ST_SCREEN) build_screen(c);
          else if (c->state == ST_PAGE) build_start(c);
          else if (c->state == ST_HEAD) build_head(c);
          else build_list(c);
    }
    if (c->bk_send) {
        if (tcp_sndbuf(c->pcb) < sizeof c->bk_head ||
            tcp_write(c->pcb, c->bk_head, sizeof c->bk_head, TCP_WRITE_FLAG_COPY | (c->out_len ? TCP_WRITE_FLAG_MORE : 0)) != ERR_OK) return;
        c->bk_send = false;
        c->last_ms = sys_now();
        if (!c->out_len) tcp_output(c->pcb);
    }
    uint16_t n = c->out_len - c->out_pos, room = tcp_sndbuf(c->pcb);
    if (n > room) n = room;
    if (n && tcp_write(c->pcb, c->out + c->out_pos, n, TCP_WRITE_FLAG_COPY) == ERR_OK) {
        c->out_pos += n;
        c->last_ms = sys_now();
        tcp_output(c->pcb);
    }
}
