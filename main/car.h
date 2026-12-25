#pragma once
#include "control.h"
void gamepad_start(void);
int gamepad_status(char *out, size_t size);
void ros_start(void);
void udp_setup(void);
void usb_transport_setup(void);
bool usb_transport_connected(void);
uint8_t car_remote(const uint8_t *data);
void car_report(const uint8_t *data, size_t len);
void car_ros(velocity_t v);
void car_lost(source_t src);

void usb_web_listen(void);
