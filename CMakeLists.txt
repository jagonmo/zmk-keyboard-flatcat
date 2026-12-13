# Sources: the BLE to USB bridge (dongle) and the battery charge estimate
# (keyboard); the rest of this repo is shields and configs.
if(CONFIG_ZMK_BATTERY_CHARGE_ESTIMATE)
  zephyr_library_named(flatcat_battery)
  zephyr_library_include_directories(${WEST_TOPDIR}/zmk/app/include)
  zephyr_library_sources(drivers/battery/battery_charge_estimate.c)
endif()

if(CONFIG_ZMK_BT_BRIDGE)
  zephyr_library()
  zephyr_library_include_directories(${WEST_TOPDIR}/zmk/app/include)
  zephyr_library_include_directories(bridge)
  zephyr_library_sources(bridge/bt_bridge.c)
  if(CONFIG_ZMK_BT_BRIDGE_LAMP_ARRAY)
    # The keyboard's LED map gives the lamp count and positions.
    zephyr_library_include_directories(${ZMK_CONFIG})
    zephyr_library_sources(bridge/bt_lamp.c)
  endif()
endif()
