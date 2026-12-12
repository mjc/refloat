// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdlib.h>
#include <vesc_c_if.h>

// Keep the firmware tick type separate from libc's time_t.
#define time_t refloat_time_t

extern vesc_c_if host_if;
extern lib_info host_info;
#undef VESC_IF
#undef ARG
#undef PROG_ADDR
#define VESC_IF (&host_if)
#define ARG host_info.arg
#define PROG_ADDR 0
