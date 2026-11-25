#pragma once

// Known M17 reflectors (mrefd, URF and VEX), kept as XML on the internal FAT
// partition:
//
//   /data/m17-default-reflectors.xml  the last hostfile download, as fetched
//   /data/m17-reflectors.xml          working copy the UI reads and edits
//
// File format:
//   <?xml version="1.0" encoding="UTF-8"?>
//   <m17-reflectors version="1" generated="2026-09-26T18:00:00Z">
//     <reflector call="M17-M17" type="mrefd" port="17000" modules="ABCDE"
//                desc="M17 Project" ip="1.2.3.4" host="ref.m17.link"
//                favorite="true"/>
//   </m17-reflectors>
//
// `host` is the DNS name (or a literal IP) used to connect; `ip` is the
// address the hostfile last listed, used when there is no host. `modules`
// lists the module letters the reflector offers; empty means unknown.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define SERVER_LIST_DEFAULT_PATH "/data/m17-default-reflectors.xml"
#define SERVER_LIST_PATH         "/data/m17-reflectors.xml"

typedef enum {
    SERVER_MREFD,
    SERVER_URFD,
    SERVER_VEX,
    SERVER_OTHER,
} server_type_t;

typedef struct {
    char call[16];     // designator: M17-XXX, URFxxx, VEXxxx
    char desc[48];
    char host[64];
    uint32_t ip;       // network byte order, 0 if unknown
    uint16_t port;
    char modules[27];  // "ABC...", empty if unknown
    server_type_t type;
    bool manual;
    bool favorite;
} server_entry_t;

const char *server_type_name(server_type_t type);
server_type_t server_type_from_name(const char *name);

// Mounts /data and loads the working list, creating it from the default if
// only the default exists. A missing list is not an error: it is filled by
// the first hostfile download.
esp_err_t server_list_init(void);

// Merges a fresh hostfile: listed reflectors are added or updated (keeping
// favorites), unlisted ones are dropped unless manual or favorite. Manual
// entries are never overwritten. Rewrites the default snapshot.
void server_list_on_hostfile(const server_entry_t *hosts, size_t count);

size_t server_list_count(void);

// Bucket key for a designator: M17-, URF, VEX or anything else.
char server_list_bucket(const char *call);

#define SERVER_BUCKET_FAVORITES '*'  // pseudo-bucket: favorites only
#define SERVER_BUCKET_M17       'M'
#define SERVER_BUCKET_URF       'U'
#define SERVER_BUCKET_VEX       'V'
#define SERVER_BUCKET_OTHER     '#'

// Copies up to `max` entries in bucket `bucket` (or all favorites, for
// SERVER_BUCKET_FAVORITES) into `out`, sorted. Returns the number copied.
size_t server_list_get_bucket(char bucket, server_entry_t *out, size_t max);

// Copies up to `max` entries whose designator, description or host contains
// `query` (case-insensitive) into `out`.
size_t server_list_search(const char *query, server_entry_t *out, size_t max);

// Copies the entry with designator `call` (case-insensitive) into `out`.
bool server_list_find(const char *call, server_entry_t *out);

size_t server_list_favorite_count(void);

// Marks or unmarks `call` as a favorite and saves the working list.
esp_err_t server_list_set_favorite(const char *call, bool favorite);

// Saves `entry` to the working list and rewrites m17-reflectors.xml. With
// `orig_call` set, the entry with that designator is replaced (an edit, which
// may rename it); otherwise it is added, replacing any with the same designator.
// The default file is never touched. New entries are marked manual.
esp_err_t server_list_put(const char *orig_call, const server_entry_t *entry);

// Removes the entry with designator `call` from the working list.
esp_err_t server_list_delete(const char *call);

// Replaces the working list with the <reflector> entries in `xml` (a file in the
// format above, or a complete backup) and saves it. Empty legacy lists return
// ESP_ERR_NOT_FOUND; complete backups can intentionally restore an empty list.
// Validation or write failures leave the active list unchanged. The default
// file is never touched.
esp_err_t server_list_import_buffer(const char *xml, size_t *count);
esp_err_t server_list_import_file(const char *path, size_t *count);

// Writes the working list to `path` (e.g. on the SD card).
esp_err_t server_list_export_file(const char *path);

typedef esp_err_t (*server_list_write_cb_t)(void *ctx, const char *data, size_t len);
// Streams <reflector> elements from a consistent RAM snapshot, without holding
// the list lock or a FAT file open during a potentially slow network transfer.
esp_err_t server_list_export_entries(server_list_write_cb_t write, void *ctx);

// Registers a callback run (from the caller's task) whenever the list changes.
void server_list_set_changed_cb(void (*cb)(void));
