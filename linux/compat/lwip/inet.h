#pragma once

#include <arpa/inet.h>
#include <netinet/in.h>

#include <stddef.h>

// lwIP's reentrant inet_ntoa.
static inline char *inet_ntoa_r(struct in_addr addr, char *buf, int buflen)
{
    return inet_ntop(AF_INET, &addr, buf, (socklen_t)buflen) ? buf : NULL;
}
