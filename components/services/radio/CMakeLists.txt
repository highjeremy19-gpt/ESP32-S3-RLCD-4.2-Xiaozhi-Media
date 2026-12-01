idf_component_register(
    SRCS "radio_service.c" "radio_model.c" "radio_transport.c"
         "radio_icy.c" "radio_codec.c" "radio_catalog.c" "radio_web.c" "radio_hls.c"
    INCLUDE_DIRS "."
    REQUIRES audio_focus esp_common
    PRIV_REQUIRES audio_player wifi_manager esp_audio_codec svc_nvs
                  esp_http_client mbedtls esp_timer freertos web_core espressif__cjson board_battery espressif__mdns
    EMBED_FILES "radio_web.html.gz"
)
