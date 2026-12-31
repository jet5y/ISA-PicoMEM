@ECHO OFF
REM Starts the network of the card. Needed once after each start of the PC
SET MTCPCFG=C:\MTCP\MTCP.CFG
C:\JETMEM\PM2000 0x60
C:\MTCP\DHCP
IF ERRORLEVEL 1 GOTO BAD
ECHO.
ECHO Network ready. Type BBS or WEB, then an address.
GOTO END
:BAD
ECHO.
ECHO NO NETWORK. Type NET to try again.
:END
