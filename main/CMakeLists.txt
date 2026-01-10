idf_component_register(SRCS "station_example_main.c" "display.c" "ping.c"
                            "config.c" "stats_aggregator.c" "upload_queue.c"
                            "http_upload.c" "upload_task.c" "time_sync.c"
                    INCLUDE_DIRS "."
                    REQUIRES nvs_flash esp_http_client esp_timer json esp_netif esp-tls
                             esp_wifi esp_event lwip esp_lcd)
