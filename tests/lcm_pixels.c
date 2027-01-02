#include "lcm.h"

#include <assert.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    TELEMETRY_LENGTH = 14
};

static float now;
static uint8_t reply[100];
static unsigned int reply_len;
static unsigned int paints;
static lib_mutex active_mutex;

static float time_now(void) {
    return now;
}
static float zero(void) {
    return 0.0f;
}
static float supply_current(void) {
    return -3.0f;
}
static float supply_voltage(void) {
    return 52.4f;
}
static float battery_level(float *wh_left) {
    assert(!wh_left);
    return 0.45f;
}
static mc_fault_code no_fault(void) {
    return FAULT_CODE_NONE;
}

static void capture_reply(unsigned char *bytes, unsigned int len) {
    assert(len <= sizeof(reply));
    memcpy(reply, bytes, len);
    reply_len = len;
}

static lib_mutex mutex_create(void) {
    pthread_mutex_t *mutex = malloc(sizeof(*mutex));
    assert(mutex && pthread_mutex_init(mutex, NULL) == 0);
    assert(active_mutex == NULL);
    active_mutex = mutex;
    return mutex;
}

static void mutex_lock(lib_mutex mutex) {
    assert(pthread_mutex_lock(mutex) == 0);
}
static void mutex_unlock(lib_mutex mutex) {
    assert(pthread_mutex_unlock(mutex) == 0);
}
static void mutex_free(void *mutex) {
    if (mutex == active_mutex) {
        assert(pthread_mutex_destroy(mutex) == 0);
        active_mutex = NULL;
    }
    free(mutex);
}

vesc_c_if mock_vesc_if = {
    .system_time = time_now,
    .mc_get_rpm = zero,
    .mc_get_distance = zero,
    .mc_get_battery_level = battery_level,
    .mc_get_tot_current_in = supply_current,
    .mc_get_input_voltage_filtered = supply_voltage,
    .mc_get_fault = no_fault,
    .imu_get_pitch = zero,
    .send_app_data = capture_reply,
    .mutex_create = mutex_create,
    .mutex_lock = mutex_lock,
    .mutex_unlock = mutex_unlock,
    .malloc = malloc,
    .free = mutex_free,
};

void fatal_error_terminate(void) {
    abort();
}

void led_driver_init(LedDriver *driver) {
    driver->bitbuffer = NULL;
}
bool led_driver_setup(
    LedDriver *driver, LedPin pin, LedPinConfig pin_config, const LedStrip **strips
) {
    (void) pin;
    (void) pin_config;
    assert(strips[0] && strips[0]->length == 4 && strips[1] == NULL);
    driver->strips[0] = strips[0];
    return true;
}
void led_driver_paint(LedDriver *driver) {
    assert(driver->strips[0]);
    ++paints;
}
void led_driver_destroy(LedDriver *driver) {
    (void) driver;
}

static uint8_t rgb1_name[] = "FWLCM_0_1_0+RGB1";

static void advertise(LcmData *lcm) {
    lcm_poll_request(lcm, rgb1_name, sizeof(rgb1_name));
    assert(lcm_pixels_requested(lcm));
}

static void render(LcmData *lcm, Leds *leds, const State *state, const MotorData *motor) {
    uint32_t pixels[LCM_PIXEL_COUNT] = {0};
    now += 1.0f / LEDS_REFRESH_RATE;
    bool stream = lcm_pixels_requested(lcm);
    bool rendered = leds_update(leds, state, motor, FS_NONE, stream ? pixels : NULL);
    if (stream) {
        lcm_publish_pixels(lcm, rendered ? pixels : NULL);
    }
}

static void poll(LcmData *lcm, const State *state, const MotorData *motor) {
    lcm_poll_request(lcm, NULL, 0);
    lcm_poll_response(lcm, state, FS_NONE, motor, -12.0f);
}

static void expect_frame(unsigned char sequence, const uint8_t colors[30]) {
    assert(reply_len == TELEMETRY_LENGTH + 35);
    assert(memcmp(reply + TELEMETRY_LENGTH, "RGB\x01", 4) == 0);
    assert(reply[TELEMETRY_LENGTH + 4] == sequence);
    assert(memcmp(reply + TELEMETRY_LENGTH + 5, colors, 30) == 0);
}

static void test_render_and_poll(void) {
    CfgHwLeds hw = {.mode = LED_MODE_EXTERNAL_STATUS_RGB};
    CfgLeds cfg = {
        .on = true,
        .lights_off_when_lifted = true,
        .status.brightness_headlights_off = 0.25f,
        .front.brightness = 0.50f,
    };
    Leds leds;
    leds_init(&leds);
    leds_setup(&leds, &hw, &cfg);
    assert(!leds.led_data);
    assert(paints == 0);
    LcmData lcm;
    lcm_init(&lcm, &hw);
    lcm_configure(&lcm, &leds);

    State state;
    state_init(&state);
    state.state = STATE_READY;
    MotorData motor = {.erpm = -312.0f};
    // ID, command, state, fault, pitch, signed ERPM, current, voltage, brightnesses.
    const uint8_t telemetry[] = {101, 24, 11, 0, 12, 0xfe, 0xc8, 0xff, 0xfd, 2, 12, 50, 50, 25};
    static const uint8_t battery_bar[30] = {
        144, 144, 144, 144, 144, 144, 144, 144, 144, 144, 144, 144, 50, 50, 50
    };

    render(&lcm, &leds, &state, &motor);
    poll(&lcm, &state, &motor);
    assert(reply_len == sizeof(telemetry));
    assert(memcmp(telemetry, reply, sizeof(telemetry)) == 0);

    advertise(&lcm);
    poll(&lcm, &state, &motor);
    assert(reply_len == sizeof(telemetry));  // Capability alone does not publish a frame.
    render(&lcm, &leds, &state, &motor);
    poll(&lcm, &state, &motor);
    expect_frame(1, battery_bar);
    assert(memcmp(telemetry, reply, sizeof(telemetry)) == 0);
    poll(&lcm, &state, &motor);
    expect_frame(1, battery_bar);
    advertise(&lcm);  // Repeated identity does not discard a live frame.
    poll(&lcm, &state, &motor);
    expect_frame(1, battery_bar);

    for (unsigned int sequence = 2; sequence <= 256; ++sequence) {
        render(&lcm, &leds, &state, &motor);
        poll(&lcm, &state, &motor);
        expect_frame((uint8_t) sequence, battery_bar);
    }

    uint8_t one_shot[3 + MAX_LCM_PAYLOAD_LENGTH + 2] = {50, 50, 25};
    for (size_t i = 3; i < sizeof(one_shot); ++i) {
        one_shot[i] = (uint8_t) i;
    }
    lcm_light_ctrl_request(&lcm, one_shot, sizeof(one_shot));
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH + MAX_LCM_PAYLOAD_LENGTH);
    assert(memcmp(reply + TELEMETRY_LENGTH, one_shot + 3, MAX_LCM_PAYLOAD_LENGTH) == 0);
    poll(&lcm, &state, &motor);
    expect_frame(0, battery_bar);

    leds_set_enabled(&leds, false);
    lcm_configure(&lcm, &leds);
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);
    assert(reply[11] == 0 && reply[12] == 0 && reply[13] == 0);
    render(&lcm, &leds, &state, &motor);
    leds_set_enabled(&leds, true);
    lcm_configure(&lcm, &leds);
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);
    render(&lcm, &leds, &state, &motor);
    poll(&lcm, &state, &motor);
    expect_frame(1, battery_bar);

    state.state = STATE_DISABLED;
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);
    render(&lcm, &leds, &state, &motor);
    state.state = STATE_READY;
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);
    render(&lcm, &leds, &state, &motor);
    lcm_publish_pixels(&lcm, NULL);  // Auxiliary thread exit.
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);

    uint8_t legacy[] = "FWLCM_0_1_0";
    lcm_poll_request(&lcm, legacy, sizeof(legacy));
    assert(!lcm_pixels_requested(&lcm));
    lcm_light_ctrl_request(&lcm, one_shot, 5);
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH + 2);
    assert(memcmp(reply + TELEMETRY_LENGTH, one_shot + 3, 2) == 0);
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);
    lcm_destroy(&lcm);
    assert(paints == 0);
}

static void test_identity_and_wire_vector(void) {
    CfgHwLeds hw = {.mode = LED_MODE_EXTERNAL_STATUS_RGB};
    LcmData lcm;
    lcm_init(&lcm, &hw);
    lcm.status_brightness = 100;
    State state = {.state = STATE_READY};
    MotorData motor = {0};

    lcm_poll_request(&lcm, rgb1_name, sizeof(rgb1_name) - 1);
    assert(!lcm_pixels_requested(&lcm));
    uint8_t other[64] = "FWLCM_0_1_0+RGB1";
    lcm_poll_request(&lcm, other, sizeof(other));
    assert(!lcm_pixels_requested(&lcm));
    advertise(&lcm);

    // Receiver contract vector: red at the first pixel and blue at the tenth.
    uint32_t vector[10] = {0xff0000, [9] = 0x0000ff};
    const uint8_t expected_vector[30] = {0xff, [29] = 0xff};
    for (int i = 0; i < 42; ++i) {
        lcm_publish_pixels(&lcm, vector);
    }
    poll(&lcm, &state, &motor);
    expect_frame(42, expected_vector);

    // Exercise all ten positions with distinct, non-symmetric channel values.
    for (size_t i = 0; i < 10; ++i) {
        vector[i] = ((255u - i) << 16) | (i << 8) | (120u + i);
    }
    lcm_publish_pixels(&lcm, vector);
    poll(&lcm, &state, &motor);
    const uint8_t colors[30] = {255, 0, 120, 254, 1, 121, 253, 2, 122, 252, 3, 123, 251, 4, 124,
                                250, 5, 125, 249, 6, 126, 248, 7, 127, 247, 8, 128, 246, 9, 129};
    expect_frame(43, colors);

    uint8_t unsupported_version[] = "FWLCM_0_1_0+RGB2";
    lcm_poll_request(&lcm, unsupported_version, sizeof(unsupported_version));
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);
    advertise(&lcm);
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);  // A new receiver cannot read the old frame.
    lcm_destroy(&lcm);

    hw.mode = LED_MODE_EXTERNAL;
    lcm_init(&lcm, &hw);
    lcm.status_brightness = 100;
    lcm_poll_request(&lcm, rgb1_name, sizeof(rgb1_name));
    assert(lcm.enabled);
    assert(strcmp(lcm.name, "FWLCM_0_1_0+RGB1") == 0);
    assert(!lcm_pixels_requested(&lcm));
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);
    lcm_destroy(&lcm);

    hw.mode = LED_MODE_INTERNAL;
    lcm_init(&lcm, &hw);
    lcm_poll_request(&lcm, rgb1_name, sizeof(rgb1_name));
    assert(!lcm_pixels_requested(&lcm));
    poll(&lcm, &state, &motor);
    assert(reply_len == 2 && reply[0] == 101 && reply[1] == 24);
    lcm_destroy(&lcm);

    assert(!led_mode_has_internal(LED_MODE_OFF) && !led_mode_has_external(LED_MODE_OFF) &&
           !led_mode_streams_lcm_rgb(LED_MODE_OFF));
    assert(led_mode_has_internal(LED_MODE_INTERNAL) && !led_mode_has_external(LED_MODE_INTERNAL) &&
           !led_mode_streams_lcm_rgb(LED_MODE_INTERNAL));
    assert(!led_mode_has_internal(LED_MODE_EXTERNAL) && led_mode_has_external(LED_MODE_EXTERNAL) &&
           !led_mode_streams_lcm_rgb(LED_MODE_EXTERNAL));
    assert(led_mode_has_internal(LED_MODE_BOTH) && led_mode_has_external(LED_MODE_BOTH) &&
           !led_mode_streams_lcm_rgb(LED_MODE_BOTH));
    assert(!led_mode_has_internal(LED_MODE_EXTERNAL_STATUS_RGB) &&
           led_mode_has_external(LED_MODE_EXTERNAL_STATUS_RGB) &&
           led_mode_streams_lcm_rgb(LED_MODE_EXTERNAL_STATUS_RGB));
}

static void test_local_and_lcm_strips(void) {
    CfgHwLeds hw = {
        .mode = LED_MODE_BOTH,
        .status = {.count = 4, .order = 1, .reverse = true, .color_order = LED_COLOR_GRBW},
    };
    CfgLeds cfg = {
        .on = true,
        .status = {.brightness_headlights_off = 0.25f, .idle_timeout = 1.0f},
        .status_idle = {.mode = LED_ANIM_SOLID, .color1 = COLOR_WHITE_SINGLE, .brightness = 0.25f},
    };
    Leds leds;
    leds_init(&leds);
    leds_setup(&leds, &hw, &cfg);
    LcmData lcm;
    lcm_init(&lcm, &hw);
    lcm_configure(&lcm, &leds);
    lcm_poll_request(&lcm, rgb1_name, sizeof(rgb1_name));
    assert(lcm.enabled);
    assert(!lcm_pixels_requested(&lcm));

    State state;
    state_init(&state);
    state.state = STATE_READY;
    MotorData motor = {0};
    for (int i = 0; i < 11; ++i) {
        render(&lcm, &leds, &state, &motor);
    }
    assert(paints == 11);
    assert(leds.status_strip.data[3] == 0x00242424);  // 144 at 25%, at the reversed end.
    assert(leds.status_strip.data[0] == 0);
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);

    now += 1.0f;
    for (int i = 0; i < 11; ++i) {
        render(&lcm, &leds, &state, &motor);
    }
    assert(leds.status_strip.data[0] == 0x40000000);  // Local strip uses its white channel.
    poll(&lcm, &state, &motor);
    assert(reply_len == TELEMETRY_LENGTH);

    leds_destroy(&leds);
    lcm_destroy(&lcm);

    // External (Status RGB) renders idle white as full RGB without local paints.
    paints = 0;
    now = 10.0f;
    hw.mode = LED_MODE_EXTERNAL_STATUS_RGB;
    leds_init(&leds);
    leds_setup(&leds, &hw, &cfg);
    assert(!leds.led_data);
    lcm_init(&lcm, &hw);
    lcm_configure(&lcm, &leds);
    advertise(&lcm);
    for (int i = 0; i < 11; ++i) {
        render(&lcm, &leds, &state, &motor);
    }
    assert(paints == 0);
    poll(&lcm, &state, &motor);
    assert(reply[TELEMETRY_LENGTH + 5] == 144);
    assert(reply[TELEMETRY_LENGTH + 34] == 0);

    now += 1.0f;
    for (int i = 0; i < 11; ++i) {
        render(&lcm, &leds, &state, &motor);
    }
    poll(&lcm, &state, &motor);
    uint8_t rgb_white[30];
    memset(rgb_white, 255, sizeof(rgb_white));
    expect_frame(22, rgb_white);

    leds_destroy(&leds);
    lcm_destroy(&lcm);
}

int main(void) {
    test_render_and_poll();
    test_identity_and_wire_vector();
    test_local_and_lcm_strips();
    puts("LCM pixel tests passed");
}
