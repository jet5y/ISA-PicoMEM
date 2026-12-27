// Protect the file being received by the web page from the DOS commands (PMDFS drive).
// FatFs does not lock the files here : Deleting it during the upload would damage the SD content.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#define WEB_TMP_NAME "PMUPLOAD.TMP"

static inline bool web_is_tmp(const char *path)
{
    static const char w[] = WEB_TMP_NAME;
    const char *n = path;
    for (const char *p = path; *p; p++) if (*p == '/' || *p == '\\' || *p == ':') n = p + 1;
    size_t i;
    for (i = 0; w[i]; i++) {
        char c = n[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 32);
        if (c != w[i]) return false;
    }
    while (n[i] == '.' || n[i] == ' ') i++;
    return n[i] == 0;
}
