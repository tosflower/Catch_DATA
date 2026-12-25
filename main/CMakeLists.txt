idf_component_register(SRCS "app_main.c" "control.c" "gamepad.c" "ros.c" "udp.c" "usb_transport.c" "usb_web.c" "drive.c" "motor.c" "servo.c"
    "nav/navigation.c" "nav/gnss_uart.c" "nav/nmea_parser.c" "nav/compass.c" "nav/compass_math.c"
    INCLUDE_DIRS "." PRIV_REQUIRES bt esp_wifi esp_netif esp_event nvs_flash esp_timer lwip microros esp_driver_pcnt esp_driver_gpio esp_driver_ledc esp_driver_mcpwm esp_driver_uart esp_driver_i2c esp_driver_usb_serial_jtag)


