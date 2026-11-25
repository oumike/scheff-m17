#pragma once

// Fetches the public M17 hostfile (the reflector list) once the station
// network is up, retrying until it succeeds, and merges it into server_list.

#include <stdbool.h>
#include "esp_err.h"

typedef enum {
    M17_HOSTS_WAITING,  // no network yet
    M17_HOSTS_LOADING,
    M17_HOSTS_OK,
    M17_HOSTS_FAILED,   // retried later
} m17_hosts_state_t;

esp_err_t m17_hosts_start(void);
// Asks for a fresh download now (also after a success).
void m17_hosts_refresh(void);
m17_hosts_state_t m17_hosts_state(void);
