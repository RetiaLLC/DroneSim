idf_component_register(SRCS "main.c" "tx.c" "panel.c" "screen.c" "video.c" "test_frames.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp_wifi bt nvs_flash esp_timer esp_driver_gpio esp_driver_usb_serial_jtag
                                esp_driver_i2c esp_driver_spi esp_lcd esp_phy esp_hw_support soc json opendroneid)
