if(COMMAND idf_build_set_property)
  idf_build_set_property(COMPILE_DEFINITIONS "LV_CONF_INCLUDE_SIMPLE" APPEND)
  idf_build_set_property(COMPILE_DEFINITIONS "LV_CONF_PATH=${CMAKE_CURRENT_LIST_DIR}/lv_conf.h" APPEND)
  idf_build_set_property(INCLUDE_DIRS "${CMAKE_CURRENT_LIST_DIR}" APPEND)
endif()

idf_component_register(SRCS "main.c" "cfg.c" "bambu.c" "json_lite.c" "bsp_c3.c" "ui_c3.c" "wifi_setup.c" "wiz_http.c" "cloud.c" "cloud_login.c"
                            "fonts/ui_font_14.c" "fonts/ui_font_16.c" "fonts/ui_font_18.c" "fonts/ui_font_20.c" "fonts/ui_font_24.c" "fonts/ui_font_28.c" "fonts/ui_font_30.c" "fonts/ui_font_40.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_driver_usb_serial_jtag esp_driver_spi esp_lcd esp_driver_ledc esp_driver_gpio esp_driver_i2c
                                esp_adc esp_timer esp_wifi nvs_flash esp_http_server esp_http_client mqtt esp_netif esp_event lvgl)
