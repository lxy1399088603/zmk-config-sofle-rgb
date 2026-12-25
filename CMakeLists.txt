if(CONFIG_ZMK_DISPLAY AND CONFIG_ZMK_DISPLAY_STATUS_SCREEN_CUSTOM)
    target_sources(app PRIVATE src/custom_status_screen.c src/custom_split_games.c)
endif()

if(CONFIG_LED_STRIP AND NOT CONFIG_ZMK_RGB_UNDERGLOW)
    target_sources(app PRIVATE src/custom_rgb_effects.c src/custom_rgb_behavior.c)
endif()
