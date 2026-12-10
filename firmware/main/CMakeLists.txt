idf_component_register(
  SRCS "main.cpp" "keyer.cpp" "decoder.cpp" "morse.cpp" "player.cpp" "tutor.cpp" "selftest.cpp" "randkey.cpp" "ble.cpp" "out.cpp" "ui.cpp"
  INCLUDE_DIRS "."
  REQUIRES esp_app_format bt esp_driver_gpio esp_hw_support esp_driver_ledc esp_driver_usb_serial_jtag esp_timer nvs_flash vfs esp_lcd esp_driver_spi esp_driver_i2c esp_adc)
