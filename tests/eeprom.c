// SPDX-License-Identifier: GPL-3.0-or-later
#include "conf/confparser.h"
#include "data.h"
#include "data_recorder.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

// Provide an external definition when instrumentation prevents C99 inlining.
extern inline void timer_refresh(const Time *t, time_t *timer);

bool init(lib_info *info);
lib_info host_info;
static Data *live;
static int (*get_config)(uint8_t *, bool);
static bool (*set_config)(uint8_t *);
static void (*command)(unsigned char *, unsigned int);

static void register_config(
    int (*get)(uint8_t *, bool), bool (*set)(uint8_t *), int (*xml)(uint8_t **)
) {
    get_config = get;
    set_config = set;
    assert(xml);
}

static bool register_command(void (*handler)(unsigned char *, unsigned int)) {
    command = handler;
    return true;
}

static void clear_config(void) {
    get_config = NULL;
    set_config = NULL;
}

// Run one real control tick on demand, with both footpad sensors engaged.
static void (*main_thread)(void *);
static int ticks_left;
static bool should_terminate(void) {
    return ticks_left-- == 0;
}
static void sleep_us(uint32_t us) {
    (void) us;
}
static uint32_t timer_now(void) {
    return 0;
}
static float elapsed(uint32_t start) {
    (void) start;
    return 0.002f;
}
static float footpad(VESC_PIN pin) {
    (void) pin;
    return 3.3f;
}
static float zero(void) {
    return 0;
}
static mc_fault_code no_fault(void) {
    return FAULT_CODE_NONE;
}
static void tick(void) {
    ticks_left = 1;
    main_thread(live);
}

static lib_thread spawn(void (*fn)(void *), size_t stack, const char *name, void *arg) {
    (void) stack;
    if (!strcmp(name, "Refloat Main")) {
        main_thread = fn;
    }
    return arg;
}

static void terminate(lib_thread thread) {
    (void) thread;
}
static void imu_callback(void (*fn)(float *, float *, float *, float)) {
    (void) fn;
}
static bool extension(char *name, extension_fptr fn) {
    (void) name;
    (void) fn;
    return true;
}
static bool mode(VESC_PIN pin, VESC_PIN_MODE m) {
    (void) pin;
    (void) m;
    return true;
}
static bool pin_write(VESC_PIN pin, int state) {
    (void) pin;
    (void) state;
    return true;
}
static void quaternion(float *q) {
    q[0] = 1;
    q[1] = q[2] = q[3] = 0;
}
static float now(void) {
    return 5;
}
static float cfg_float(CFG_PARAM p) {
    (void) p;
    return 0;
}
static int cfg_int(CFG_PARAM p) {
    return p == CFG_PARAM_IMU_sample_rate ? 832 : 0;
}
static uint64_t odometer(void) {
    return 0;
}
static bool quiet(void) {
    return true;
}

// The LED driver uses STM32 peripherals. The recorder reads a fixed firmware address.
void led_driver_init(LedDriver *d) {
    (void) d;
}
void led_driver_destroy(LedDriver *d) {
    (void) d;
}
void led_driver_paint(LedDriver *d) {
    (void) d;
}
bool led_driver_setup(LedDriver *d, LedPin pin, LedPinConfig cfg, const LedStrip **strips) {
    (void) d;
    (void) pin;
    (void) cfg;
    (void) strips;
    return true;
}
void data_recorder_init(DataRecord *r, uint16_t rate) {
    (void) r;
    (void) rate;
}
void data_recorder_set_sample_rate(DataRecord *r, uint16_t rate) {
    (void) r;
    (void) rate;
}
bool data_recorder_has_capability(const DataRecord *r) {
    (void) r;
    return false;
}
void data_recorder_trigger(DataRecord *r, bool engage) {
    (void) r;
    (void) engage;
}
void data_recorder_sample(DataRecord *r, const Data *d, time_t t) {
    (void) r;
    (void) d;
    (void) t;
}
void data_recorder_request(DataRecord *r, uint8_t *buf, size_t n) {
    (void) r;
    (void) buf;
    (void) n;
}

enum {
    WORDS = (SERIALIZED_CONFIG_LENGTH + 3) / 4
};
typedef struct {
    uint32_t words[WORDS];
    bool present[WORDS];
} Image;
static Image flash;

enum {
    SAVE = 4,
    RESTORE = 5,
    LOCK = 12,
    TUNE_DEFAULTS = 3
};
typedef enum {
    PASS,
    FAIL_BEFORE,
    FAIL_AFTER,
    TEAR_LOW,
    TEAR_HIGH,
    DISCARD
} Fault;
static struct {
    int reads, writes, checks;
    int fail_read, fail_check, fail_write, fail_alloc;
    int addresses[WORDS + 1];
    Fault fault;
    bool reenter;
} io;

static void send_command(uint8_t id, uint8_t arg) {
    uint8_t packet[] = {101, id, arg};
    command(packet, id == LOCK ? 3 : 2);
}

static void *allocate(size_t bytes) {
    if (io.fail_alloc && --io.fail_alloc == 0) {
        return NULL;
    }
    return malloc(bytes);
}

static bool read_word(eeprom_var *v, int addr) {
    assert(addr >= 0 && addr < WORDS);
    if (++io.reads == io.fail_read || (io.writes && ++io.checks == io.fail_check)) {
        return false;
    }
    v->as_u32 = flash.words[addr];
    return flash.present[addr];
}

static bool store_word(eeprom_var *v, int addr) {
    assert(addr >= 0 && addr < WORDS);
    assert(io.writes < WORDS + 1);
    io.addresses[io.writes++] = addr;
    if (io.reenter) {
        io.reenter = false;
        tick();
        assert(live->state.state == STATE_READY);
        assert(live->startup_pitch_tolerance == live->float_conf.startup_pitch_tolerance);
        uint8_t buffer[SERIALIZED_CONFIG_LENGTH];
        assert(get_config(buffer, true) == SERIALIZED_CONFIG_LENGTH);
        assert(!set_config(buffer));
        send_command(SAVE, 0);
        send_command(LOCK, 1);
        send_command(RESTORE, 0);
        send_command(TUNE_DEFAULTS, 0);
        assert(io.writes == 1);
    }
    Fault fault = io.writes == io.fail_write ? io.fault : PASS;
    if (fault == FAIL_BEFORE || fault == DISCARD) {
        return fault == DISCARD;
    }

    uint32_t mask = UINT32_MAX;
    if (fault == TEAR_LOW) {
        mask = 0xffff;
    } else if (fault == TEAR_HIGH) {
        mask = 0xffff0000;
    }
    flash.words[addr] = (flash.words[addr] & ~mask) | (v->as_u32 & mask);
    flash.present[addr] = true;
    return fault == PASS;
}

vesc_c_if host_if = {
    .should_terminate = should_terminate,
    .sleep_us = sleep_us,
    .timer_time_now = timer_now,
    .timer_seconds_elapsed_since = elapsed,
    .io_read_analog = footpad,
    .mc_get_rpm = zero,
    .mc_get_speed = zero,
    .mc_get_distance = zero,
    .mc_get_tot_current_filtered = zero,
    .mc_get_tot_current_directional_filtered = zero,
    .mc_get_duty_cycle_now = zero,
    .mc_get_tot_current_in_filtered = zero,
    .mc_get_input_voltage_filtered = zero,
    .mc_temp_fet_filtered = zero,
    .mc_temp_motor_filtered = zero,
    .mc_get_fault = no_fault,
    .imu_get_quaternions = quaternion,
    .malloc = allocate,
    .free = free,
    .spawn = spawn,
    .request_terminate = terminate,
    .app_is_output_disabled = quiet,
    .system_time = now,
    .get_cfg_int = cfg_int,
    .get_cfg_float = cfg_float,
    .io_write = pin_write,
    .io_set_mode = mode,
    .mc_get_odometer = odometer,
    .imu_set_read_callback = imu_callback,
    .lbm_add_extension = extension,
    .conf_custom_add_config = register_config,
    .conf_custom_clear_configs = clear_config,
    .set_app_data_handler = register_command,
    .read_eeprom_var = read_word,
    .store_eeprom_var = store_word
};

static void boot(void) {
    if (live) {
        host_info.stop_fun(live);
    }
    assert(init(&host_info));
    live = host_info.arg;
    assert(command && get_config && set_config);
}

static Image defaults, previous, next;

static Image get_image(bool factory) {
    Image image = {0};
    assert(get_config((uint8_t *) image.words, factory) == SERIALIZED_CONFIG_LENGTH);
    for (int i = 0; i < WORDS; ++i) {
        image.present[i] = true;
    }
    return image;
}

static void expect_live(const Image *expected) {
    Image actual = get_image(false);
    assert(memcmp(actual.words, expected->words, sizeof(actual.words)) == 0);
}

static void reset_io(void) {
    memset(&io, 0, sizeof(io));
    live->beeper_enabled = true;
    live->beep_num_left = 0;
    if (!live->leds.led_data) {
        live->leds.led_data = calloc(1, sizeof(uint32_t));
        assert(live->leds.led_data);
    }
    live->leds.confirm_animation_start = -10;
}

static void restart(const Image *expected) {
    memset(&io, 0, sizeof(io));
    boot();
    assert(io.writes == 0);
    expect_live(expected);
    reset_io();
}

static void expect_failure(const Image *before, RunState state) {
    expect_live(before);
    assert(live->state.state == state);
    assert(live->beep_num_left == 0);
    assert(live->leds.confirm_animation_start == -10);
}

// After a cut, a readable signature must cover one complete generation.
// Check raw words too, since deserialization normalizes some fields.
static void check_reboot(const Image *old) {
    if (flash.present[0] && flash.words[0] == next.words[0]) {
        const Image *expected =
            memcmp(flash.words, next.words, sizeof(next.words)) == 0 ? &next : old;
        assert(expected);
        for (int i = 0; i < WORDS; i++) {
            assert(flash.present[i] && flash.words[i] == expected->words[i]);
        }
        restart(expected);
    } else {
        restart(&defaults);
    }
}

static void test_interruptions(const Image *old) {
    const Image blank = {0};
    const Image *start = old ? old : &blank;
    const Image *initial = old ? old : &defaults;
    flash = *start;
    restart(initial);
    assert(set_config((uint8_t *) next.words));
    int writes = io.writes;
    assert(io.addresses[0] == 0 && io.addresses[writes - 1] == 0);
    assert(io.checks == WORDS + 1);
    int index = 1;
    for (int i = 1; i < WORDS; i++) {
        if (!old || old->words[i] != next.words[i]) {
            assert(io.addresses[index++] == i);
        }
    }
    assert(writes == index + 1);
    assert(memcmp(flash.words, next.words, sizeof(next.words)) == 0);
    expect_live(&next);
    restart(&next);

    for (int cut = 1; cut <= writes; ++cut) {
        for (Fault fault = FAIL_BEFORE; fault <= DISCARD; ++fault) {
            flash = *start;
            restart(initial);
            io.fault = fault;
            io.fail_write = cut;
            assert(!set_config((uint8_t *) next.words));
            expect_failure(initial, STATE_STARTUP);
            if (fault != DISCARD || cut == 1) {
                assert(io.writes == cut);
            }
            check_reboot(old);
        }
    }

    // Invalidation, every payload word (including unchanged words), final signature.
    for (int check = 1; check <= WORDS + 1; ++check) {
        flash = *start;
        restart(initial);
        io.fail_check = check;
        assert(!set_config((uint8_t *) next.words));
        expect_failure(initial, STATE_STARTUP);
        if (check == 1) {
            assert(io.writes == 1);
        }
        if (check <= WORDS) {
            assert(flash.words[0] != next.words[0]);
        } else {
            assert(memcmp(flash.words, next.words, sizeof(next.words)) == 0);
        }
        check_reboot(old);
    }
    printf(
        "Verified %d write boundaries and %d readbacks (%s)\n",
        writes,
        WORDS + 1,
        old ? "update" : "empty"
    );
}

static void test_commands(void) {
    flash = previous;
    restart(&previous);
    send_command(SAVE, 0);
    send_command(SAVE, 0);
    io.fail_read = io.reads + 1;
    send_command(SAVE, 0);
    assert(io.writes == 0);
    assert(live->beep_num_left && live->leds.confirm_animation_start == now());

    live->float_conf.kp += 1;
    Image tuned = get_image(false);
    reset_io();
    io.fault = DISCARD;
    io.fail_write = 2;
    send_command(SAVE, 0);
    expect_failure(&tuned, STATE_STARTUP);
    reset_io();
    send_command(RESTORE, 0);
    send_command(LOCK, 1);
    assert(io.writes == 0);
    expect_failure(&tuned, STATE_STARTUP);
    restart(&defaults);

    flash = previous;
    flash.present[1] = false;
    flash.words[0] = 0;
    restart(&defaults);
    assert(set_config((uint8_t *) previous.words));
    assert(io.writes == 3 && io.addresses[1] == 1);
    restart(&previous);

    live->float_conf.kp += 1;
    live->state.state = STATE_READY;
    live->imu.timeout_timer = 0;
    // The READY tick must still expire the dirty landing margin during a save.
    live->startup_pitch_tolerance = live->float_conf.startup_pitch_tolerance + 10;
    io.reenter = true;
    send_command(SAVE, 0);
    assert(!io.reenter && io.writes == 3 && io.addresses[1] == 1);
    expect_live(&tuned);
    tick();
    assert(live->state.state == STATE_RUNNING);
    restart(&tuned);
    live->float_conf.kp += 1;
    send_command(RESTORE, 0);
    expect_live(&tuned);

    flash = previous;
    restart(&previous);
    live->float_conf.kp += 1;
    io.fail_read = 2;
    send_command(LOCK, 1);
    assert(io.writes == 0);
    expect_failure(&tuned, STATE_STARTUP);
    reset_io();
    io.fail_check = WORDS;
    send_command(LOCK, 1);
    expect_failure(&tuned, STATE_STARTUP);
    restart(&defaults);

    flash = previous;
    restart(&previous);
    live->float_conf.kp += 1;
    send_command(LOCK, 1);
    assert(io.writes == 3 && live->state.state == STATE_DISABLED);
    assert(live->float_conf.disabled);
    Image locked = get_image(false);
    restart(&locked);
    assert(live->state.state == STATE_DISABLED);
    send_command(LOCK, 0);
    expect_live(&previous);
    assert(live->state.state == STATE_STARTUP);
    restart(&previous);
}

static void test_rejections(void) {
    flash = previous;
    restart(&previous);
    uint8_t invalid[SERIALIZED_CONFIG_LENGTH] = {0};
    assert(!set_config(invalid));
    assert(!io.writes);
    expect_failure(&previous, STATE_STARTUP);
    for (int n = 1; n <= 2; n++) {
        io.fail_alloc = n;
        assert(!set_config((uint8_t *) next.words));
        assert(!io.writes);
        expect_failure(&previous, STATE_STARTUP);
    }
    io.fail_read = 2;
    assert(!set_config((uint8_t *) next.words));
    assert(!io.writes);
    expect_failure(&previous, STATE_STARTUP);

    reset_io();
    live->state.state = STATE_RUNNING;
    assert(!set_config((uint8_t *) next.words));
    send_command(SAVE, 0);
    send_command(RESTORE, 0);
    send_command(LOCK, 1);
    assert(!io.reads && !io.writes);
    expect_failure(&previous, STATE_RUNNING);
    live->state.state = STATE_READY;
    live->state.mode = MODE_HANDTEST;
    assert(!set_config((uint8_t *) next.words));
    send_command(SAVE, 0);
    assert(!io.writes);
    expect_failure(&previous, STATE_READY);

    io.fail_alloc = 2;  // Data allocation succeeds, EEPROM buffer allocation fails.
    boot();
    expect_live(&defaults);
    io.fail_read = io.reads + WORDS;
    boot();
    expect_live(&defaults);
    restart(&previous);
}

int main(void) {
    boot();
    defaults = get_image(true);
    expect_live(&defaults);
    live->float_conf.kp = 18;
    live->float_conf.is_beeper_enabled = true;
    previous = get_image(false);
    assert(set_config((uint8_t *) previous.words));
    assert(!live->float_conf.meta.is_default);
    previous = get_image(false);
    restart(&previous);
    live->float_conf.kp = 33;
    live->float_conf.fault_pitch = 37;
    live->float_conf.bms.enabled = !live->float_conf.bms.enabled;
    live->float_conf.bms.bms_ht_threshold = 65;
    next = get_image(false);

    test_interruptions(NULL);
    test_interruptions(&previous);
    test_commands();
    test_rejections();
    host_info.stop_fun(live);
    puts("EEPROM callback tests passed");
    return 0;
}
