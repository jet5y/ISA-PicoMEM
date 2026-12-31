// Part of the PSRAM used through the cache : much faster for data that is read many times. Core 0 main loop only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
bool  psc_start(void);                       // Also tests it. False if there is no PSRAM or if it has errors
void *psc_malloc(size_t n);                  // Not cleared
void *psc_calloc(size_t n, size_t size);     // NULL if there is no memory
void  psc_free(void *p);
int   psc_report(char *b, size_t size);
#ifdef __cplusplus
}
#endif
