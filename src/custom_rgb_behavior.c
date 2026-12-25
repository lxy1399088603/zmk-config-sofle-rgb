/*
 * Global-locality RGB behavior driver for custom "Black & White Twin" RGB Engine.
 * Identical DT compatible ("zmk,behavior-rgb-underglow") so existing &rgb_ug bindings in
 * sofle.keymap and split BLE central->peripheral sync work seamlessly with zero keymap changes!
 */

#define DT_DRV_COMPAT zmk_behavior_rgb_underglow

#include <zephyr/device.h>
#include <drivers/behavior.h>
#include <zephyr/logging/log.h>

#include <dt-bindings/zmk/rgb.h>
#include <zmk/rgb_underglow.h>
#include <zmk/keymap.h>

#if IS_ENABLED(CONFIG_ZMK_DISPLAY_STATUS_SCREEN_CUSTOM)
#include "custom_split_games.h"
#endif

LOG_MODULE_DECLARE(zmk, CONFIG_ZMK_LOG_LEVEL);

static const char *global_bus_dev_name = NULL;

const char *custom_global_bus_dev_name(void) {
    return global_bus_dev_name;
}

static int custom_rgb_behavior_init(const struct device *dev) {
    global_bus_dev_name = dev->name;
    return 0;
}

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)

static const struct behavior_parameter_value_metadata no_arg_values[] = {
    { .display_name = "Toggle On/Off",    .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_TOG_CMD },
    { .display_name = "Turn On",          .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_ON_CMD  },
    { .display_name = "Turn Off",         .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_OFF_CMD },
    { .display_name = "Hue Up",           .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_HUI_CMD },
    { .display_name = "Hue Down",         .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_HUD_CMD },
    { .display_name = "Saturation Up",    .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_SAI_CMD },
    { .display_name = "Saturation Down",  .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_SAD_CMD },
    { .display_name = "Brightness Up",    .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_BRI_CMD },
    { .display_name = "Brightness Down",  .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_BRD_CMD },
    { .display_name = "Speed Up",         .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_SPI_CMD },
    { .display_name = "Speed Down",       .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_SPD_CMD },
    { .display_name = "Next Effect",      .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_EFF_CMD },
    { .display_name = "Previous Effect",  .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = RGB_EFR_CMD },
};

static const struct behavior_parameter_metadata_set no_args_set = {
    .param1_values = no_arg_values,
    .param1_values_len = ARRAY_SIZE(no_arg_values),
};

static const struct behavior_parameter_metadata_set sets[] = {
    no_args_set,
};

static const struct behavior_parameter_metadata metadata = {
    .sets_len = ARRAY_SIZE(sets),
    .sets = sets,
};

#endif /* CONFIG_ZMK_BEHAVIOR_METADATA */

static int on_keymap_binding_convert_central_state_dependent_params(
    struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    ARG_UNUSED(event);

    switch (binding->param1) {
    case RGB_TOG_CMD: {
        bool state = false;
        int err = zmk_rgb_underglow_get_state(&state);
        if (err) return err;
        binding->param1 = state ? RGB_OFF_CMD : RGB_ON_CMD;
        break;
    }
    case RGB_BRI_CMD: {
        struct zmk_led_hsb color = zmk_rgb_underglow_calc_brt(1);
        binding->param1 = RGB_COLOR_HSB_CMD;
        binding->param2 = RGB_COLOR_HSB_VAL(color.h, color.s, color.b);
        break;
    }
    case RGB_BRD_CMD: {
        struct zmk_led_hsb color = zmk_rgb_underglow_calc_brt(-1);
        binding->param1 = RGB_COLOR_HSB_CMD;
        binding->param2 = RGB_COLOR_HSB_VAL(color.h, color.s, color.b);
        break;
    }
    case RGB_HUI_CMD: {
        struct zmk_led_hsb color = zmk_rgb_underglow_calc_hue(1);
        binding->param1 = RGB_COLOR_HSB_CMD;
        binding->param2 = RGB_COLOR_HSB_VAL(color.h, color.s, color.b);
        break;
    }
    case RGB_HUD_CMD: {
        struct zmk_led_hsb color = zmk_rgb_underglow_calc_hue(-1);
        binding->param1 = RGB_COLOR_HSB_CMD;
        binding->param2 = RGB_COLOR_HSB_VAL(color.h, color.s, color.b);
        break;
    }
    case RGB_SAI_CMD: {
        struct zmk_led_hsb color = zmk_rgb_underglow_calc_sat(1);
        binding->param1 = RGB_COLOR_HSB_CMD;
        binding->param2 = RGB_COLOR_HSB_VAL(color.h, color.s, color.b);
        break;
    }
    case RGB_SAD_CMD: {
        struct zmk_led_hsb color = zmk_rgb_underglow_calc_sat(-1);
        binding->param1 = RGB_COLOR_HSB_CMD;
        binding->param2 = RGB_COLOR_HSB_VAL(color.h, color.s, color.b);
        break;
    }
    case RGB_EFR_CMD:
        binding->param1 = RGB_EFS_CMD;
        binding->param2 = (uint32_t)zmk_rgb_underglow_calc_effect(-1);
        break;
    case RGB_EFF_CMD:
        binding->param1 = RGB_EFS_CMD;
        binding->param2 = (uint32_t)zmk_rgb_underglow_calc_effect(1);
        break;
    default:
        return 0;
    }
    return 0;
}

static int on_keymap_binding_pressed(struct zmk_behavior_binding *binding,
                                     struct zmk_behavior_binding_event event) {
    ARG_UNUSED(event);

#if IS_ENABLED(CONFIG_ZMK_DISPLAY_STATUS_SCREEN_CUSTOM)
    if ((binding->param1 & 0xFF00u) == GAME_BUS_CMD_BASE) {
        custom_games_on_bus_packet((uint8_t)(binding->param1 & 0xFFu), binding->param2);
        return ZMK_BEHAVIOR_OPAQUE;
    }
#endif

    switch (binding->param1) {
    case RGB_TOG_CMD: return zmk_rgb_underglow_toggle();
    case RGB_ON_CMD:  return zmk_rgb_underglow_on();
    case RGB_OFF_CMD: return zmk_rgb_underglow_off();
    case RGB_HUI_CMD: return zmk_rgb_underglow_change_hue(1);
    case RGB_HUD_CMD: return zmk_rgb_underglow_change_hue(-1);
    case RGB_SAI_CMD: return zmk_rgb_underglow_change_sat(1);
    case RGB_SAD_CMD: return zmk_rgb_underglow_change_sat(-1);
    case RGB_BRI_CMD: return zmk_rgb_underglow_change_brt(1);
    case RGB_BRD_CMD: return zmk_rgb_underglow_change_brt(-1);
    case RGB_SPI_CMD: return zmk_rgb_underglow_change_spd(1);
    case RGB_SPD_CMD: return zmk_rgb_underglow_change_spd(-1);
    case RGB_EFS_CMD: return zmk_rgb_underglow_select_effect((int)binding->param2);
    case RGB_EFF_CMD: return zmk_rgb_underglow_cycle_effect(1);
    case RGB_EFR_CMD: return zmk_rgb_underglow_cycle_effect(-1);
    case RGB_COLOR_HSB_CMD:
        return zmk_rgb_underglow_set_hsb((struct zmk_led_hsb){
            .h = (uint16_t)((binding->param2 >> 16) & 0xFFFF),
            .s = (uint8_t)((binding->param2 >> 8) & 0xFF),
            .b = (uint8_t)(binding->param2 & 0xFF),
        });
    default:
        return -ENOTSUP;
    }
}

static int on_keymap_binding_released(struct zmk_behavior_binding *binding,
                                      struct zmk_behavior_binding_event event) {
    ARG_UNUSED(binding);
    ARG_UNUSED(event);
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api custom_rgb_behavior_driver_api = {
    .binding_convert_central_state_dependent_params =
        on_keymap_binding_convert_central_state_dependent_params,
    .binding_pressed = on_keymap_binding_pressed,
    .binding_released = on_keymap_binding_released,
    .locality = BEHAVIOR_LOCALITY_GLOBAL,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &metadata,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, custom_rgb_behavior_init, NULL, NULL, NULL, POST_KERNEL,
                        CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &custom_rgb_behavior_driver_api);

#endif /* DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT) */
