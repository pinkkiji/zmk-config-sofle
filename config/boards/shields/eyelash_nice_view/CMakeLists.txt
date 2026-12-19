# SPDX-License-Identifier: MIT
if(CONFIG_ZMK_DISPLAY AND CONFIG_EYELASH_NV_WIDGET_STATUS)
  zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
  zephyr_library_include_directories(${CMAKE_CURRENT_SOURCE_DIR})
  zephyr_library_sources(custom_status_screen.c)
  zephyr_library_sources(widgets/bolt.c)
  zephyr_library_sources(widgets/util.c)
  zephyr_library_sources(art_usb.c)
  zephyr_library_sources(art_tunnel.c)
  zephyr_library_sources(art_update.c)
  zephyr_library_sources(screensaver.c)
  zephyr_library_sources(art_cfg.c)
  zephyr_library_sources(ble_log.c)
  zephyr_library_sources(hw_macro.c)
  zephyr_library_sources(art_display.c)

  if(NOT CONFIG_ZMK_SPLIT OR CONFIG_ZMK_SPLIT_ROLE_CENTRAL)
    zephyr_library_sources(widgets/status.c)
  else()
    zephyr_library_sources(widgets/peripheral_status.c)
  endif()
  zephyr_library_sources(widgets/custom_art.c)
endif()

# クリップ貼り付け: Studio の通信路（app の include）を使うので、app に足す。右手では、中身が空になる
target_sources(app PRIVATE clip_text.c)

# Studio を、USB でつながっている間は USB で応答させる（studio_usb.c）。
# rpc.c の中の zmk_endpoints_selected だけを、置き換える
if(CONFIG_ZMK_STUDIO)
  if(NOT EXISTS ${CMAKE_SOURCE_DIR}/src/studio/rpc.c)
    message(FATAL_ERROR "studio_usb: rpc.c が見つかりません")
  endif()
  target_sources(app PRIVATE studio_usb.c)
  set_property(SOURCE ${CMAKE_SOURCE_DIR}/src/studio/rpc.c DIRECTORY ${CMAKE_SOURCE_DIR}
    APPEND PROPERTY COMPILE_DEFINITIONS zmk_endpoints_selected=eyelash_studio_endpoint)
endif()
