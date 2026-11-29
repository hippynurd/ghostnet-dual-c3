idf_component_register(SRCS "master_main.c" "protocol.c" "radio_transport.c"
    INCLUDE_DIRS "."
    REQUIRES esp_wifi esp_event esp_netif nvs_flash esp_http_server esp_http_client esp_driver_uart esp_timer
    EMBED_TXTFILES "index.html")
if(CONFIG_GHOSTNET_STUB_MODE)
    target_compile_definitions(${COMPONENT_LIB} PRIVATE STUB_MODE=1)
else()
    target_compile_definitions(${COMPONENT_LIB} PRIVATE STUB_MODE=0)
endif()
