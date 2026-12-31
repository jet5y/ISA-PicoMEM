JetMEM example disk with FreeDOS 1.4, for PCs with a PicoMEM card
-----------------------------------------------------------------
NET             starts the network (set up Wi-Fi on the PicoMEM web page)
BBS             list of BBSs to choose from, after NET. Or BBS address
WEB             web browser, after NET. Or WEB address
                Secure (https) sites need JetMEM 13 or later
WEB -screen     choose the screen size of the browser again
S:              the SHARED folder of the SD card
G:              the CD you chose on the PicoMEM web page
                (after changing the CD, wait 5 seconds before using it)
PMSPEED         tests the speed of the hard disk
EDIT            change a file, for example EDIT C:\AUTOEXEC.BAT

If there is no G: drive, turn on the CD drive in Settings on the PicoMEM
web page.
For Windows 3.1 use a disk with MS-DOS: it is not reliable with FreeDOS.

Software, with their licenses
  FreeDOS         www.freedos.org, GPL and others: C:\FREEDOS\DOC
  PMINIT, PMDFS   FreddyV, github.com/FreddyVRetro/ISA-PicoMEM
  PMMOUSE         CuteMouse for PicoMEM, GPL 2
  PM2000          Crynwr packet driver, GPL
  JETCD           JetMEM, GPL 2, github.com/jet5y/ISA-PicoMEM
  SHSUCDX         Jason Hood, freeware
  mTCP            Michael Brutman, GPL 3, brutman.com/mTCP
                  (TELNET has Zmodem added by JetMEM)
  BBSMENU         JetMEM, GPL 3
  JETBOOT         JetMEM, GPL 2
  MicroWeb        James Howard, GPL 2, github.com/jhhoward/MicroWeb
                  (changed by JetMEM, see CHANGES.TXT)
