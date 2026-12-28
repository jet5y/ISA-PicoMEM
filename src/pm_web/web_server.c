/* PicoMEM web page : small HTTP server on the lwIP raw API.
 *
 * Everything here (lwIP callbacks included) runs in the Core 0 main loop, like
 * the BIOS commands, so the SD and FatFs are never used by two codes at once.
 * Each poll does a small amount of work, to not delay the PC commands.
 */
#include "web_server.h"
#include "web_util.h"
#include "web_guard.h"
#include "web_floppy.h"
#include "../pm_libs/pm_soundcfg.h"
#include "../pm_libs/pm_update.h"
#include "../pm_libs/pm_uf2.h"
#include "web_samefile.h"
#include <stdio.h>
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
#define WEB_DRAIN_MS     5000      // Time left to the browser to read an error during an upload
#define UP_RING          8192      // Power of 2, more than the TCP window
#define UP_BLOCK         4096      // Written to the SD at once
#define UP_TMP           "0:/" WEB_TMP_NAME

typedef enum { ST_FREE = 0, ST_HEADERS, ST_START, ST_LIST, ST_TAIL, ST_FILE, ST_UPLOAD, ST_CHECK, ST_FLUSH } web_state_t;

typedef struct {
    struct tcp_pcb *pcb;
    web_state_t state;
    uint32_t last_ms;              // Last progress
    bool first_line, is_get, bad, authed, auth_sent, dir_open, file_open, list_err;
    bool is_post, our_page, has_len, eof;
    uint16_t line_len;
    bool line_long;
    char line[WEB_LINE_SIZE];
    char path[WEB_PATH_SIZE];
    union { DIR dir; FIL file; };  // See dir_open and file_open
    uint64_t left;                 // Bytes of the file still to read, or to write (Upload)
    uint64_t body_in;              // Bytes of the request body still to receive
    uint16_t out_len, out_pos, tail_pos;
    _Alignas(4) char out[WEB_OUT_SIZE];
} web_conn_t;

static web_conn_t conns[WEB_CONNS];

/* One upload at a time. The data goes to a temporary file, renamed when complete,
 * and an existing file is never replaced : A disk image used by the PC can't be damaged.
 * The received data is acknowledged once written, so the ring can't overflow. */
static web_conn_t *up_owner;
static FIL up_file;
static bool up_open;
static uint32_t up_head, up_tail;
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
    "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; connect-src 'self'\r\n" \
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
    "input,button,select{font:inherit;margin:.2rem}#m{min-height:1.5rem;position:sticky;top:0;background:inherit}"
    "</style><h1>PicoMEM SD card</h1><nav>";

static const char page_table[] =
    "</p><p><input type=file id=f multiple hidden><button id=u>Upload here</button> "
    "<button id=w>New folder</button><form id=g hidden><label>Folder name: <input id=n size=20></label>"
    "<button id=k>Create</button></form><div id=m role=status></div>"
    "<table><thead><tr><th>Name<th>Size<th>Modified</thead><tbody id=t>";

static const char page_tail[] =
    "</table><p>Click a file to download it. Disk images in use by the PC can't be downloaded, eject a floppy first. "
    "Image names: 13 characters maximum before .IMG. Don't change a floppy while the PC uses it.</p><script>"
    "var $=function(i){return document.getElementById(i)},t=$('t'),r=[].slice.call(t.rows),q=[],bad=[],n=0;"
    "r.forEach(function(x){x.n=x.cells[0].firstChild.textContent});"
    "r.sort(function(a,b){return b.dataset.d-a.dataset.d||a.n.localeCompare(b.n,undefined,{numeric:true})});"
    "r.forEach(function(x){t.appendChild(x)});"
    "var d=new URLSearchParams(location.search).get('d')||'/';if(d!='/')d+='/';"
    "function say(s){$('m').textContent=s}"
    "function lock(b){$('u').disabled=$('w').disabled=$('k').disabled=b;onbeforeunload=b?function(){return 'x'}:null}"
    "function post(k,p,name,body,done){var x=new XMLHttpRequest();x.open('POST','/?'+k+'='+encodeURIComponent(p)+(k=='r'?'&n='+encodeURIComponent(name):''));"
    "x.setRequestHeader('X-PicoMEM','1');"
    "x.upload.onprogress=function(e){if(k=='u'&&e.total)say(name+': '+Math.floor(e.loaded*100/e.total)+'%')};"
    "x.onload=function(){done(x.status<300?'':x.responseText)};x.onerror=function(){done('Connection lost')};x.send(body)}"
    "function end(e){lock(false);if(e)say(e);else location.reload()}"
    "function next(){var f=q.shift();if(!f){lock(false);if(bad.length)say(n+' added. Not added: '+bad.join('; '));else location.reload();return}"
    "if(r.some(function(x){return x.n.replace('/','').toLowerCase()==f.name.toLowerCase()}))"
    "{bad.push(f.name+' (already exists)');return next()}"
    "say(f.name+': 0%');post('u',d+f.name,f.name,f,function(e){if(e)bad.push(f.name+' ('+e.trim()+')');else n++;next()})}"
    "$('u').onclick=function(){$('f').value='';$('f').click()};"
    "$('f').onchange=function(){q=[].slice.call($('f').files);if(!q.length)return;bad=[];n=0;lock(true);next()};"
    "$('w').onclick=function(){$('g').hidden=!$('g').hidden;if(!$('g').hidden)$('n').focus()};"
    "$('g').onsubmit=function(e){e.preventDefault();var v=$('n').value.trim();if(!v)return say('Type a folder name');lock(true);"
    "post('m',d+v,'','',end)};"
    "function act(k,p,v){lock(true);post(k,p,v||'','',end)}"
    "function btn(c,s,f){var b=document.createElement('button');b.textContent=s;b.onclick=f;c.append(' ',b);return b}"
    "(function(){var s=$('s'),v=s.dataset.v.split('-'),e=[],h=document.createElement('span'),z;"
    "function sel(t,o,i){var l=document.createElement('label'),x=document.createElement('select');"
    "o.forEach(function(p){x.add(new Option(p[1],p[0]))});x.value=v[i];x.onchange=show;l.append(t+': ',x);s.append(l,' ');e.push(x)}"
    "function show(){var c=e[0].value,p=e[1].value,q=e[2].value,d=e[3].value;"
    "if(this==e[0]&&c!='n')p=e[1].value=c=='g'?240:220;"
    "e[1].disabled=e[2].disabled=e[3].disabled=c=='n';e[5].disabled=e[4].value=='0';"
    "h.textContent=c=='s'?'For DOS: SET BLASTER=A'+p+' I'+q+' D'+d+' T3':c=='g'?'For DOS: SET ULTRASND='+[p,d,d,q,q]:''}"
    "s.append('Sound at each start. ');"
    "sel('Card',[['n','None'],['s','Sound Blaster'],['g','Ultrasound']],0);sel('Port',[[220,220],[240,240]],1);"
    "sel('IRQ',[[3,3],[5,5],[7,7]],2);sel('DMA',[[1,1],[3,3]],3);sel('MIDI',[[0,'Off'],[1,'On']],4);"
    "sel('MIDI instruments',[[0,'General MIDI'],[1,'Roland MT-32']],5);"
    "z=btn(s,'Save sound',function(){lock(true);post('s','/'+e.map(function(x){return x.value}).join('-'),'','',"
    "function(m){lock(false);say(m||'Sound saved. It is active now, and at each start.')})});"
    "if(s.dataset.off)s.append(' Sound is Off in the PicoMEM setup menu: it will not start with the PC.');"
    "s.append(' ',h);show()})();"
    "(function(){var v=$('v'),h=document.createElement('input'),U='/PMUPDATE.UF2',g,b;h.type='file';h.accept='.uf2';"
    "btn(v,'Update firmware',function(){h.value='';h.click()});"
    "h.onchange=function(){var f=h.files[0];if(g)g.remove();if(!f)return;"
    "if(!/\\.uf2$/i.test(f.name)){say('Choose a .uf2 file');return}"
    "g=document.createElement('p');v.append(g);g.append('Leave your programs and go to the DOS prompt first. The card restarts to install it: "
    "do not turn the PC off before this page says so. ');b=btn(g,'Install '+f.name,function(){g.remove();lock(true);"
    "post('x',U,'','',function(){post('u',U,'Sending the firmware',f,function(e){if(e){lock(false);say(e);return}say('Checking the firmware...');"
    "post('w',U,'','',function(e){lock(false);if(e){say(e);return}$('u').disabled=$('w').disabled=true;wait(Date.now())})})})})};"
    "function wait(t){say('Installing, about 2 minutes. Do not turn the PC off. '+Math.floor((Date.now()-t)/1000)+' s');"
    "if(Date.now()-t>3e5){say('The card does not answer. Turn the PC off and on, then reload this page. If the card does not start, program it with the USB cable.');return}"
    "if(Date.now()-t<2e4){setTimeout(wait,1000,t);return}"
    "var x=new XMLHttpRequest();x.open('GET','/');x.timeout=4000;x.onloadend=function(){var p=x.status==200&&new DOMParser().parseFromString(x.responseText,'text/html').getElementById('v');"
    "if(!p){setTimeout(wait,2000,t);return}"
    "if(p.dataset.r=='ok'){v.querySelector('span').textContent=p.querySelector('span')?p.querySelector('span').textContent:'?';"
    "post('x',U,'','',function(){say('Firmware installed. Turn the PC off and on now.')})}"
    "else say('Not installed: '+(p.dataset.r||'the card has restarted')+'. Turn the PC off and on, the old firmware is still there.')};x.send()}})();"
    "[].forEach.call(document.querySelectorAll('.e'),function(b){b.onclick=function(){act(b.value,'/')}});"
    "r.forEach(function(x){if(!x.querySelector('a'))return;var c=x.cells[0],m=x.n.replace('/','');"
    "if(/^\\/floppy\\//i.test(d)&&/\\.img$/i.test(x.n))['a','b'].forEach(function(k){btn(c,'Put in '+k.toUpperCase()+':',function(){act(k,d+m)})});"
    "var o=btn(c,'More',function(){o.remove();"
    "var a=btn(c,'Rename',function(){a.remove();var i=document.createElement('input');i.value=m;c.append(' ',i);"
    "btn(c,'Save name',function(){var v=i.value.trim();if(v&&v!=m)act('r',d+m,v)});i.focus()});"
    "var z=btn(c,'Delete',function(){if(z.ok)act('x',d+m);else{z.ok=1;z.textContent='Click again to delete forever'}})})});</script>";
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
    c->out_len = (uint16_t)n; c->out_pos = 0;
    c->state = ST_FLUSH;
    if (up_owner == c) {                     // Upload refused or failed : Drop the data
        uint32_t n = up_head - up_tail;
        up_cancel();
        if (n) tcp_recved(c->pcb, (uint16_t)n);
    }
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
    web_out_str(&o, "</nav><p>In the PC:");
    for (uint8_t i = 0; i < 2; i++) {
        static char disk[96];
        web_floppy_name(i, disk, sizeof disk);
        web_out_str(&o, i ? " &nbsp; <b>B:</b> " : " <b>A:</b> ");
        web_out_html(&o, disk);
        web_out_str(&o, i ? " <button class=e value=b>Eject B:</button>" : " <button class=e value=a>Eject A:</button>");
    }
    {
        char s[24];
        pm_soundcfg_text(s, sizeof s);
        web_out_str(&o, "</p><p id=s data-v=\"");
        web_out_str(&o, s);
        web_out_str(&o, pm_soundcfg_enabled() ? "\">" : "\" data-off=1>");
    }
    web_out_str(&o, "</p><p id=v data-r=\"");
    web_out_html(&o, pm_update_result());
    web_out_str(&o, "\">Firmware: <span>" PM_FW_NAME "</span>");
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
    if (web_image_in_use(&c->file)) return false;      // Put in a drive during the download
    if (PM_EnableSD()) fr = f_read(&c->file, c->out, want, &got);
    PM_PICO_EnablePSRAM();
    if (fr != FR_OK || got != want) return false;
    c->left -= got;
    c->out_len = (uint16_t)got; c->out_pos = 0;
    if (!c->left) c->state = ST_FLUSH;
    return true;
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

static void start_upload(web_conn_t *c)
{
    static FILINFO fi;                       // Too big for the stack
    if (!c->has_len)      { reply_error(c, "411 Length Required", "", "File size missing"); return; }
    if (up_owner != c)    { reply_error(c, "503 Service Unavailable", "", "Another file is being added, try again later"); return; }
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
    if (c->left) {
        if (n < UP_BLOCK && n < c->left) {   // Wait for more
            if (c->eof) conn_abort(c);
            return;
        }
        if (n > UP_BLOCK) n = UP_BLOCK;      // up_tail is always a multiple of UP_BLOCK here : No wrap
        UINT done = 0;
        FRESULT fr = FR_NOT_READY;
        if (PM_EnableSD()) fr = f_write(&up_file, up_ring + up_tail % UP_RING, n, &done);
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

static void change_floppy(web_conn_t *c, uint8_t drive)
{
    static const struct { const char *status, *text; } t[] = {
        [WF_OK]          = { "200 OK", "Done" },
        [WF_NOT_FOUND]   = { "404 Not Found", "File not found" },
        [WF_NAME]        = { "400 Bad Request", "Not possible with this name or folder: 13 characters maximum before .IMG" },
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

static void change_sound(web_conn_t *c)
{
    static const struct { const char *status, *text; } t[] = {
        [SC_OK]      = { "200 OK", "Saved" },
        [SC_BAD]     = { "400 Bad Request", "Not possible" },
        [SC_IRQ_PM]  = { "409 Conflict", "This IRQ is used by the PicoMEM itself, choose another one" },
        [SC_IRQ_NET] = { "409 Conflict", "This IRQ is used by the network, choose another one" },
        [SC_START]   = { "409 Conflict", "The sound card can't start: port already used" },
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
    static const char *const w[] = { "/FLOPPY", "/HDD", "/CDROM", "/ROM", "/PICOMEM.CFG", "/CONFIG.TXT" };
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
    if (c->is_post && op != 'u' && op != 'm' && op != 'a' && op != 'b' && op != 'x' && op != 'r' && op != 's' && op != 'w') { reply_error(c, "400 Bad Request", "", "Bad request"); return; }
    if (op == 'f' || op == 'd' || c->is_post) {
        char *amp = strchr(q, '&');
        if (amp) *amp = 0;
        new_name[0] = 0;
        if (op == 'r') {                     // "/?r=<path>&n=<new name>"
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
    if (c->is_post && op == 's') { change_sound(c); return; }
    if (c->is_post && op == 'w') { start_check(c); return; }
    if (c->is_post) {
        const char *name = strrchr(c->path, '/') + 1;
        if (!name[0] || web_name_hidden(name) || (op == 'r' && web_name_hidden(new_name + 1))) { reply_error(c, "400 Bad Request", "", "This name can't be used"); return; }
        if (op == 'u') { start_upload(c); return; }
        if (op == 'x' || op == 'r') { change_name(c, op == 'r' ? new_name + 1 : NULL); return; }
        FRESULT mk = FR_NOT_READY;
        if (PM_EnableSD()) mk = f_mkdir(full);
        PM_PICO_EnablePSRAM();
        reply_fr(c, mk);
        return;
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
    build_head(c);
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
    if (c->is_post && c->authed && c->our_page && !c->bad && !up_owner && strncmp(c->path, "/?u=", 4) == 0) {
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
    if (up_owner != c) return 0;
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

    if (expired(c->last_ms, c->file_open || c->state == ST_UPLOAD ? WEB_FILE_TIMEOUT_MS : WEB_TIMEOUT_MS)) {
        conn_abort(c);
        return;
    }
    if (c->state == ST_HEADERS) return;
    if (c->state == ST_START) { start_response(c); return; }
    if (c->state == ST_UPLOAD) { do_upload(c); return; }
    if (c->state == ST_CHECK) { do_check(c); return; }

    if (c->out_pos == c->out_len) {
        if (c->state == ST_FLUSH) {
            // Closing during an upload would hide the answer from the browser
            if (c->body_in && !c->eof && !expired(c->last_ms, WEB_DRAIN_MS)) return;
            conn_close(c);
            return;
        }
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
