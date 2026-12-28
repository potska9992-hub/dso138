idf_component_register(SRCS "main.c" "probe.c" "engine.c"
  INCLUDE_DIRS "."
  EMBED_TXTFILES "index.html"
  REQUIRES esp_wifi esp_http_server fatfs sdmmc esp_driver_sdspi esp_driver_spi esp_driver_gpio
           app_update nvs_flash esp_timer esp_netif esp_event)
