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

#include "config_persistence.h"

void config_persistence_init(ConfigPersistence *cp, const RefloatConfig *boot_conf) {
    cp->state = CONFIG_PERSIST_CLEAN;
    cp->io_state = CONFIG_IO_IDLE;
    cp->generation = 0;
    cp->saved_conf = *boot_conf;
}

bool config_persistence_is_busy(const ConfigPersistence *cp) {
    return cp->io_state != CONFIG_IO_IDLE;
}

bool config_persistence_is_write_busy(const ConfigPersistence *cp) {
    return cp->io_state == CONFIG_IO_WRITING;
}

void config_persistence_queue(ConfigPersistence *cp, const RefloatConfig *cfg) {
    cp->saved_conf = *cfg;
    cp->state = CONFIG_PERSIST_PENDING;
    ++cp->generation;
}

bool config_persistence_begin_write(ConfigPersistence *cp, bool can_begin, uint8_t *gen_out) {
    if (!can_begin || cp->io_state != CONFIG_IO_IDLE || cp->state != CONFIG_PERSIST_PENDING) {
        return false;
    }

    cp->io_state = CONFIG_IO_WRITING;
    *gen_out = cp->generation;
    return true;
}

void config_persistence_finish_write(ConfigPersistence *cp, uint8_t gen, bool stored) {
    cp->io_state = CONFIG_IO_IDLE;
    if (cp->generation != gen) {
        cp->state = CONFIG_PERSIST_PENDING;
    } else {
        cp->state = stored ? CONFIG_PERSIST_CLEAN : CONFIG_PERSIST_FAILED;
    }
}

bool config_persistence_begin_io(ConfigPersistence *cp, ConfigIoState mode, uint8_t *gen_out) {
    if (cp->io_state != CONFIG_IO_IDLE) {
        return false;
    }

    cp->io_state = mode;
    if (gen_out) {
        *gen_out = cp->generation;
    }
    return true;
}

bool config_persistence_finish_read(
    ConfigPersistence *cp, uint8_t gen, bool read_ok, const RefloatConfig *cfg
) {
    cp->io_state = CONFIG_IO_IDLE;
    if (read_ok && cp->generation == gen) {
        cp->saved_conf = *cfg;
        cp->state = CONFIG_PERSIST_CLEAN;
        return true;
    }
    return false;
}

void config_persistence_finish_io(ConfigPersistence *cp) {
    cp->io_state = CONFIG_IO_IDLE;
}

void config_persistence_retry_failed(ConfigPersistence *cp) {
    if (cp->state == CONFIG_PERSIST_FAILED) {
        cp->state = CONFIG_PERSIST_PENDING;
    }
}
