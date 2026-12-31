/* PicoMEM secure page helper : TLS client. No network here, it is also compiled for the tests */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct px_tls px_tls_t;
enum { PX_OK = 0, PX_WAIT = -1, PX_CLOSED = -2, PX_ERROR = -3 };

typedef struct {
    void *arg;
    int (*send)(void *arg, const uint8_t *b, size_t n);     // Bytes taken, or PX_WAIT, PX_CLOSED, PX_ERROR
    int (*recv)(void *arg, uint8_t *b, size_t n);
} px_io_t;

// Given by the caller of this file
void    *px_calloc(size_t n, size_t size);
void     px_free(void *p);
bool     px_random(uint8_t *b, size_t n);
uint32_t px_utc(void);                                      // Seconds since 1970, 0 : not known
int64_t  px_ms(void);

int       px_tls_start(void);                               // Loads the authorities. Number that could not be read, < 0 : no memory
px_tls_t *px_tls_open(const char *host, const px_io_t *io);
int       px_tls_handshake(px_tls_t *t);                    // PX_xx
bool      px_tls_offered(const px_tls_t *t);                // A remembered session was used : after an error, try again without it
extern uint32_t px_tls_resumed;                             // Connections that were continued from a remembered session
int       px_tls_read(px_tls_t *t, uint8_t *b, size_t n);   // Bytes, or PX_xx
bool      px_tls_left(px_tls_t *t);                           // Something was received that nobody read
int       px_tls_write(px_tls_t *t, const uint8_t *b, size_t n);
void      px_tls_reason(px_tls_t *t, char *text, size_t size);  // For the user, after PX_ERROR
void      px_tls_close(px_tls_t *t);
