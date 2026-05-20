/*
 * Programmable hotkey slots for ZMK.
 *
 * Each slot stores one HID usage plus a modifier bitmask. This intentionally
 * records hotkeys, not arbitrary key sequences.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

#include <drivers/behavior.h>
#include <dt-bindings/zmk/hid_usage_pages.h>
#include <dt-bindings/zmk/hid_usage.h>
#include <dt-bindings/zmk/modifiers.h>
#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/keys.h>

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

#define PHK_MAX_SLOTS 6
#define PHK_SETTINGS_PREFIX "phk"
#define PHK_SLOT_SETTINGS_KEY "phk/s/%d"

struct phk_slot {
    uint8_t valid;
    uint8_t mods;
    uint32_t keycode;
} __packed;

struct phk_recording {
    bool active;
    uint8_t slot;
    uint8_t current_mods;
    struct phk_slot pending;
};

struct phk_play_config {
    const uint32_t *defaults;
    size_t defaults_len;
};

static struct phk_slot slots[PHK_MAX_SLOTS];
static struct phk_recording recording;

static uint8_t mod_flag_for_usage(uint16_t usage_page, uint32_t keycode) {
    if (usage_page != HID_USAGE_KEY) {
        return 0;
    }

    switch (keycode) {
    case HID_USAGE_KEY_KEYBOARD_LEFTCONTROL:
        return MOD_LCTL;
    case HID_USAGE_KEY_KEYBOARD_LEFTSHIFT:
        return MOD_LSFT;
    case HID_USAGE_KEY_KEYBOARD_LEFTALT:
        return MOD_LALT;
    case HID_USAGE_KEY_KEYBOARD_LEFT_GUI:
        return MOD_LGUI;
    case HID_USAGE_KEY_KEYBOARD_RIGHTCONTROL:
        return MOD_RCTL;
    case HID_USAGE_KEY_KEYBOARD_RIGHTSHIFT:
        return MOD_RSFT;
    case HID_USAGE_KEY_KEYBOARD_RIGHTALT:
        return MOD_RALT;
    case HID_USAGE_KEY_KEYBOARD_RIGHT_GUI:
        return MOD_RGUI;
    default:
        return 0;
    }
}

static int save_slot(uint8_t slot) {
    char setting_name[sizeof(PHK_SLOT_SETTINGS_KEY) + 2];

    if (slot >= PHK_MAX_SLOTS) {
        return -EINVAL;
    }

    snprintf(setting_name, sizeof(setting_name), PHK_SLOT_SETTINGS_KEY, slot);

    if (!slots[slot].valid) {
        int ret = settings_delete(setting_name);
        return ret == -ENOENT ? 0 : ret;
    }

    return settings_save_one(setting_name, &slots[slot], sizeof(slots[slot]));
}

static void start_recording(uint8_t slot) {
    recording = (struct phk_recording){
        .active = true,
        .slot = slot,
    };

    LOG_INF("Recording programmable hotkey slot %d", slot);
}

static int stop_recording(void) {
    uint8_t slot = recording.slot;

    if (slot >= PHK_MAX_SLOTS) {
        recording.active = false;
        return -EINVAL;
    }

    slots[slot] = recording.pending;
    recording.active = false;

    LOG_INF("%s programmable hotkey slot %d", slots[slot].valid ? "Saved" : "Cleared", slot);
    return save_slot(slot);
}

static int on_record_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
    uint8_t slot = binding->param1;

    if (slot >= PHK_MAX_SLOTS) {
        return -EINVAL;
    }

    if (recording.active && recording.slot == slot) {
        return stop_recording();
    }

    start_recording(slot);
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_record_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static uint32_t slot_keycode_or_default(uint8_t slot, const struct phk_play_config *cfg) {
    if (slot >= PHK_MAX_SLOTS) {
        return 0;
    }

    if (slots[slot].valid) {
        return APPLY_MODS(slots[slot].mods, slots[slot].keycode);
    }

    if (slot < cfg->defaults_len) {
        return cfg->defaults[slot];
    }

    return 0;
}

static int invoke_slot(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event,
                       bool pressed) {
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    uint8_t slot = binding->param1;

    if (dev == NULL) {
        return -ENODEV;
    }

    const struct phk_play_config *cfg = dev->config;
    uint32_t encoded = slot_keycode_or_default(slot, cfg);

    if (encoded == 0) {
        return ZMK_BEHAVIOR_OPAQUE;
    }

    return raise_zmk_keycode_state_changed_from_encoded(encoded, pressed, event.timestamp);
}

static int on_play_binding_pressed(struct zmk_behavior_binding *binding,
                                   struct zmk_behavior_binding_event event) {
    return invoke_slot(binding, event, true);
}

static int on_play_binding_released(struct zmk_behavior_binding *binding,
                                    struct zmk_behavior_binding_event event) {
    return invoke_slot(binding, event, false);
}

static int phk_keycode_listener(const zmk_event_t *eh) {
    const struct zmk_keycode_state_changed *ev = as_zmk_keycode_state_changed(eh);

    if (ev == NULL || !recording.active) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    uint8_t mod = mod_flag_for_usage(ev->usage_page, ev->keycode);

    if (mod != 0) {
        if (ev->state) {
            recording.current_mods |= mod;
        } else {
            recording.current_mods &= ~mod;
        }

        return ZMK_EV_EVENT_BUBBLE;
    }

    if (!ev->state) {
        return ZMK_EV_EVENT_BUBBLE;
    }

    recording.pending = (struct phk_slot){
        .valid = 1,
        .mods = recording.current_mods | ev->implicit_modifiers | ev->explicit_modifiers,
        .keycode = ZMK_HID_USAGE(ev->usage_page, ev->keycode),
    };

    LOG_INF("Captured programmable hotkey slot %d: mods 0x%02x keycode 0x%08x", recording.slot,
            recording.pending.mods, recording.pending.keycode);

    return ZMK_EV_EVENT_BUBBLE;
}

static int phk_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    const char *next;

    if (!settings_name_steq(name, "s", &next) || next == NULL) {
        return -ENOENT;
    }

    char *endptr;
    unsigned long slot = strtoul(next, &endptr, 10);

    if (*endptr != '\0' || slot >= PHK_MAX_SLOTS) {
        return -EINVAL;
    }

    if (len != sizeof(struct phk_slot)) {
        return -EINVAL;
    }

    int ret = read_cb(cb_arg, &slots[slot], sizeof(struct phk_slot));

    if (ret < 0) {
        return ret;
    }

    if (ret != sizeof(struct phk_slot)) {
        return -EINVAL;
    }

    return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(programmable_hotkey, PHK_SETTINGS_PREFIX, NULL, phk_settings_set, NULL,
                               NULL);

static const struct behavior_driver_api phk_play_driver_api = {
    .binding_pressed = on_play_binding_pressed,
    .binding_released = on_play_binding_released,
};

static const struct behavior_driver_api phk_record_driver_api = {
    .binding_pressed = on_record_binding_pressed,
    .binding_released = on_record_binding_released,
};

#define PHK_PLAY_DEFINE(node_id)                                                                   \
    static const uint32_t phk_defaults_##node_id[] = {DT_PROP_OR(node_id, defaults, 0)};           \
    static const struct phk_play_config phk_play_config_##node_id = {                              \
        .defaults = phk_defaults_##node_id,                                                        \
        .defaults_len = DT_PROP_LEN_OR(node_id, defaults, 0),                                      \
    };                                                                                             \
    BEHAVIOR_DT_DEFINE(node_id, NULL, NULL, NULL, &phk_play_config_##node_id, POST_KERNEL,         \
                       CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &phk_play_driver_api);

#define PHK_RECORD_DEFINE(node_id)                                                                 \
    BEHAVIOR_DT_DEFINE(node_id, NULL, NULL, NULL, NULL, POST_KERNEL,                               \
                       CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &phk_record_driver_api);

DT_FOREACH_STATUS_OKAY(zmk_behavior_programmable_hotkey, PHK_PLAY_DEFINE)
DT_FOREACH_STATUS_OKAY(zmk_behavior_programmable_hotkey_record, PHK_RECORD_DEFINE)

ZMK_LISTENER(programmable_hotkey, phk_keycode_listener);
ZMK_SUBSCRIPTION(programmable_hotkey, zmk_keycode_state_changed);
