idf_component_register(SRCS "ws154_power.c" "usb_detect.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_gpio esp_pm ws154_pins
    PRIV_REQUIRES esp_timer esp_hw_support freertos log soc)
