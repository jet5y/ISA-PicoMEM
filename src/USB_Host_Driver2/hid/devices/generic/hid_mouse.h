// hid_mouse.h
#ifndef HID_MOUSE_HEADER_H
#define HID_MOUSE_HEADER_H

#include "../../hid_device.h"
#include "../../hid_utils.h"
#include "tusb.h"

extern DeviceInterface hid_mouse_interface;

// Called once for each new mouse : looks for the wheel in its report descriptor
void hid_mouse_mounted(uint8_t dev_addr, uint8_t instance, uint8_t const* desc, uint16_t len);

// If your host terminal support ansi escape code such as TeraTerm
// it can be use to simulate mouse cursor movement within terminal
#define USE_ANSI_ESCAPE   0

// Uncomment the following line if you desire button-swap when middle button is clicd:
// #define MID_BUTTON_SWAPPABLE  true

extern int16_t spinner;

#endif
