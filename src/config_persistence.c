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

#include <string.h>

void config_persistence_init(ConfigPersistence *cp) {
    memset(cp, 0, sizeof(*cp));
    cp->state = CONFIG_PERSIST_CLEAN;
    cp->reading = false;
    cp->backup_writing = false;
    cp->has_queued = false;
    cp->write_during_read = false;
}

bool config_persistence_is_busy(const ConfigPersistence *cp) {
    return cp->reading || cp->backup_writing || cp->state == CONFIG_PERSIST_WRITING;
}

bool config_persistence_has_snapshot(const ConfigPersistence *cp) {
    return cp->state == CONFIG_PERSIST_PENDING || cp->state == CONFIG_PERSIST_FAILED ||
        cp->has_queued;
}

bool config_persistence_request(ConfigPersistence *cp, const RefloatConfig *cfg, bool can_begin) {
    if (cp->reading) {
        cp->write_during_read = true;
    }

    if (cp->state == CONFIG_PERSIST_WRITING) {
        cp->snapshot = *cfg;
        cp->has_queued = true;
        return false;
    }

    if (can_begin && !cp->reading && !cp->backup_writing) {
        cp->io_conf = *cfg;
        cp->state = CONFIG_PERSIST_WRITING;
        cp->has_queued = false;
        return true;
    }

    cp->snapshot = *cfg;
    cp->state = CONFIG_PERSIST_PENDING;
    cp->has_queued = false;
    return false;
}

bool config_persistence_begin_deferred(ConfigPersistence *cp, bool can_begin) {
    if (!can_begin || cp->reading || cp->backup_writing || cp->state != CONFIG_PERSIST_PENDING) {
        return false;
    }

    cp->io_conf = cp->snapshot;
    cp->state = CONFIG_PERSIST_WRITING;
    cp->has_queued = false;
    return true;
}

void config_persistence_finish(ConfigPersistence *cp, bool stored) {
    if (cp->state != CONFIG_PERSIST_WRITING) {
        return;
    }

    if (cp->has_queued) {
        cp->state = CONFIG_PERSIST_PENDING;
        cp->has_queued = false;
    } else if (stored) {
        cp->state = CONFIG_PERSIST_CLEAN;
    } else {
        cp->snapshot = cp->io_conf;
        cp->state = CONFIG_PERSIST_FAILED;
    }
}

bool config_persistence_begin_read(ConfigPersistence *cp) {
    if (config_persistence_is_busy(cp)) {
        return false;
    }

    cp->reading = true;
    cp->write_during_read = false;
    return true;
}

void config_persistence_finish_read(ConfigPersistence *cp) {
    cp->reading = false;
    cp->write_during_read = false;
}

bool config_persistence_begin_backup(ConfigPersistence *cp) {
    if (config_persistence_is_busy(cp)) {
        return false;
    }

    cp->backup_writing = true;
    return true;
}

void config_persistence_finish_backup(ConfigPersistence *cp) {
    cp->backup_writing = false;
}

void config_persistence_supersede(ConfigPersistence *cp, const RefloatConfig *cfg) {
    if (cp->state == CONFIG_PERSIST_WRITING) {
        cp->snapshot = *cfg;
        cp->has_queued = true;
    } else {
        cp->state = CONFIG_PERSIST_CLEAN;
        cp->has_queued = false;
    }
}

void config_persistence_retry_failed(ConfigPersistence *cp) {
    if (cp->state == CONFIG_PERSIST_FAILED) {
        cp->state = CONFIG_PERSIST_PENDING;
    }
}
