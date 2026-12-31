@ECHO OFF
SET DOSDIR=C:\FREEDOS
SET TEMP=C:\TEMP
SET TMP=C:\TEMP
SET MTCPCFG=C:\MTCP\MTCP.CFG
PATH C:\FREEDOS\BIN;C:\JETMEM;C:\MTCP
PROMPT $P$G
IF NOT EXIST C:\TEMP\NUL MD C:\TEMP

REM PicoMEM as a Sound Blaster. If you have a sound card, put REM before PMINIT
SET BLASTER=A220 I5 D1 T3
C:\JETMEM\PMINIT.EXE /SB 1

REM USB mouse plugged into the PicoMEM. For a serial or PS/2 mouse use CTMOUSE
C:\JETMEM\PMMOUSE.EXE

REM S: is the SD card, G: is the CD you chose on the PicoMEM web page
C:\JETMEM\PMDFS.EXE S-S
C:\JETMEM\SHSUCDX.COM /Q /D:?JETCD01,G

REM Set the date and time over Wi-Fi
C:\JETMEM\PMTIME.COM

ECHO.
ECHO JetMEM FreeDOS disk. For help, type: MORE C:\README.TXT
ECHO.
