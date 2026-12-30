JETWIN - Windows 3.1 setup for JetMEM

It gives Windows 3.1 a USB mouse on the PicoMEM, Sound Blaster sound and AdLib
music. It needs a 386 or newer and Windows 3.1, already installed.

BEFORE YOU START
- Exit Windows. JETWIN runs in DOS only.
- Mouse: PMMOUSE must be started before Windows, for example in AUTOEXEC.BAT.
- Sound: turn on Sound Blaster and AdLib in the PicoMEM settings. AUTOEXEC.BAT
  needs a SET BLASTER line with the same settings, for example
     SET BLASTER=A220 I5 D1 T3
- Sound: have your own Windows 3.1 disks ready. JETWIN takes the Sound Blaster
  and AdLib drivers from them (disk 5 of the set with 1.44 MB disks). They
  belong to Microsoft, so they are not on this disk.

INSTALL
1. Put this disk in B: (or A:), type B: and then JETWIN
2. Answer the questions.
3. Start Windows with WIN.
4. For the music, once: Control Panel, MIDI Mapper, choose "Ad Lib" in the
   Name list, Close.

If Windows is not in the PATH or in C:\WINDOWS, type its directory too:
     JETWIN D:\WIN31

GO BACK
Type JETWIN /U. This puts SYSTEM.INI back as it was before the first use of
JETWIN. Other changes made to it since then are lost too.

IF THE MUSIC DOES NOT PLAY
The AdLib driver of Windows does not wait long enough on fast PCs and then
finds no AdLib. JETWIN measures the PC and sets WriteDelay in the [adlib.drv]
section of SYSTEM.INI. If MIDI Mapper is not in the Control Panel, make this
number bigger, for example twice as big, and start Windows again.

LICENCES
JETWIN: GNU GPL version 2 or later. The source is JETWIN.C.
VBMOUSE.DRV: from VBADOS 0.67 by Javier S. Pedro, GNU GPL version 2 or later.
Its source is in VBADOS.ZIP. The licence is in COPYING.TXT.
They come with NO WARRANTY.
