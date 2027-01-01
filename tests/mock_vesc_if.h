#pragma once

#include "vesc_c_if.h"

extern vesc_c_if mock_vesc_if;

#undef VESC_IF
#define VESC_IF (&mock_vesc_if)
