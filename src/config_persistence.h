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

typedef enum {
    CONFIG_PERSIST_CLEAN = 0,
    CONFIG_PERSIST_PENDING,
    CONFIG_PERSIST_WRITING,
    CONFIG_PERSIST_FAILED,
} ConfigPersistState;

/**
 * Latest-value-wins EEPROM persistence state machine.
 *
 * All transitions run under Data::cfg_mutex, while the slow EEPROM read/write
 * calls execute outside the lock using io_conf, which is exclusively owned by
 * whichever thread holds reading == true or state == CONFIG_PERSIST_WRITING.
 */
typedef struct {
    ConfigPersistState state;
    bool reading;
    bool backup_writing;
    bool has_queued;
    bool write_during_read;
    RefloatConfig snapshot;
    RefloatConfig io_conf;
} ConfigPersistence;

void config_persistence_init(ConfigPersistence *cp);

bool config_persistence_is_busy(const ConfigPersistence *cp);

bool config_persistence_has_snapshot(const ConfigPersistence *cp);

/**
 * Request persistence for @p cfg.
 *
 * Returns true if the caller may immediately write io_conf to EEPROM outside
 * the lock. Otherwise retains @p cfg as pending (or queues it behind an active
 * write) and returns false.
 */
bool config_persistence_request(ConfigPersistence *cp, const RefloatConfig *cfg, bool can_begin);

/**
 * Claim a pending deferred write for execution outside the lock.
 */
bool config_persistence_begin_deferred(ConfigPersistence *cp, bool can_begin);

/**
 * Complete an active EEPROM write.
 */
void config_persistence_finish(ConfigPersistence *cp, bool stored);

bool config_persistence_begin_read(ConfigPersistence *cp);

void config_persistence_finish_read(ConfigPersistence *cp);

bool config_persistence_begin_backup(ConfigPersistence *cp);

void config_persistence_finish_backup(ConfigPersistence *cp);

/**
 * Discard pending/failed work after an explicit restore from EEPROM, or queue
 * @p cfg behind an in-flight write.
 */
void config_persistence_supersede(ConfigPersistence *cp, const RefloatConfig *cfg);

/**
 * Re-queue a failed write once the board enters another ride so it retries
 * after the next safe park instead of thrashing EEPROM every control tick.
 */
void config_persistence_retry_failed(ConfigPersistence *cp);
