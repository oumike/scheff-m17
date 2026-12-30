#pragma once

// Splits the M17 hostfile JSON into its reflector objects as it streams in,
// so the whole file (200 KB and growing) never has to sit in RAM at once.
// Each complete object in the top-level "reflectors" array is handed to the
// callback as text; objects longer than HOSTFILE_SCAN_OBJ_MAX are skipped.

#include <stdbool.h>
#include <stddef.h>

#define HOSTFILE_SCAN_OBJ_MAX 4096

typedef void (*hostfile_scan_cb_t)(const char *obj, size_t len, void *arg);

typedef struct {
    hostfile_scan_cb_t cb;
    void *arg;
    int depth;         // JSON nesting depth
    bool in_string, escaped;
    bool in_list;      // inside the "reflectors" array
    int list_depth;    // depth of that array
    char key[16];      // the last top-level string, which names the next value
    size_t key_len;
    bool key_active;
    char *obj;         // the reflector object being collected
    size_t obj_len;
    bool obj_active, obj_overflow;
    size_t objects;    // objects handed to the callback
} hostfile_scan_t;

// `buf` holds HOSTFILE_SCAN_OBJ_MAX bytes and outlives the scan.
void hostfile_scan_init(hostfile_scan_t *s, char *buf, hostfile_scan_cb_t cb, void *arg);
void hostfile_scan_feed(hostfile_scan_t *s, const char *data, size_t len);
