idf_component_register(SRCS "radio_node.c" "frame_pairs.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_event esp_netif nvs_flash esp_driver_usb_serial_jtag)
