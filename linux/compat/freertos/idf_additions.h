#pragma once

#include "task.h"

// Memory capabilities mean nothing on Linux.
#define xTaskCreateWithCaps(fn, name, stack, arg, prio, out, caps) xTaskCreate(fn, name, stack, arg, prio, out)
