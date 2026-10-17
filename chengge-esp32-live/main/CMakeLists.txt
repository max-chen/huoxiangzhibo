idf_component_register(SRCS "app_main.cpp" "settings.cpp" "wifi_scan.cpp" "dashboard.cpp" "dashboard_probe.cpp" "collector.cpp" "records.cpp" "assistant.cpp" "signer.cpp" "display.cpp" "audio.cpp" "local_tts.cpp" "controls.cpp"
  "../core/signature.cpp" "../core/protocol.cpp" "../core/ledger.cpp" "../core/room.cpp" "../core/config.cpp" "../core/wifi.cpp" "../core/journal.cpp" "../core/screen.cpp" "../core/audio.cpp" "../core/minimax.cpp" "../third_party/miniz/chengge_miniz_tinfl.c"
  INCLUDE_DIRS "." "../core" "../third_party/miniz" "../third_party/esp_tts"
  REQUIRES esp_wifi esp_netif esp_event nvs_flash esp_http_server esp_http_client esp-tls spiffs esp_timer esp_psram spi_flash esp_driver_gpio esp_driver_i2s esp_driver_spi esp_lcd esp_websocket_client cjson mbedtls
  EMBED_FILES "dashboard.html" "font16.bin")
target_compile_definitions(${COMPONENT_LIB} PRIVATE MINIZ_NO_ARCHIVE_APIS MINIZ_NO_DEFLATE_APIS MINIZ_NO_ZLIB_APIS MINIZ_NO_STDIO)
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-missing-field-initializers)

# Generated for first flash only. Normal flash preserves viewer records.
spiffs_create_partition_image(records "${CMAKE_SOURCE_DIR}/resources/records")

# Reject oversized protocol stack frames before they can crash the decoder.
set_source_files_properties("../core/protocol.cpp" PROPERTIES
  COMPILE_OPTIONS "-Wframe-larger-than=4096;-Werror=frame-larger-than=4096")

# Fail the final link if our inflater implementation is missing (never use ROM ABI).
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--require-defined=chengge_tinfl_decompress")

# Pin official ESP32-S3 TTS binary ABI; select external-data template only.
add_prebuilt_library(esp_tts_chinese "../third_party/esp_tts/libesp_tts_chinese.a" REQUIRES heap)
add_prebuilt_library(esp_tts_voice "../third_party/esp_tts/libvoice_set_xiaole.a")
target_link_libraries(${COMPONENT_LIB} PRIVATE esp_tts_chinese esp_tts_voice)
