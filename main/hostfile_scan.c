#include "hostfile_scan.h"

#include <string.h>

void hostfile_scan_init(hostfile_scan_t *s, char *buf, hostfile_scan_cb_t cb, void *arg)
{
    memset(s, 0, sizeof(*s));
    s->obj = buf;
    s->cb = cb;
    s->arg = arg;
}

static void obj_put(hostfile_scan_t *s, char c)
{
    if (!s->obj_active) return;
    if (s->obj_len < HOSTFILE_SCAN_OBJ_MAX - 1) {
        s->obj[s->obj_len++] = c;
    } else {
        s->obj_overflow = true;
    }
}

void hostfile_scan_feed(hostfile_scan_t *s, const char *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        char c = data[i];
        obj_put(s, c);
        if (s->in_string) {
            if (s->escaped) {
                s->escaped = false;
            } else if (c == '\\') {
                s->escaped = true;
            } else if (c == '"') {
                s->in_string = false;
                s->key_active = false;
            } else if (s->key_active && s->key_len < sizeof(s->key) - 1) {
                s->key[s->key_len++] = c;
            }
            continue;
        }
        switch (c) {
        case '"':
            s->in_string = true;
            // Strings directly inside the root object are its keys (or
            // values, which no array follows).
            if (s->depth == 1) {
                s->key_active = true;
                s->key_len = 0;
            }
            break;
        case '{':
            if (s->in_list && s->depth == s->list_depth) {
                s->obj_active = true;
                s->obj_overflow = false;
                s->obj_len = 0;
                obj_put(s, c);
            }
            s->depth++;
            break;
        case '[':
            if (s->depth == 1 && !s->in_list) {
                s->key[s->key_len] = 0;
                if (!strcmp(s->key, "reflectors")) {
                    s->in_list = true;
                    s->list_depth = s->depth + 1;
                }
            }
            s->depth++;
            break;
        case '}':
        case ']':
            if (s->depth > 0) s->depth--;
            if (c == ']' && s->in_list && s->depth == s->list_depth - 1) s->in_list = false;
            if (c == '}' && s->obj_active && s->depth == s->list_depth) {
                s->obj_active = false;
                if (!s->obj_overflow) {
                    s->obj[s->obj_len] = 0;
                    s->objects++;
                    s->cb(s->obj, s->obj_len, s->arg);
                }
            }
            break;
        default:
            break;
        }
    }
}
