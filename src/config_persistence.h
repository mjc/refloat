// Copyright 2026 Lukas Hrazky
//
// This file is part of the Refloat VESC package.
//
// Refloat VESC package is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by the
// Free Software Foundation, either version 3 of the License, or (at your
// option) any later version.
//
// Refloat VESC package is distributed in the hope that it will be useful, but
// WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
// or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
// more details.
//
// You should have received a copy of the GNU General Public License along with
// this program. If not, see <http://www.gnu.org/licenses/>.

#pragma once

#include "conf/datatypes.h"

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    CONFIG_PERSIST_CLEAN = 0,
    CONFIG_PERSIST_PENDING,
    CONFIG_PERSIST_FAILED,
} ConfigPersistState;

typedef enum {
    CONFIG_IO_IDLE = 0,
    CONFIG_IO_READING,
    CONFIG_IO_WRITING,
} ConfigIoState;

/**
 * Latest-value-wins EEPROM persistence state machine.
 *
 * All transitions run under Data::cfg_mutex, while refloat_thd owns EEPROM
 * writes, aux_thd owns odometer backups, and cmd_cfg_restore owns EEPROM reads.
 */
typedef struct {
    ConfigPersistState state;
    ConfigIoState io_state;
    uint8_t generation;
    RefloatConfig saved_conf;
} ConfigPersistence;

void config_persistence_init(ConfigPersistence *cp, const RefloatConfig *boot_conf);

bool config_persistence_is_busy(const ConfigPersistence *cp);

bool config_persistence_is_write_busy(const ConfigPersistence *cp);

void config_persistence_queue(ConfigPersistence *cp, const RefloatConfig *cfg);

bool config_persistence_begin_write(ConfigPersistence *cp, bool can_begin, uint8_t *gen_out);

void config_persistence_finish_write(ConfigPersistence *cp, uint8_t gen, bool stored);

bool config_persistence_begin_io(ConfigPersistence *cp, ConfigIoState mode, uint8_t *gen_out);

bool config_persistence_finish_read(
    ConfigPersistence *cp, uint8_t gen, bool read_ok, const RefloatConfig *cfg
);

void config_persistence_finish_io(ConfigPersistence *cp);

void config_persistence_retry_failed(ConfigPersistence *cp);
