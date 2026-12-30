/* JETSETUP : puts the tools of the PicoMEM card on drive C: of any DOS PC
   Part of JetMEM. License : GPL version 2 or later
   JETSETUP      ask, then install      JETSETUP /Y   all the usual answers
   JETSETUP /U   put back the files that were changed */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <conio.h>
#include <dos.h>
#include <direct.h>
#include <io.h>

#define MAXL 400
static char *cfg[MAXL], *aut[MAXL]; static int nc, na;
static char src[80], buf[8192], line[300]; static int yes;
static const char old[]="C:\\JETMEM\\OLD\\", list[]="C:\\JETMEM\\OLD\\LIST.TXT";
static const char *cfgn="C:\\CONFIG.SYS";
static const char autn[]="C:\\AUTOEXEC.BAT";

static void fail(const char *a, const char *b)
{ printf("\nERROR: %s %s\nJETSETUP /U puts back the files that were changed.\n",a,b); exit(1); }

static int exist(const char *f) { return access(f,0)==0; }

static int copy(const char *a, const char *b)
{
  FILE *i=fopen(a,"rb"),*o; int n,ok=1; unsigned d,t;
  if (!i) return 0;
  if (exist(b)) _dos_setfileattr(b,_A_NORMAL);
  o=fopen(b,"wb"); if (!o) { fclose(i); return 0; }
  while ((n=fread(buf,1,sizeof buf,i))>0) if (fwrite(buf,1,n,o)!=n) { ok=0; break; }
  if (ferror(i) || fflush(o)) ok=0;
  _dos_getftime(fileno(i),&d,&t); _dos_setftime(fileno(o),d,t);
  fclose(i); if (fclose(o)) ok=0;
  return ok;
}

static int same(const char *a, const char *b)
{
  FILE *i=fopen(a,"rb"),*j=fopen(b,"rb"); int x=0,y=0;
  if (i && j) do { x=getc(i); y=getc(j); } while (x==y && x!=EOF); else x=1;
  if (i) fclose(i); if (j) fclose(j);
  return x==y;
}

/* Keep a copy of a file before it is changed */
static void keep(const char *f)
{
  char b[40]; int n=0; FILE *l;
  if (!exist(f)) strcpy(b,"NEW");                /* Made by us : undo takes it away */
  else {
    do sprintf(b,"%s%03d.BAK",old,n++); while (exist(b));
    if (!copy(f,b)) fail("can't write",b);
  }
  l=fopen(list,"a"); if (!l) fail("can't write",list);
  fprintf(l,"%s %s\n",b,f); if (fclose(l)) fail("can't write",list);
}

static int undo(void)
{
  static char *l[300]; int n=0,bad=0; char *p; FILE *f=fopen(list,"r");
  if (!f) { printf("There is nothing to undo.\n"); return 1; }
  while (n<300 && fgets(line,sizeof line,f)) l[n++]=strdup(strtok(line,"\r\n"));
  fclose(f);
  while (n--) {
    p=strchr(l[n],' '); if (!p) continue; *p++=0;
    if (!strcmp(l[n],"NEW")) {                   /* A copy stays : it can have changes of the user */
      if (!exist(p)) continue;
      sprintf(line,"%s%s",old,p+3); if (copy(p,line) && !remove(p)) printf("%s removed\n",p); else { printf("%s: can't remove it\n",p); bad=1; }
      continue;
    }
    printf("%s\n",p); if (!copy(l[n],p)) { printf("  can't write it\n"); bad=1; l[n][0]=0; }
    else remove(l[n]);
  }
  if (bad) return 1;
  remove(list); printf("Your old files are back. Restart the PC.\n"); return 0;
}

static int load(const char *f, char **l)
{
  FILE *i=fopen(f,"r"); int n=0; char *p;
  if (!i) return 0;
  while (fgets(line,sizeof line,i)) {
    if (strlen(line)>=sizeof line-1 || n>=MAXL-20) fail("too long:",f);
    p=strchr(line,'\n'); if (p) *p=0;
    l[n]=strdup(line); if (!l[n++]) fail("not enough memory","");
  }
  fclose(i); return n;
}

static void add(char **l, int *n, int at, const char *t)
{ int i; for (i=*n;i>at;i--) l[i]=l[i-1]; l[at]=strdup(t); if (!l[at]) fail("not enough memory",""); (*n)++; }

static void save(const char *f, char **l, int n)
{
  FILE *o; int i; char t[20];
  sprintf(t,"C:\\JETSET.$$$");                   /* The old file stays until the new one is complete */
  o=fopen(t,"w"); if (!o) fail("can't write",t);
  for (i=0;i<n;i++) fprintf(o,"%s\n",l[i]);
  if (ferror(o) | fclose(o)) fail("can't write",t);
  keep(f); if (exist(f)) _dos_setfileattr(f,_A_NORMAL);
  if (!copy(t,f)) fail("can't write",f);
  remove(t);
}

/* Text of a line in capitals, empty for a comment */
static char *up(const char *s)
{
  static char u[300]; strcpy(u,s); strupr(u); s=u;
  while (*s==' '||*s=='\t'||*s=='@') s++;
  if (*s==';' || !strncmp(s,"REM",3)&&!isalnum(s[3]) || !strncmp(s,"::",2)) return "";
  return (char*)s;
}
static int find(char **l, int n, const char *t)
{ int i; for (i=0;i<n;i++) if (strstr(up(l[i]),t)) return i; return -1; }
static int used(const char *t) { return find(cfg,nc,t)>=0 || find(aut,na,t)>=0; }

static int ask(const char *t)
{
  int c; printf("  %s? (Y/N) ",t); fflush(stdout);
  if (yes) c='Y'; else do { c=toupper(getch()); if (c==3||c==27) { printf("\nStopped. CONFIG.SYS and AUTOEXEC.BAT were not changed.\n"); exit(1); } } while (c!='Y'&&c!='N'&&c!=13);
  if (c==13) c='Y';
  printf("%c\n",c); return c=='Y';
}

static const char *dirs[]={"C:\\","C:\\PICOMEM\\","C:\\DOSDRV\\","C:\\UTILS\\",0};

/* Copy a folder of the disk. The programs also replace the old ones in the other folders */
static void folder(const char *d, int tools)
{
  struct find_t f; char a[100],b[60]; int i;
  sprintf(b,"C:\\%s",d); mkdir(b); printf("%s ",b); fflush(stdout);
  sprintf(a,"%s%s\\*.*",src,d);
  if (_dos_findfirst(a,_A_NORMAL|_A_RDONLY,&f)) fail("not on this disk:",d);
  do {
    sprintf(a,"%s%s\\%s",src,d,f.name); sprintf(b,"C:\\%s\\%s",d,f.name);
    if (!strcmp(f.name,"MTCP.CFG") && exist(b)) continue;     /* The settings of the user */
    if (!same(a,b)) { if (!copy(a,b) || !same(a,b)) fail("can't write",b); }
    putchar('.'); fflush(stdout);
    if (tools && !strstr(f.name,".TXT") && !strstr(f.name,".BAT")) for (i=0;dirs[i];i++) {
      sprintf(b,"%s%s",dirs[i],f.name);
      if (exist(b) && !same(a,b)) { keep(b); if (!copy(a,b)) fail("can't write",b); printf("\n  updated %s ",b); }
    }
  } while (!_dos_findnext(&f));
  printf("\n");
}

static int is(const char *u, const char *k)
{ int n=strlen(k); return !strncmp(u,k,n) && (u[n]==' '||u[n]=='='||u[n]=='\t'); }

int main(int argc, char **argv)
{
  struct diskfree_t df; char *p,*u; int i,pos,path=-1,lab,blast=0,sb,mou,sd,cd,clk,net,cc=0,ca=0;
  int blk;
  printf("JETSETUP 1.0 - Sets up your PicoMEM on drive C:\n\n");
  for (i=1;i<argc;i++) { if (!stricmp(argv[i],"/U")) return undo(); if (!stricmp(argv[i],"/Y")) yes=1; else { printf("JETSETUP      install or update\nJETSETUP /Y   install without asking any questions\nJETSETUP /U   put back the old files\n"); return 1; } }
  strcpy(src,argv[0]); p=strrchr(src,'\\'); if (p) p[1]=0; else src[0]=0;
  if (_osmajor<3 || _osmajor==3&&_osminor<30) { printf("DOS 3.3 or later is needed.\n"); return 1; }
  if (toupper(src[0])=='C') { printf("Run JETSETUP from the floppy, not from drive C:.\n"); return 1; }
  if (_dos_getdiskfree(3,&df)) { printf("There is no drive C:\n"); return 1; }
  if ((long)df.avail_clusters*df.sectors_per_cluster/2<3000L) { printf("3 MB must be free on drive C:. Nothing was changed.\n"); return 1; }
  if (!exist(cfgn) && exist("C:\\FDCONFIG.SYS")) cfgn="C:\\FDCONFIG.SYS";
  nc=load(cfgn,cfg); na=load(autn,aut);

  printf("PicoMEM programs already on C: will be updated.\nAnswer Y or N to each question, or press Esc to stop.\n\n");
  sb=!used("PMINIT") && ask("Use the PicoMEM as a Sound Blaster (N if you have a sound card)");
  mou=!used("MOUSE") && ask("Use a USB mouse plugged into the PicoMEM");
  sd=_osmajor>3 && !used("PMDFS") && ask("Show the SD card as drive S:");
  cd=!used("SBCD") && !used("JETCD") && !used("MSCDEX") && !used("SHSUCD") && ask("Show the PicoMEM's CD drive as drive G:");
  clk=!used("PMTIME") && ask("Set the date and time over Wi-Fi each time the PC starts");
  net=ask("Install the network programs and the web browser");
  printf("\n");

  mkdir("C:\\JETMEM"); mkdir("C:\\JETMEM\\OLD");
  folder("JETMEM",1);
  if (net) { folder("MTCP",0); folder("MICROWEB",0); }

  /* CONFIG.SYS */
  if (cd || sd) {
    for (i=0;i<nc;i++) if (is(up(cfg[i]),"LASTDRIVE")) break;
    blk=0; for (pos=0;pos<nc;pos++) if (up(cfg[pos])[0]=='[') blk=1;
    if (i<nc) { if (!strchr(up(cfg[i]),'Z')) { cfg[i]="LASTDRIVE=Z"; cc=1; } }
    else { if (blk) { add(cfg,&nc,nc,"[COMMON]"); blk=0; } add(cfg,&nc,nc,"LASTDRIVE=Z"); cc=1; }
    if (cd) { if (blk) add(cfg,&nc,nc,"[COMMON]"); add(cfg,&nc,nc,"DEVICE=C:\\JETMEM\\JETCD.SYS /D:JETCD01"); cc=1; }
  }
  /* AUTOEXEC.BAT : after ECHO OFF and SET BLASTER, before the first label or GOTO */
  pos=0;
  for (i=0;i<na;i++) {
    u=up(aut[i]); if (u[0]==':' || strstr(u,"GOTO ")) break;
    if (!strncmp(u,"ECHO OFF",8) && !pos) pos=i+1;
    if (!strncmp(u,"SET BLASTER",11)) { pos=i+1; blast=1; }
    if (is(u,"PATH") || is(u,"SET PATH")) path=i;
  }
  lab=pos;
  if (find(aut,na,"C:\\JETMEM;")<0 && find(aut,na,";C:\\JETMEM")<0) {
    if (path>=0) { add(aut,&na,path+1,"SET PATH=%PATH%;C:\\JETMEM"); if (path+1<pos) { pos++; lab++; } }
    else add(aut,&na,pos++,"SET PATH=%PATH%;C:\\JETMEM");
    ca=1; }
#define A(t) { add(aut,&na,pos++,t); ca=1; }
  if (sb) { if (!blast) A("SET BLASTER=A220 I5 D1 T3") A("C:\\JETMEM\\PMINIT.EXE /SB 1") }
  if (mou) A("C:\\JETMEM\\PMMOUSE.EXE")
  if (sd) A("C:\\JETMEM\\PMDFS.EXE S-S")
  if (cd) A("C:\\JETMEM\\SHSUCDX.COM /Q /D:?JETCD01,G")
  if (clk) A("@C:\\JETMEM\\PMTIME.COM")
  if (cc) save(cfgn,cfg,nc);
  if (ca) save(autn,aut,na);
  bdos(0x0D,0,0);
  printf("\nDone. Take the floppy out, wait 5 seconds, then restart the PC.\n");
  if (net) printf("Then type NET to start the network, and WEB to open the browser.\n");
  if (used("SBCD")||used("MSCDEX")) printf("Your CD driver was not changed.\n");
  printf("To undo this, run JETSETUP /U from this floppy.\n");
  return 0;
}
