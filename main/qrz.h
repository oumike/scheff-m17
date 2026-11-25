#pragma once

// QRZ.com: callsign lookups through the XML Data API (QRZ username and
// password; full details need an XML Data subscription) and logging QSOs to
// the QRZ Logbook through its API key. Both run on one background task, so
// nothing here blocks the caller.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include "esp_err.h"

typedef enum {
    QRZ_OFF,        // no username set
    QRZ_WAITING,    // for Wi-Fi
    QRZ_LOGGING_IN,
    QRZ_READY,
    QRZ_FAILED,     // see qrz_error()
} qrz_state_t;

typedef struct {
    char call[12];
    char name[40];      // "Fred Lloyd"
    char location[48];  // "Phoenix, AZ" or "Berlin, Germany"
} qrz_info_t;

typedef struct {
    char call[12];          // the station worked (any suffix is dropped)
    char name[40];          // optional
    time_t start;           // UTC
    char reflector[16];
    char module;
} qrz_qso_t;

// Called on the QRZ task when an upload finishes. `msg` is for the screen.
typedef void (*qrz_log_cb_t)(bool ok, const char *msg);

esp_err_t qrz_start(void);
// Call after the QRZ settings change: logs in again with the new ones.
void qrz_settings_changed(void);

qrz_state_t qrz_state(void);
// The last login error ("" if none).
void qrz_error(char *out, size_t size);

// The cached details for `call`. If they aren't known yet, queues a lookup
// and returns false; ask again later. Always false while lookups are off.
bool qrz_lookup(const char *call, qrz_info_t *out);

bool qrz_logbook_enabled(void);
// Queues an upload of `qso` to the QRZ Logbook. ESP_ERR_INVALID_STATE if no
// API key is set, ESP_ERR_NO_MEM if uploads are backed up.
esp_err_t qrz_log_qso(const qrz_qso_t *qso, qrz_log_cb_t cb);

// The callsign without an M17 suffix: "N0CALL-7" and "N0CALL D" -> "N0CALL".
void qrz_base_call(const char *in, char *out, size_t size);
