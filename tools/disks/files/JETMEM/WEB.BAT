@ECHO OFF
REM WEB          = the home page
REM WEB address  = that page, http or https
REM WEB -screen  = choose the screen size again
SET MTCPCFG=C:\MTCP\MTCP.CFG
REM The PicoMEM opens the secure sites (JetMEM 13 or later)
SET HTTP_PROXY=192.0.2.1:8080
C:
CD \MICROWEB
MICROWEB %1 %2 %3
CD \
