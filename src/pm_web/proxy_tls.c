/* PicoMEM secure page helper : TLS client, see proxy_tls.h */
#include "proxy_tls.h"
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "mbedtls/platform.h"
#include "mbedtls/platform_time.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/ecp.h"
#include "ca_table.h"

#define ECP_STEP 250u                    // Size of the pieces of the long calculations

#define SITES     8                      // Remembered sessions
#define SITE_NAME 128                    // Longer names are not remembered
#define SITE_SEC  3600u                  // After an hour, or when the clock was changed, the certificate is checked again
#define SITE_TICKET 2048                 // A larger ticket is not worth its memory

struct px_tls { mbedtls_ssl_context ssl; px_io_t io; int error; bool offered; char host[SITE_NAME]; };

static struct site { mbedtls_ssl_session s; uint32_t checked; int64_t used; char host[SITE_NAME]; } *sites[SITES];
uint32_t px_tls_resumed;

static bool ready;
static mbedtls_entropy_context entropy;
static mbedtls_ctr_drbg_context drbg;
static mbedtls_ssl_config conf;
static mbedtls_x509_crt roots;

int mbedtls_hardware_poll(void *data, unsigned char *out, size_t len, size_t *olen)
{
    (void)data;
    *olen = 0;
    if (!px_random(out, len)) return MBEDTLS_ERR_ENTROPY_SOURCE_FAILED;
    *olen = len;
    return 0;
}

mbedtls_ms_time_t mbedtls_ms_time(void) { return px_ms(); }
static mbedtls_time_t now(mbedtls_time_t *t) { mbedtls_time_t v = (mbedtls_time_t)px_utc(); if (t) *t = v; return v; }

struct tm *mbedtls_platform_gmtime_r(const mbedtls_time_t *tt, struct tm *o)
{
    int64_t t = (int64_t)*tt, days = t / 86400, s = t % 86400;
    int z = (int)days + 719468, era = z / 146097, doe = z - era * 146097;
    int yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    memset(o, 0, sizeof *o);
    o->tm_mday = doy - (153 * mp + 2) / 5 + 1;
    o->tm_mon = mp < 10 ? mp + 2 : mp - 10;
    o->tm_year = yoe + era * 400 + (o->tm_mon <= 1) - 1900;
    o->tm_hour = (int)(s / 3600); o->tm_min = (int)(s / 60 % 60); o->tm_sec = (int)(s % 60);
    return o;
}

int px_tls_start(void)
{
    static const uint16_t groups[] = { MBEDTLS_SSL_IANA_TLS_GROUP_SECP256R1, MBEDTLS_SSL_IANA_TLS_GROUP_SECP384R1, MBEDTLS_SSL_IANA_TLS_GROUP_NONE };
    if (ready) return 0;
    mbedtls_platform_set_calloc_free(px_calloc, px_free);
    mbedtls_platform_set_time(now);
    mbedtls_entropy_init(&entropy); mbedtls_ctr_drbg_init(&drbg); mbedtls_ssl_config_init(&conf); mbedtls_x509_crt_init(&roots);
    int bad = 0;
    for (size_t i = 0; i < CA_COUNT; i++) if (mbedtls_x509_crt_parse_der_nocopy(&roots, ca_data + ca_list[i].at, ca_list[i].len)) bad++;
    if (bad == CA_COUNT || mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, NULL, 0) ||
        mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) {
        mbedtls_x509_crt_free(&roots); mbedtls_ssl_config_free(&conf); mbedtls_ctr_drbg_free(&drbg); mbedtls_entropy_free(&entropy);
        return -1;
    }
    mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
    mbedtls_ssl_conf_ca_chain(&conf, &roots, NULL);
    mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_groups(&conf, groups);
    mbedtls_ecp_set_max_ops(ECP_STEP);
    ready = true;
    return bad;
}

static int from_io(int r, int wait) { return r >= 0 ? r : r == PX_WAIT ? wait : r == PX_CLOSED ? 0 : MBEDTLS_ERR_SSL_INTERNAL_ERROR; }
static int bio_send(void *c, const unsigned char *b, size_t n) { px_tls_t *t = c; int r = from_io(t->io.send(t->io.arg, b, n), MBEDTLS_ERR_SSL_WANT_WRITE); return r ? r : MBEDTLS_ERR_SSL_CONN_EOF; }
static int bio_recv(void *c, unsigned char *b, size_t n) { px_tls_t *t = c; return from_io(t->io.recv(t->io.arg, b, n), MBEDTLS_ERR_SSL_WANT_READ); }

// ---- Sessions. One belongs to the name of the site it was made with, and is never offered to another ----

static void site_drop(int i) { mbedtls_ssl_session_free(&sites[i]->s); mbedtls_platform_zeroize(sites[i], sizeof *sites[i]); px_free(sites[i]); sites[i] = NULL; }

static int site_find(const char *host)
{
    if (*host) for (int i = 0; i < SITES; i++) if (sites[i] && !strcmp(sites[i]->host, host)) return i;
    return -1;
}

static void site_offer(px_tls_t *t)
{
    const int i = site_find(t->host);
    if (i < 0) return;
    if (px_utc() - sites[i]->checked > SITE_SEC) { site_drop(i); return; }     // Also if the clock went back
    t->offered = mbedtls_ssl_set_session(&t->ssl, &sites[i]->s) == 0;
}

static void site_keep(px_tls_t *t)                   // After a good handshake
{
    if (!*t->host) return;
    struct site *n = px_calloc(1, sizeof *n);
    if (!n) return;
    mbedtls_ssl_session_init(&n->s);
    if (mbedtls_ssl_get_session(&t->ssl, &n->s) || n->s.MBEDTLS_PRIVATE(ticket_len) > SITE_TICKET) { mbedtls_ssl_session_free(&n->s); px_free(n); return; }
    n->checked = px_utc(); n->used = px_ms();
    memcpy(n->host, t->host, sizeof n->host);
    int i = site_find(t->host);
    if (i >= 0) {
        if (!memcmp(sites[i]->s.MBEDTLS_PRIVATE(master), n->s.MBEDTLS_PRIVATE(master), sizeof n->s.MBEDTLS_PRIVATE(master))) {
            n->checked = sites[i]->checked;          // Continued : the certificate was not sent again
            px_tls_resumed++;
        }
        site_drop(i);
    } else {
        i = 0;
        for (int k = 0; k < SITES; k++) { if (!sites[k]) { i = k; break; } if (sites[k]->used < sites[i]->used) i = k; }
        if (sites[i]) site_drop(i);
    }
    sites[i] = n;
}

bool px_tls_offered(const px_tls_t *t) { return t && t->offered; }

px_tls_t *px_tls_open(const char *host, const px_io_t *io)
{
    if (!ready || !px_utc()) return NULL;            // The dates of the certificates can't be checked without the clock
    px_tls_t *t = px_calloc(1, sizeof *t);
    if (!t) return NULL;
    t->io = *io;
    mbedtls_ssl_init(&t->ssl);
    if (mbedtls_ssl_setup(&t->ssl, &conf) || mbedtls_ssl_set_hostname(&t->ssl, host)) { px_tls_close(t); return NULL; }
    if (strlen(host) < SITE_NAME) strcpy(t->host, host);
    site_offer(t);
    mbedtls_ssl_set_bio(&t->ssl, t, bio_send, bio_recv, NULL);
    return t;
}

static int result(px_tls_t *t, int r)
{
    if (r >= 0) return r;
    if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE || r == MBEDTLS_ERR_SSL_CRYPTO_IN_PROGRESS) return PX_WAIT;
    if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return PX_CLOSED;
    t->error = r;
    return PX_ERROR;
}

int px_tls_handshake(px_tls_t *t)
{
    const int r = result(t, mbedtls_ssl_handshake(&t->ssl));
    if (r == PX_OK) site_keep(t);
    else if (r != PX_WAIT && t->offered) { const int i = site_find(t->host); if (i >= 0) site_drop(i); }
    return r;
}
int px_tls_read(px_tls_t *t, uint8_t *b, size_t n) { int r = mbedtls_ssl_read(&t->ssl, b, n); return r == 0 ? PX_CLOSED : result(t, r); }
bool px_tls_left(px_tls_t *t) { return mbedtls_ssl_get_bytes_avail(&t->ssl) != 0; }
int px_tls_write(px_tls_t *t, const uint8_t *b, size_t n) { return result(t, mbedtls_ssl_write(&t->ssl, b, n)); }

void px_tls_reason(px_tls_t *t, char *text, size_t size)
{
    const uint32_t f = mbedtls_ssl_get_verify_result(&t->ssl);
    const char *s = NULL;
    if (t->error == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED && f && f != 0xFFFFFFFFu)
        s = f & MBEDTLS_X509_BADCERT_EXPIRED ? "The certificate of this site is out of date" :
            f & MBEDTLS_X509_BADCERT_CN_MISMATCH ? "The certificate belongs to another site" :
            f & MBEDTLS_X509_BADCERT_NOT_TRUSTED ? "The certificate was not made by a known authority" :
            f & MBEDTLS_X509_BADCERT_FUTURE ? "The certificate is not valid yet" : "The certificate of this site is not valid";
    else if (t->error == MBEDTLS_ERR_SSL_ALLOC_FAILED || t->error == MBEDTLS_ERR_X509_ALLOC_FAILED) s = "Not enough memory";
    if (s) snprintf(text, size, "%s", s);
    else snprintf(text, size, "No common way to connect securely (code -%04X)", (unsigned)-t->error);
}

void px_tls_close(px_tls_t *t)
{
    if (!t) return;
    mbedtls_ssl_free(&t->ssl);
    mbedtls_platform_zeroize(t, sizeof *t);
    px_free(t);
}
