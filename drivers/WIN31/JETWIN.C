/* JETWIN : sets up Windows 3.1 for a card with JetMEM (USB mouse, Sound Blaster, AdLib music)
   This program is free software; you can redistribute it and/or modify it under the terms of the
   GNU General Public License version 2, or (at your option) any later version. NO WARRANTY.
   Open Watcom : wcc -ms -0 -s -os JETWIN.C, wlink system dos

   JETWIN [Windows directory]      Install
   JETWIN /U [Windows directory]   Put the old SYSTEM.INI back */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dos.h>
#include <io.h>
#include <direct.h>

#define INI_MAX 24000u
#define IOBUF 1024u

static char ini[INI_MAX + 1], old[INI_MAX + 1];
static unsigned ini_len;
static char win[70], from[80], path[100], path2[100], line[100];
static unsigned char inb[IOBUF], outb[IOBUF], window[4096];

static const char *files[4]  = { "SNDBLST2.DRV", "MSADLIB.DRV", "VSBD.386", "VADLIBD.386" };
static const char *packed[4] = { "SNDBLST2.DR_", "MSADLIB.DR_", "VSBD.38_", "VADLIBD.38_" };

static int ask(const char *q)                        /* First letter of the answer, 0 : no more input */
{
    int i;
    printf("%s ", q);
    fflush(stdout);
    if (!fgets(line, sizeof line, stdin)) { printf("\n"); return 0; }
    for (i = 0; line[i] == ' '; i++) ;
    return line[i] == '\n' || line[i] == '\r' || !line[i] ? '\r' : toupper(line[i]);
}

static int yes(const char *q)
{
    for (;;) {
        const int c = ask(q);
        if (c == 'Y') return 1;
        if (c == 'N' || !c) return 0;
    }
}

static int exists(const char *p) { return access(p, 0) == 0; }

static int is_386(void);
#pragma aux is_386 = "pushf" "pop bx" "mov ax,7000h" "push ax" "popf" "pushf" "pop ax" "push bx" "popf" "and ax,7000h" value [ax] modify [bx];

static int in_windows(void)
{
    union REGS r;
    r.x.ax = 0x1600;
    int86(0x2F, &r, &r);
    if (r.h.al != 0 && r.h.al != 0x80) return 1;     /* Enhanced mode */
    r.x.ax = 0x4680;
    int86(0x2F, &r, &r);
    return r.x.ax == 0;                              /* Standard mode, or the DOS shell */
}

static int mouse_driver(void)
{
    union REGS r;
    if (!_dos_getvect(0x33)) return 0;
    r.x.ax = 0;
    int86(0x33, &r, &r);
    return r.x.ax == 0xFFFF;
}

static void flush_cache(void)                        /* SMARTDRV can keep the last writes for some seconds */
{
    union REGS r;
    r.x.ax = 0x4A10; r.x.bx = 0; r.x.cx = 0xEBAB;
    int86(0x2F, &r, &r);
    if (r.x.ax != 0xBABE) return;
    r.x.ax = 0x4A10; r.x.bx = 1;
    int86(0x2F, &r, &r);
}

/* ---- The text of SYSTEM.INI ---- */
static unsigned next_line(unsigned p)
{
    while (p < ini_len && ini[p] != '\n') p++;
    return p < ini_len ? p + 1 : p;
}

static unsigned line_end(unsigned p)                 /* Without the end of line and the spaces before it */
{
    unsigned e = p;
    while (e < ini_len && ini[e] != '\n') e++;
    while (e > p && (ini[e - 1] == '\r' || ini[e - 1] == ' ' || ini[e - 1] == '\t')) e--;
    return e;
}

static int replace(unsigned at, unsigned len, const char *s)
{
    const unsigned n = strlen(s);
    if (ini_len - len + n > INI_MAX) return 0;
    memmove(ini + at + n, ini + at + len, ini_len - at - len);
    memcpy(ini + at, s, n);
    ini_len = ini_len - len + n;
    ini[ini_len] = 0;
    return 1;
}

/* First line after [name], or ini_len + 1 when there is no such section */
static unsigned section(const char *name)
{
    unsigned p;
    const unsigned n = strlen(name);
    for (p = 0; p < ini_len; p = next_line(p))
        if (ini[p] == '[' && !strnicmp(ini + p + 1, name, n) && ini[p + 1 + n] == ']') return next_line(p);
    return ini_len + 1;
}

/* The value of a key : its place, or 0. value 0 : any */
static unsigned find(const char *sec, const char *key, const char *value, unsigned *len)
{
    unsigned p = section(sec), q, e;
    const unsigned n = strlen(key);
    for (; p < ini_len && ini[p] != '['; p = next_line(p)) {
        if (strnicmp(ini + p, key, n)) continue;
        q = p + n;
        while (ini[q] == ' ' || ini[q] == '\t') q++;
        if (ini[q] != '=') continue;
        q++;
        e = line_end(p);
        while (q < e && (ini[q] == ' ' || ini[q] == '\t')) q++;
        if (e < q) e = q;
        if (value && (e - q != strlen(value) || strnicmp(ini + q, value, e - q))) continue;
        *len = e - q;
        return q;
    }
    return 0;
}

static int add(const char *sec, const char *key, const char *value)
{
    static char t[160];
    unsigned p = section(sec), e;
    if (p > ini_len) {                               /* New section at the end */
        while (ini_len && (ini[ini_len - 1] == 26 || isspace((unsigned char)ini[ini_len - 1]))) ini_len--;
        ini[ini_len] = 0;
        sprintf(t, "%s[%s]\r\n", ini_len ? "\r\n\r\n" : "", sec);
        if (!replace(ini_len, 0, t)) return 0;
        p = ini_len;
    } else if (p == ini_len && ini[p - 1] != '\n') { /* The section is the last line, without an end of line */
        if (!replace(p, 0, "\r\n")) return 0;
        p = ini_len;
    }
    for (e = p; p < ini_len && ini[p] != '[' && ini[p] != 26; ) {  /* After the last line with text */
        const int text = line_end(p) > p;
        p = next_line(p);
        if (text) e = p;
    }
    sprintf(t, "%s%s=%s\r\n", ini[e - 1] == '\n' ? "" : "\r\n", key, value);
    return replace(e, 0, t);
}

static int set(const char *sec, const char *key, const char *value)
{
    unsigned len;
    const unsigned p = find(sec, key, 0, &len);
    return p ? replace(p, len, value) : add(sec, key, value);
}

static int add_once(const char *sec, const char *key, const char *value)
{
    unsigned len;
    return find(sec, key, value, &len) ? 1 : add(sec, key, value);
}

static int read_ini(void)
{
    FILE *f;
    sprintf(path, "%s\\SYSTEM.INI", win);
    f = fopen(path, "rb");
    if (!f) return 0;
    ini_len = fread(ini, 1, INI_MAX, f);
    if (ferror(f) || fgetc(f) != EOF) { fclose(f); return 0; }
    fclose(f);
    ini[ini_len] = 0;
    return ini_len > 0 && !memchr(ini, 0, ini_len);
}

/* ---- Files ---- */
static int copy(const char *a, const char *b)
{
    FILE *f = fopen(a, "rb"), *g;
    unsigned n;
    int ok = 1;
    if (!f) return 0;
    g = fopen(b, "wb");
    if (!g) { fclose(f); return 0; }
    while ((n = fread(inb, 1, IOBUF, f)) != 0) if (fwrite(inb, 1, n, g) != n) { ok = 0; break; }
    if (ferror(f)) ok = 0;
    fclose(f);
    if (fclose(g)) ok = 0;
    if (!ok) remove(b);
    return ok;
}

/* The compressed files of the Windows disks (SZDD, LZSS with a window of 4 KB) */
static int expand(const char *a, const char *b)
{
    static const unsigned char magic[9] = { 'S', 'Z', 'D', 'D', 0x88, 0xF0, 0x27, 0x33, 'A' };
    FILE *f = fopen(a, "rb"), *g;
    unsigned long left;
    unsigned w = 4096 - 16, o = 0, flags = 0, at, n;
    int c, d, ok = 0;
    if (!f) return 0;
    if (fread(inb, 1, 14, f) != 14 || memcmp(inb, magic, 9)) { fclose(f); return 0; }
    left = inb[10] | (unsigned)inb[11] << 8 | (unsigned long)inb[12] << 16 | (unsigned long)inb[13] << 24;
    if (!left || left > 200000) { fclose(f); return 0; }
    g = fopen(b, "wb");
    if (!g) { fclose(f); return 0; }
    memset(window, ' ', sizeof window);
#define PUT(x) { outb[o++] = window[w] = (unsigned char)(x); w = (w + 1) & 4095; left--; \
                 if (o == IOBUF) { if (fwrite(outb, 1, o, g) != o) goto end; o = 0; } }
    while (left) {
        flags >>= 1;
        if (!(flags & 0x100)) {
            if ((c = fgetc(f)) == EOF) goto end;
            flags = c | 0xFF00;
        }
        if ((c = fgetc(f)) == EOF) goto end;
        if (flags & 1) { PUT(c); continue; }
        if ((d = fgetc(f)) == EOF) goto end;
        at = c | (d & 0xF0) << 4;
        for (n = (d & 15) + 3; n && left; n--) { c = window[at]; at = (at + 1) & 4095; PUT(c); }
    }
    ok = !o || fwrite(outb, 1, o, g) == o;
end:
    fclose(f);
    if (fclose(g)) ok = 0;
    if (!ok) remove(b);
    return ok;
}

/* All drivers from the Windows disks of the user. Files which are there stay */
static int sound_files(void)
{
    char drive = 'A';
    int i;
    for (i = 0; i < 4; i++) {
        sprintf(path2, "%s\\SYSTEM\\%s", win, files[i]);
        while (!exists(path2)) {
            sprintf(path, "%c:\\%s", drive, packed[i]);
            if (exists(path)) {
                printf("Copying %s\n", files[i]);
                if (expand(path, path2)) break;
                printf("%s can not be read or written.\n", packed[i]);
            }
            printf("\nPut the Windows 3.1 disk with the file %s in drive %c:\n", packed[i], drive);
            printf("(Disk 5 of the set with 1.44 MB disks)\n");
            {
                const int c = ask("Enter: try again, A or B: use this drive, S: no sound drivers");
                if (c == 'S' || !c) return 0;
                if (c == 'A' || c == 'B') drive = (char)c;
            }
        }
    }
    return 1;
}

/* ---- The speed of the PC ---- */
/* The loop of MSADLIB.DRV : dec ax, jnz. A 486 needs more time for it when it is not in one line of its cache,
   so it runs at an address which is a multiple of 16, as fast as the PC can */
static unsigned char code_buf[32];
static void run(unsigned n, void __far *code);
#pragma aux run = "push cx" "push bx" "mov bx,sp" "call dword ptr ss:[bx]" "add sp,4" parm [ax] [cx bx] modify exact [ax bx];

/* MSADLIB.DRV starts a timer of 80 us and looks if it has ended after 7 * WriteDelay turns of an empty loop.
   Its own values (8, 14, 41 for a 286, 386, 486) are too short on fast PCs : it finds no AdLib */
static unsigned write_delay(void)
{
    volatile unsigned long __far *tick = (volatile unsigned long __far *)MK_FP(0x40, 0x6C);
    unsigned long t = *tick, n = 0, d;
    unsigned char *c = code_buf;
    while ((unsigned)c & 15) c++;
    memcpy(c, "\x48\x75\xFD\xCB", 4);              /* dec ax, jnz, retf */
    while (*tick == t) ;
    t = *tick;
    while (*tick - t < 6) { run(2000, (void __far *)c); n++; }       /* 6 ticks : 329.6 ms */
    d = n * 2000 / 7 * 110 / 32960 / 10 + 1;         /* 110 us : with margin */
    return d < 41 ? 41 : d > 9000 ? 9000 : (unsigned)d;
}

/* ---- */
static int find_windows(const char *arg)
{
    const char *p;
    unsigned n;
    if (arg) {
        if (strlen(arg) >= sizeof win) return 0;
        strcpy(win, arg);
        n = strlen(win);
        if (n && win[n - 1] == '\\') win[n - 1] = 0;
        sprintf(path, "%s\\SYSTEM.INI", win);
        return exists(path);
    }
    for (p = getenv("PATH"); p && *p; ) {
        const char *e = strchr(p, ';');
        n = e ? (unsigned)(e - p) : strlen(p);
        if (n && n < sizeof win) {
            memcpy(win, p, n);
            win[n] = 0;
            if (win[n - 1] == '\\') win[n - 1] = 0;
            sprintf(path, "%s\\WIN.COM", win);
            sprintf(path2, "%s\\SYSTEM.INI", win);
            if (exists(path) && exists(path2)) return 1;
        }
        p = e ? e + 1 : 0;
    }
    strcpy(win, "C:\\WINDOWS");
    return exists("C:\\WINDOWS\\SYSTEM.INI");
}

/* The new text is complete and checked on the disk before the old file goes */
static int write_ini(void)
{
    FILE *f;
    char tmp[100];
    int ok;
    sprintf(tmp, "%s\\SYSTEM.JE$", win);
    f = fopen(tmp, "wb");
    if (!f) return 0;
    ok = fwrite(ini, 1, ini_len, f) == ini_len;
    if (fclose(f)) ok = 0;
    if (ok && (f = fopen(tmp, "rb")) != 0) {
        ok = fread(old, 1, INI_MAX + 1, f) == ini_len && !memcmp(old, ini, ini_len);
        fclose(f);
    } else ok = 0;
    if (!ok) { remove(tmp); return 0; }
    sprintf(path, "%s\\SYSTEM.INI", win);
    if (remove(path)) { remove(tmp); return 0; }
    if (!rename(tmp, path)) return 1;
    sprintf(path2, "%s\\SYSTEM.JET", win);
    copy(path2, path);
    return 0;
}

static int undo(void)
{
    sprintf(path, "%s\\SYSTEM.JET", win);
    sprintf(path2, "%s\\SYSTEM.INI", win);
    if (!exists(path)) { printf("%s was not found. Nothing was changed.\n", path); return 1; }
    printf("This puts SYSTEM.INI back as it was before JETWIN. Changes which you or other\n"
           "programs made to it since then are lost too.\n");
    if (!yes("Continue (Y/N)?")) { printf("Nothing was changed.\n"); return 1; }
    if (!copy(path, path2)) { printf("The copy failed. Copy %s to SYSTEM.INI yourself.\n", path); return 1; }
    flush_cache();
    printf("DONE. The old Windows settings are back.\n");
    return 0;
}

static unsigned blaster(char c, unsigned base, unsigned def)
{
    const char *p = getenv("BLASTER");
    for (; p && *p; p++) if (toupper(*p) == c && (p == getenv("BLASTER") || p[-1] == ' ')) return (unsigned)strtoul(p + 1, 0, base);
    return def;
}

int main(int argc, char **argv)
{
    int a = 1, un = 0, mouse, sound, ok;
    unsigned port = 0, irq = 0, dma = 0, len, p;
    char num[12], *s;

    printf("JETWIN 1.1 - Windows 3.1 setup for JetMEM\n\n");
    if (a < argc && (argv[a][0] == '/' || argv[a][0] == '-')) {
        if (toupper(argv[a][1]) != 'U') { printf("JETWIN [Windows directory]     install\nJETWIN /U [Windows directory]  put the old settings back\n"); return 1; }
        un = 1;
        a++;
    }
    if (in_windows()) { printf("Windows is running. Exit Windows first, then start JETWIN again.\n"); return 1; }
    if (!find_windows(a < argc ? argv[a] : 0)) { printf("Windows was not found. Type JETWIN and its directory, for example JETWIN D:\\WINDOWS\n"); return 1; }
    printf("Windows directory: %s\n\n", win);
    if (un) return undo();
    if (!is_386()) { printf("This needs a 386 or a newer processor. Nothing was changed.\n"); return 1; }
    sprintf(path, "%s\\SYSTEM\\MIDIMAP.DRV", win);
    if (!exists(path)) { printf("This is not Windows 3.1: %s was not found. Nothing was changed.\n", path); return 1; }
    if (!read_ini()) { printf("SYSTEM.INI can not be read. Nothing was changed.\n"); return 1; }

    strcpy(from, argv[0]);
    s = strrchr(from, '\\');
    if (s) s[1] = 0; else from[0] = 0;

    mouse = yes("Install the driver for a USB mouse on the PicoMEM (Y/N)?");
    if (mouse && !mouse_driver())
        printf("NOTE: no DOS mouse driver is loaded now. Start PMMOUSE before Windows, for example\n"
               "in AUTOEXEC.BAT. Without it the mouse does not work in Windows.\n");
    printf("\n");
    sound = yes("Install Sound Blaster sound and AdLib music (Y/N)?");
    if (sound) {
        port = blaster('A', 16, 0x220);
        irq = blaster('I', 10, 5);
        dma = blaster('D', 10, 1);
        printf("%s port %X, IRQ %u, DMA %u\n", getenv("BLASTER") ? "From SET BLASTER:" : "There is no SET BLASTER. The usual values are", port, irq, dma);
        if (port < 0x210 || port > 0x280 || (port & 15) || (irq != 2 && irq != 3 && irq != 5 && irq != 7) || dma > 3 || dma == 2) {
            printf("The Windows driver can not use these values. The sound is not installed.\n");
            sound = 0;
        } else if (!yes("Are these the Sound Blaster settings of your PicoMEM (Y/N)?")) {
            printf("Correct SET BLASTER first, for example SET BLASTER=A220 I5 D1 T3\nThe sound is not installed.\n");
            sound = 0;
        }
    }
    if (sound && (p = find("drivers", "wave", 0, &len)) != 0 && len && strnicmp(ini + p, "sndblst2.drv", 12)) {
        printf("Windows already uses another sound driver: %.*s\n", (int)len, ini + p);
        if (!yes("Replace it (Y/N)?")) sound = 0;
    }
    if (sound) { printf("\n"); sound = sound_files(); if (!sound) printf("The sound is not installed.\n"); }
    if (!mouse && !sound) { printf("\nNothing to install. The Windows settings were not changed.\n"); return 1; }

    ok = 1;
    if (mouse) {
        sprintf(path, "%sVBMOUSE.DRV", from);
        sprintf(path2, "%s\\SYSTEM\\VBMOUSE.DRV", win);
        if (!copy(path, path2)) { printf("\nVBMOUSE.DRV can not be copied. The Windows settings were not changed.\n"); return 1; }
        ok = set("boot", "mouse.drv", "vbmouse.drv")
          && set("boot.description", "mouse.drv", "VBMouse int33 absolute mouse driver")
          && set("386Enh", "mouse", "*vmd");
    }
    if (ok && sound) {
        ok = add_once("386Enh", "device", "vsbd.386") && add_once("386Enh", "device", "vadlibd.386")
          && set("drivers", "Wave", "sndblst2.drv") && set("drivers", "MIDI", "msadlib.drv") && set("drivers", "MidiMapper", "midimap.drv");
        sprintf(num, "%X", port);
        ok = ok && set("sndblst.drv", "port", num);
        sprintf(num, "%u", irq);
        ok = ok && set("sndblst.drv", "int", num);
        sprintf(num, "%u", dma);
        ok = ok && set("sndblst.drv", "dmachannel", num);
        sprintf(num, "%u", write_delay());
        ok = ok && set("adlib.drv", "WriteDelay", num);
    }
    if (!ok) { printf("\nSYSTEM.INI is too long. It was not changed.\n"); return 1; }

    sprintf(path, "%s\\SYSTEM.INI", win);
    sprintf(path2, "%s\\SYSTEM.JET", win);
    if (!exists(path2) && !copy(path, path2)) { printf("\nThe backup SYSTEM.JET can not be written. The Windows settings were not changed.\n"); return 1; }
    if (!write_ini()) { printf("\nSYSTEM.INI can not be written. The Windows settings were not changed.\n"); return 1; }
    flush_cache();
    printf("\nDONE. Start Windows with WIN.\n");
    if (sound) printf("\nFor the music, do this once in Windows:\n"
                      "  Control Panel, MIDI Mapper, choose Ad Lib in the Name list, Close.\n"
                      "  (Choose Ad Lib, not Ad Lib general, for CANYON.MID and other Windows music)\n");
    printf("\nTo put the old settings back: JETWIN /U\n");
    return 0;
}
