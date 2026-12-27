// PicoMEM web page : HTTP server (Read only : List and download of the SD content)
#pragma once
#include <stdbool.h>
#ifdef __cplusplus
extern "C" {
#endif
bool web_server_start(const char *password);  // False if there is no password : The page is not available
void web_server_poll(void);                   // From the main loop only (FatFs and lwIP are not reentrant)
#ifdef __cplusplus
}
#endif
