# Makes the example disks of JetMEM : python mkdisk.py       (see README.md)
import sys,struct,time,io,zipfile,os,re
R=os.path.dirname(os.path.abspath(__file__)); TOP=os.path.join(R,'..','..'); DL=os.path.join(R,'dl')
OUT=os.path.join(TOP,'build','disks','out')
WEB=os.environ.get('JET_MICROWEB',os.path.join(TOP,'..','MicroWeb')); DOS=os.environ.get('JET_DOSTOOLS',os.path.join(TOP,'..','JetMEM-DOS-Tools'))
FD='FD14-LiteUSB.zip'; MTCP='mTCP_2026-12-23.zip'
rd=lambda p: open(os.path.join(R,p),'rb').read()
txt=lambda b: b.replace(b'\r',b'').replace(b'\n',b'\r\n')
PK='KERNEL FREECOM HIMEMX JEMM FDXMS286 XCOPY CHKDSK ATTRIB CHOICE COMP DEBUG DEFRAG DELTREE DISKCOMP DISKCOPY EDIT EDLIN FC FDISK FORMAT FIND KEYB KEYB_LAY LABEL MEM MODE MORE MOVE SHARE SHSUCDX SORT SWSUBST TREE UNDELETE FDAPM CTMOUSE APPEND NANSI DEVLOAD CWSDPMI UNZIP ZIP'.split()
ok83=lambda n: re.fullmatch(r"[A-Z0-9_\-$!#%&'()@^`{}~]{1,8}(\.[A-Z0-9_\-$!#%&'()@^`{}~]{1,3})?",n)
def freedos():                    # The first sectors, and the packages in the image of the FreeDOS download
    b=zipfile.ZipFile(os.path.join(DL,FD)).read('FD14LITE.img'); v=struct.unpack_from('<I',b,454)[0]*512
    bps,spc,res,nf,root,_,_,spf=struct.unpack_from('<HBHBHHBH',b,v+11); assert bps==512
    fat=v+res*512; rt=fat+nf*spf*512; data=rt+root*32; P={}
    def chain(c):
        o=[]
        while 2<=c<0xFFF8: a=data+(c-2)*spc*512; o.append(b[a:a+spc*512]); c=struct.unpack_from('<H',b,fat+2*c)[0]
        return b''.join(o)
    def walk(d):
        for i in range(0,len(d),32):
            e=d[i:i+32]
            if not e[0]: break
            if e[0] in(0xE5,46) or e[11]&8: continue
            n=e[:8].decode('cp437').strip()+'.'+e[8:11].decode('cp437').strip(); c,z=struct.unpack_from('<HI',e,26)
            if e[11]&16: walk(chain(c))
            elif n.endswith('.ZIP'): assert n[:-4] not in P or P[n[:-4]]==chain(c)[:z],n; P[n[:-4]]=chain(c)[:z]
    walk(b[rt:data]); return b[:64*512],P
def content():
    F={}
    P=freedos()[1]
    for p in PK:
        z=zipfile.ZipFile(io.BytesIO(P[p]))
        for i in z.infolist():
            n=i.filename.upper().split('/'); d=i.date_time
            if n[-1]=='' or not ok83(n[-1]): continue
            if n[0]=='BIN' and len(n)==2 and n[1] not in('KERNL386.SYS','KERNL86N.SYS','KERNL86.SYS','HIMEMX2.EXE'): F['FREEDOS/BIN/'+n[1]]=(z.read(i),d)
            if n[0]=='DOC' and all(ok83(x) for x in n[1:]): F['FREEDOS/DOC/'+'/'.join(n[1:])]=(z.read(i),d)
            if p=='KERNEL' and n[-1]=='KERNL86.SYS': F['KERNEL.SYS']=(z.read(i),d)
            if p=='FREECOM' and n==['BIN','COMMAND.COM']: F['COMMAND.COM']=(z.read(i),d)
    now=time.localtime()[:6]
    def zipin(z,to,skip=()):
        z=zipfile.ZipFile(os.path.join(DL,z))
        for i in z.infolist():
            n=i.filename.upper()
            if not n.endswith('/') and not n.startswith(skip): F[to+n]=(z.read(i),i.date_time)
    zipin(MTCP,'MTCP/')
    for n,p in {'PMINIT.EXE':'drivers/PMINIT.EXE','PMMOUSE.EXE':'drivers/PMMOUSE.EXE','PM2000.COM':'drivers/PM2000.COM','PMDFS.EXE':'drivers/PMDFS.EXE','PMDFS3.EXE':'drivers/PMDFS3.EXE','PMEMM.EXE':'drivers/PMEMM.EXE','PMUMB.SYS':'src/drivers/PMUMB/PMUMB.SYS','PMTIME.COM':'src/drivers/PMTOOLS/asm/PMTIME.COM','PMSPEED.COM':'src/drivers/PMTOOLS/asm/PMSPEED.COM','JETCD.SYS':'drivers/JETCD/JETCD.SYS'}.items():
        F['JETMEM/'+n]=(rd(os.path.join(TOP,p)),now)
    # Our versions : MicroWeb, Telnet with Zmodem, the BBS list, the restart after an update
    for n,r,p in [('MICROWEB/MICROWEB.EXE',WEB,'project/DOS/MicroWeb.exe'),('MICROWEB/CHANGES.TXT',WEB,'CHANGES-JETMEM.txt'),('MICROWEB/COPYING.TXT',WEB,'COPYING.md'),
                  ('MICROWEB/CGA.DAT',WEB,'CGA.dat'),('MICROWEB/EGA.DAT',WEB,'EGA.dat'),('MICROWEB/DEFAULT.DAT',WEB,'Default.dat'),('MICROWEB/LOWRES.DAT',WEB,'LowRes.dat'),
                  ('MTCP/TELNET.EXE',DOS,'telnet/TELNET.EXE'),('JETMEM/BBSMENU.EXE',DOS,'bbsmenu/BBSMENU.EXE'),('JETMEM/BBS.LST',DOS,'bbsmenu/files/BBS.LST'),('JETMEM/JETBOOT.COM',TOP,'src/drivers/PMTOOLS/asm/JETBOOT.COM')]:
        b=rd(os.path.join(r,p)); F[n]=(txt(b) if p.endswith(('.txt','.md')) else b,now)
    F['JETMEM/SHSUCDX.COM']=F['FREEDOS/BIN/SHSUCDX.COM']; F['JETMEM/GPL2.TXT']=F['FREEDOS/DOC/KERNEL/COPYING']
    for r,_,l in os.walk(os.path.join(R,'files')):
        for f in l:
            p=os.path.relpath(os.path.join(r,f),os.path.join(R,'files')).replace(os.sep,'/').upper(); b=txt(rd(os.path.join(r,f))); assert all(x<127 for x in b),p; F[p]=(b,now)
    return F
def build(out,cyl,heads,spc,F,label='JETMEM'):
    spt=63; total=cyl*heads*spt; start=spt; n=total-start; res=1; rootn=512; spf=1
    while spf*256<(n-res-2*spf-rootn//16)//spc+2: spf+=1
    clus=(n-res-2*spf-rootn//16)//spc; assert 4085<clus<65525,clus
    raw=freedos()[0]; src=raw[63*512:]
    mbr=bytearray(raw[:512]); mbr[440:446]=struct.pack('<IH',0x4A450000|(cyl&0xFFFF),0)
    chs=lambda c,h,s: bytes([h,s|(c>>2&0xC0),c&255])
    mbr[446:510]=b'\x80'+chs(0,1,1)+b'\x06'+chs(cyl-1,heads-1,spt)+struct.pack('<II',start,n)+bytes(48)
    bs=bytearray(src[:512]); struct.pack_into('<HBHBHHBHHHII',bs,11,512,spc,res,2,rootn,0,0xF8,spf,spt,heads,start,n)
    bs[36]=0x80; bs[37]=0; bs[38]=0x29; bs[39:43]=struct.pack('<I',int(time.time())&0xFFFFFFFF); bs[43:62]=label.ljust(11).encode()+b'FAT16   '
    fat=[0xFFF8,0xFFFF]; data=bytearray(); csz=spc*512
    def alloc(b):
        k=(len(b)+csz-1)//csz
        if not k: return 0
        c=len(fat); fat.extend([c+i+1 for i in range(k-1)]+[0xFFFF]); data.extend(b+bytes(k*csz-len(b))); return c
    def ent(name,attr,c,size,d):
        a,_,e=name.partition('.') if name[0]!='.' else (name,'','')
        return struct.pack('<8s3sB10xHHHI',a.ljust(8).encode(),e.ljust(3).encode(),attr,d[3]<<11|d[4]<<5|d[5]//2,(max(d[0],1980)-1980)<<9|d[1]<<5|d[2],c,size)
    tree={}
    for p,v in F.items():
        t=tree; q=p.split('/')
        for x in q[:-1]: t=t.setdefault(x,{})
        t[q[-1]]=v
    now=time.localtime()[:6]
    order=lambda t: sorted(t.items(),key=lambda x:({'KERNEL.SYS':0,'COMMAND.COM':1}.get(x[0],2),isinstance(x[1],tuple),x[0]))
    def direc(t,parent,root=False):
        if root: me=0
        else:
            k=((len(t)+2)*32+csz-1)//csz; me=alloc(b'\1'*(k*csz))
        e=ent(label,8,0,0,now) if root else ent('.',16,me,0,now)+ent('..',16,parent,0,now)
        for x,v in order(t):
            if isinstance(v,tuple): e+=ent(x,0x20,alloc(v[0]),len(v[0]),v[1])
            else: e+=ent(x,16,direc(v,me),0,now)
        if root: assert len(t)<rootn; return e
        o=(me-2)*csz; data[o:o+k*csz]=e+bytes(k*csz-len(e)); return me
    root=direc(tree,0,True); assert len(fat)<=clus+2
    fb=struct.pack('<%dH'%len(fat),*fat); fb+=bytes(spf*512-len(fb))
    with open(out,'wb') as f:
        f.write(mbr); f.seek(start*512); f.write(bs+fb+fb+root+bytes(rootn*32-len(root))+data); f.truncate(total*512)
    print(out,total*512,'clusters',clus,'files',len(F),'used MB',round(len(data)/1e6,1))
def floppy(out,F):
    keep={'DHCP.EXE','FTP.EXE','FTPSRV.EXE','PING.EXE','TELNET.EXE','HTGET.EXE','SNTP.EXE','IRCJR.EXE','COPYING.TXT','00_MTCP.TXT','MTCP.CFG'}
    G={p:v for p,v in F.items() if p.startswith(('JETMEM/','MICROWEB/')) or (p.startswith('MTCP/') and p[5:] in keep)}
    now=time.localtime()[:6]; G['JETSETUP.EXE']=(rd('../../drivers/JETCD/JETSETUP.EXE'),now); G['README.TXT']=(txt(rd('SETUP.TXT')),now)
    fat=[0xFF0,0xFFF]; data=bytearray()
    def alloc(b):
        k=(len(b)+511)//512; c=len(fat); fat.extend([c+i+1 for i in range(k-1)]+[0xFFF]); data.extend(b+bytes(k*512-len(b))); return c
    def ent(n,at,c,z,d):
        a,_,e=n.partition('.') if n[0]!='.' else (n,'','')
        return struct.pack('<8s3sB10xHHHI',a.ljust(8).encode(),e.ljust(3).encode(),at,d[3]<<11|d[4]<<5|d[5]//2,(d[0]-1980)<<9|d[1]<<5|d[2],c,z)
    root=ent('JETSETUP',8,0,0,now)
    for p in ('JETSETUP.EXE','README.TXT'): root+=ent(p,32,alloc(G[p][0]),len(G[p][0]),G[p][1])
    for d in ('JETMEM','MTCP','MICROWEB'):
        l=sorted(p for p in G if p.startswith(d+'/')); k=((len(l)+2)*32+511)//512; me=alloc(bytes(k*512)); e=ent('.',16,me,0,now)+ent('..',16,0,0,now)
        for p in l: e+=ent(p.split('/')[1],32,alloc(G[p][0]),len(G[p][0]),G[p][1])
        data[(me-2)*512:(me-2)*512+len(e)]=e; root+=ent(d,16,me,0,now)
    assert len(fat)<=2849,len(fat); fb=bytearray(9*512)
    for i,v in enumerate(fat):
        q=i*3//2
        if i&1: fb[q]|=(v&15)<<4; fb[q+1]=v>>4
        else: fb[q]=v&255; fb[q+1]|=v>>8
    boot=open(os.path.join(R,'../../drivers/WIN31/JETWIN.IMG'),'rb').read(512).replace(b'JETWIN     ',b'JETSETUP   ')
    b=boot+fb+fb+root.ljust(14*512,b'\0')+data; open(out,'wb').write(b.ljust(1474560,b'\0')); print(out,'free KB',(2849-len(fat))//2,'files',len(G))
if __name__=='__main__':
    os.makedirs(OUT,exist_ok=True); F=content(); o=lambda n: os.path.join(OUT,n)
    floppy(o('JETSETUP.IMG'),F); build(o('FD_500M.IMG'),1014,16,16,F); build(o('FD_2G.IMG'),520,128,64,F)
