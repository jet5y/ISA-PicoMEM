/* PicoMEM secure page helper : see pm_proxy.c and web_proxy.h */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
struct netif;
bool pm_proxy_start(struct netif *dos);
void pm_proxy_poll(void);                    // Core 0 main loop only
int  pm_proxy_report(char *b, size_t size);
#ifdef __cplusplus
}
#endif
