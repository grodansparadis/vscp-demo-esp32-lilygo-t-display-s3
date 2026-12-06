# VSCP LilyGO T-Display S3 demo - main component

set(VSCP_SRC "${VSCP_FIRMWARE_DIR}/src")

idf_component_register(SRCS "main.c"
                            "node.c"
                            "display.c"
                            "lcd.c"
                            "charmap.c"
                            "font_data.c"
                            "battery.c"
                            "websrv.c"
                            "websrv-display.c"
                            "websocksrv.c"
                            "keep-alive.c"
                            "urldecode.c"
                            "tcpsrv.c"
                            "tcpsrv_tls.c"
                            "multicastsrv.c"
                            "udpsrv.c"
                            "mqtt.c"
                            "linkclient.c"
                            "callbacks-link.c"
                            "vscp-ws1.c"
                            "vscp-ws2.c"
                            "callbacks-ws1.c"
                            "callbacks-ws2.c"
                            "vscp-binary.c"
                            "callbacks-binary.c"
                            "txfilter.c"
                            "txfilter_store.c"
                            "${VSCP_SRC}/vscp-link-protocol.c"
                            "${VSCP_SRC}/vscp-firmware-helper.c"
                            "${VSCP_SRC}/vscp-firmware-level2.c"
                            "${VSCP_SRC}/vscp-crc.c"
                            "${VSCP_SRC}/vscp-aes.c"

                    EMBED_TXTFILES "web/txfilter-body.html"
                                   "web/display-body.html"
                                   "web/cfgdisplay-body.html"
                                   "web/editor.html"
                                   "web/default-layout.json"
                    INCLUDE_DIRS "."
                                 "${VSCP_SRC}"
                    REQUIRES mbedtls
                             esp_driver_gpio
                             spi_flash
                             esp_partition
                             app_update
                             nvs_flash
                             esp_http_server
                             esp_wifi
                             esp_event
                             esp_netif
                             esp_timer
                             esp-tls
                             vfs
                             spiffs
                             mqtt
                             esp_driver_gpio
                             esp_lcd
                             esp_adc
                             esp_driver_ledc
)

# The vscp-firmware sources are not written for all IDF warnings as errors
set_source_files_properties(
    "${VSCP_SRC}/vscp-link-protocol.c" "${VSCP_SRC}/vscp-firmware-helper.c" "${VSCP_SRC}/vscp-firmware-level2.c"
    "${VSCP_SRC}/vscp-crc.c" "${VSCP_SRC}/vscp-aes.c"
    PROPERTIES COMPILE_OPTIONS "-Wno-error;-Wno-format;-Wno-unused-variable;-Wno-unused-function")
