// Copyright 2024 Lukas Hrazky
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

#include "lcm.h"

#include "vesc_c_if.h"

#include "conf/buffer.h"
#include "lib/utils.h"

#include <math.h>
#include <string.h>

void lcm_init(LcmData *lcm, CfgHwLeds *hw_cfg) {
    lcm->enabled = led_mode_has_external(hw_cfg->mode);
    lcm->brightness = 0;
    lcm->brightness_idle = 0;
    lcm->status_brightness = 0;
    lcm->name[0] = '\0';
    lcm->payload_size = 0;
    lcm->lights_off_when_lifted = true;

    lcm->pixels_supported = false;
    lcm->pixels_valid = false;
    memcpy(lcm->pixels_relay, "RGB\x01\x00", 5);
    lcm->pixels_mutex = NULL;
    if (led_mode_streams_lcm_rgb(hw_cfg->mode) && VESC_IF->mutex_create && VESC_IF->mutex_lock &&
        VESC_IF->mutex_unlock) {
        lcm->pixels_mutex = VESC_IF->mutex_create();
    }
}

void lcm_destroy(LcmData *lcm) {
    if (lcm->pixels_mutex) {
        VESC_IF->free(lcm->pixels_mutex);
        lcm->pixels_mutex = NULL;
    }
}

bool lcm_pixels_requested(const LcmData *lcm) {
    if (!lcm->pixels_mutex) {
        return false;
    }
    VESC_IF->mutex_lock(lcm->pixels_mutex);
    bool requested = lcm->pixels_supported;
    VESC_IF->mutex_unlock(lcm->pixels_mutex);
    return requested;
}

void lcm_publish_pixels(LcmData *lcm, const uint32_t pixels[LCM_PIXEL_COUNT]) {
    if (!lcm->pixels_mutex) {
        return;
    }
    VESC_IF->mutex_lock(lcm->pixels_mutex);
    lcm->pixels_valid = pixels && lcm->pixels_supported;
    if (lcm->pixels_valid) {
        ++lcm->pixels_relay[4];
        for (size_t i = 0; i < LCM_PIXEL_COUNT; ++i) {
            uint32_t color = pixels[i];
            lcm->pixels_relay[5 + 3 * i] = color >> 16;
            lcm->pixels_relay[6 + 3 * i] = color >> 8;
            lcm->pixels_relay[7 + 3 * i] = color;
        }
    }
    VESC_IF->mutex_unlock(lcm->pixels_mutex);
}

void lcm_configure(LcmData *lcm, const Leds *leds) {
    if (!lcm->enabled) {
        return;
    }

    const CfgLeds *cfg = leds->cfg;
    const LedsRuntimeStatus *status = leds_get_runtime_status(leds);

    if (!status->enabled) {
        lcm->brightness = 0.0f;
        lcm->brightness_idle = 0.0f;
        lcm->status_brightness = 0.0f;
    } else {
        if (status->headlights_enabled) {
            lcm->brightness = cfg->headlights.brightness * 100;
            lcm->status_brightness = cfg->status.brightness_headlights_on * 100;
        } else {
            lcm->brightness = cfg->front.brightness * 100;
            lcm->status_brightness = cfg->status.brightness_headlights_off * 100;
        }
        lcm->brightness_idle = cfg->front.brightness * 100;
    }
    lcm->lights_off_when_lifted = cfg->lights_off_when_lifted;
}

void lcm_poll_request(LcmData *lcm, uint8_t *buffer, size_t len) {
    if (!lcm->enabled) {
        return;
    }

    // Optionally pass in LCM name and version in a single string
    if (len > 0) {
        size_t name_len = min(len, sizeof(lcm->name) - 1);
        for (size_t i = 0; i < name_len; ++i) {
            lcm->name[i] = buffer[i];
        }
        lcm->name[name_len] = '\0';

        static const char rgb1_name[] = "FWLCM_0_1_0+RGB1";
        if (lcm->pixels_mutex) {
            bool supported =
                len == sizeof(rgb1_name) && memcmp(buffer, rgb1_name, sizeof(rgb1_name)) == 0;
            VESC_IF->mutex_lock(lcm->pixels_mutex);
            if (!supported) {
                lcm->pixels_valid = false;
            }
            lcm->pixels_supported = supported;
            VESC_IF->mutex_unlock(lcm->pixels_mutex);
        }
    }
}

void lcm_poll_response(
    LcmData *lcm,
    const State *state,
    FootpadSensorState fs_state,
    const MotorData *motor,
    const float pitch
) {
    static const int bufsize = 20 + MAX_LCM_PAYLOAD_LENGTH;
    uint8_t buffer[bufsize];
    int32_t ind = 0;

    buffer[ind++] = 101;  // Package ID
    buffer[ind++] = COMMAND_LCM_POLL;

    if (lcm->enabled) {
        uint8_t send_state = state_compat(state) & 0xF;
        send_state += fs_state << 4;
        if (state->mode == MODE_HANDTEST) {
            send_state |= 0x80;
        }

        buffer[ind++] = send_state;
        buffer[ind++] = VESC_IF->mc_get_fault();

        if (state->state == STATE_RUNNING) {
            buffer[ind++] = fminf(100, fabsf(motor->duty_cycle.value * 100));
        } else {
            // pitch is a value between -180 and +180, so abs(pitch) fits into uint8
            buffer[ind++] = lcm->lights_off_when_lifted ? fabsf(pitch) : 0;
        }

        buffer_append_float16(buffer, motor->erpm, 1e0, &ind);
        buffer_append_float16(buffer, VESC_IF->mc_get_tot_current_in(), 1e0, &ind);
        buffer_append_float16(buffer, VESC_IF->mc_get_input_voltage_filtered(), 1e1, &ind);

        // LCM control info
        buffer[ind++] = lcm->brightness;
        buffer[ind++] = lcm->brightness_idle;
        buffer[ind++] = lcm->status_brightness;

        // One-shot messages take the entire relay field ahead of a pixel frame.
        if (lcm->payload_size) {
            memcpy(buffer + ind, lcm->payload, lcm->payload_size);
            ind += lcm->payload_size;
            lcm->payload_size = 0;
        } else if (
            lcm->pixels_mutex && lcm->status_brightness > 0 && state->state != STATE_STARTUP &&
            state->state != STATE_DISABLED
        ) {
            _Static_assert(
                LCM_PIXEL_RELAY_LENGTH <= MAX_LCM_PAYLOAD_LENGTH, "Pixel relay too long"
            );
            VESC_IF->mutex_lock(lcm->pixels_mutex);
            if (lcm->pixels_valid) {
                memcpy(buffer + ind, lcm->pixels_relay, LCM_PIXEL_RELAY_LENGTH);
                ind += LCM_PIXEL_RELAY_LENGTH;
            }
            VESC_IF->mutex_unlock(lcm->pixels_mutex);
        }
    }

    SEND_APP_DATA(buffer, bufsize, ind);
}

void lcm_light_info_response(const LcmData *lcm) {
    static const int bufsize = 15;
    uint8_t buffer[bufsize];
    int32_t ind = 0;

    buffer[ind++] = 101;  // Package ID
    buffer[ind++] = COMMAND_LCM_LIGHT_INFO;

    // Lights control for Refloat is not compatible with this interface; Send 3
    // for LCM (3 is he identifier for external led module in Float), otherwise 0.
    buffer[ind++] = lcm->enabled ? 3 : 0;

    if (lcm->enabled) {
        buffer[ind++] = lcm->brightness;
        buffer[ind++] = lcm->brightness_idle;
        buffer[ind++] = lcm->status_brightness;

        // Don't send Float-specific configuration.
        buffer[ind++] = 0;  // led_mode
        buffer[ind++] = 0;  // mode_idle
        buffer[ind++] = 0;  // status_mode
        buffer[ind++] = 0;  // status_count
        buffer[ind++] = 0;  // forward_count
        buffer[ind++] = 0;  // rear_count
    }

    SEND_APP_DATA(buffer, bufsize, ind);
}

void lcm_device_info_response(const LcmData *lcm) {
    static const int bufsize = MAX_LCM_NAME_LENGTH + 2;
    uint8_t buffer[bufsize];
    int32_t ind = 0;

    buffer[ind++] = 101;  // Package ID
    buffer[ind++] = COMMAND_LCM_DEVICE_INFO;

    if (lcm->enabled) {
        // Write LCM firmware name into the buffer
        for (int i = 0; i < MAX_LCM_NAME_LENGTH; i++) {
            buffer[ind++] = lcm->name[i];
            if (lcm->name[i] == '\0') {
                break;
            }
        }
    }

    SEND_APP_DATA(buffer, bufsize, ind);
}

void lcm_get_battery_response(const LcmData *lcm) {
    static const int bufsize = 10;
    uint8_t buffer[bufsize];
    int32_t ind = 0;

    buffer[ind++] = 101;  // Package ID
    buffer[ind++] = COMMAND_LCM_GET_BATTERY;

    if (lcm->enabled) {
        buffer_append_float32_auto(buffer, VESC_IF->mc_get_battery_level(NULL), &ind);
    }

    SEND_APP_DATA(buffer, bufsize, ind);
}

void lcm_light_ctrl_request(LcmData *lcm, unsigned char *cfg, int len) {
    if (!lcm->enabled || len < 3) {
        return;
    }

    lcm->payload_size = 0;
    int32_t idx = 0;

    lcm->brightness = min(cfg[idx++], 100u);
    lcm->brightness_idle = min(cfg[idx++], 100u);
    lcm->status_brightness = min(cfg[idx++], 100u);

    if (len > 3) {
        lcm->payload_size = min(len - idx, MAX_LCM_PAYLOAD_LENGTH);
        for (int i = 0; i < lcm->payload_size; i++) {
            lcm->payload[i] = cfg[idx + i];
        }
    }
}
