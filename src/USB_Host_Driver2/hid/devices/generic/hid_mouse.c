// hid_mouse.c
#include "hid_mouse.h"
#include "mouse_report.h"
#include "inputs/buttons.h"
#include "inputs/router/router.h"
#include "inputs/input_event.h"
#include "../../../pm_debug.h"

// The wheel : In the simple "boot" mode many mice do not send it. Once the mouse works, it is switched to its full mode,
// but only when its descriptor is understood. If the mouse refuses, it stays in the boot mode.
#define MICE 4
static struct { uint8_t addr, inst, tries; mouse_layout_t l; } mice[MICE];

void hid_mouse_mounted(uint8_t dev_addr, uint8_t instance, uint8_t const* desc, uint16_t len)
{
  static uint8_t next = 0;
  uint8_t i = 0;
  while (i < MICE && !(mice[i].addr == dev_addr && mice[i].inst == instance)) i++;
  if (i == MICE) { i = next; next = (uint8_t)((next + 1) % MICE); }
  mice[i].addr = dev_addr; mice[i].inst = instance; mice[i].tries = 0;
  if (!desc || !mouse_layout_parse(desc, len, &mice[i].l)) mice[i].l.ok = false;
  PM_INFO("Mouse %d|%d: wheel %s\n", dev_addr, instance, mice[i].l.ok ? "found" : "not found");
}

static bool read_mouse(uint8_t dev_addr, uint8_t instance, uint8_t const* r, uint16_t len, hid_mouse_report_t *out)
{
  memset(out, 0, sizeof *out);
  uint8_t i = 0;
  while (i < MICE && !(mice[i].addr == dev_addr && mice[i].inst == instance)) i++;
  if (i < MICE && mice[i].l.ok) {
    if (tuh_hid_get_protocol(dev_addr, instance) == HID_PROTOCOL_REPORT) {
      mouse_move_t m;
      if (!mouse_layout_read(&mice[i].l, r, len, &m)) return false;   // For example the extra keys of the mouse
      out->buttons = m.buttons; out->x = m.x; out->y = m.y; out->wheel = m.wheel;
      return true;
    }
    if (mice[i].tries < 5) { mice[i].tries++; tuh_hid_set_protocol(dev_addr, instance, HID_PROTOCOL_REPORT); }   // Refused when USB is busy : again at the next movement
  }
  if (len < 3) return false;
  out->buttons = r[0]; out->x = (int8_t)r[1]; out->y = (int8_t)r[2];
  if (len > 3) out->wheel = (int8_t)r[3];
  return true;
}

static uint8_t local_x;
static uint8_t local_y;

// Button swap functionality
// -------------------------
#ifdef MID_BUTTON_SWAPPABLE
const bool buttons_swappable = true;
#else
const bool buttons_swappable = false;
#endif

static bool buttons_swapped = false;

void cursor_movement(int8_t x, int8_t y, int8_t wheel, uint8_t spinner)
{
  uint8_t x1, y1;

#if USE_ANSI_ESCAPE
  // Move X using ansi escape
  if ( x < 0)
  {
    TU_LOG1(ANSI_CURSOR_BACKWARD(%d), (-x)); // move left
  }else if ( x > 0)
  {
    TU_LOG1(ANSI_CURSOR_FORWARD(%d), x); // move right
  }

  // Move Y using ansi escape
  if ( y < 0)
  {
    TU_LOG1(ANSI_CURSOR_UP(%d), (-y)); // move up
  }else if ( y > 0)
  {
    TU_LOG1(ANSI_CURSOR_DOWN(%d), y); // move down
  }

  // Scroll using ansi escape
  if (wheel < 0)
  {
    TU_LOG1(ANSI_SCROLL_UP(%d), (-wheel)); // scroll up
  }else if (wheel > 0)
  {
    TU_LOG1(ANSI_SCROLL_DOWN(%d), wheel); // scroll down
  }

  TU_LOG1("\r\n");
#else
  TU_LOG1("(%d %d %d %d)\r\n", x, y, wheel, spinner);
#endif
}

// process usb hid input reports
void process_hid_mouse(uint8_t dev_addr, uint8_t instance, uint8_t const* mouse_report, uint16_t len) {
  uint32_t buttons;  
  hid_mouse_report_t now;
  hid_mouse_report_t const* report = &now;
  if (!read_mouse(dev_addr, instance, mouse_report, len, &now)) return;
  static hid_mouse_report_t prev_report = { 0 };

  static bool previous_middle_button = false;
  //PM_INFO(" HID receive mouse report\r\n");

  //------------- button state  -------------//
  uint8_t button_changed_mask = report->buttons ^ prev_report.buttons;
  if (button_changed_mask & report->buttons) {
/*    PM_INFO(" %c%c%c%c%c ",
       report->buttons & MOUSE_BUTTON_BACKWARD  ? 'R' : '-',
       report->buttons & MOUSE_BUTTON_FORWARD   ? 'S' : '-',
       report->buttons & MOUSE_BUTTON_LEFT      ? '2' : '-',
       report->buttons & MOUSE_BUTTON_MIDDLE    ? 'M' : '-',
       report->buttons & MOUSE_BUTTON_RIGHT     ? '1' : '-'); */

    if (buttons_swappable && (report->buttons & MOUSE_BUTTON_MIDDLE) &&
        (previous_middle_button == false))
       buttons_swapped = (buttons_swapped ? false : true);

    previous_middle_button = (report->buttons & MOUSE_BUTTON_MIDDLE);
  }

  // Active-high: set bit when button is pressed
  if (buttons_swapped) {
     buttons = (((report->buttons & MOUSE_BUTTON_RIGHT)   ? JP_BUTTON_B1 : 0) |
                ((report->buttons & MOUSE_BUTTON_LEFT)    ? JP_BUTTON_B2 : 0) |
                ((report->buttons & MOUSE_BUTTON_BACKWARD)? JP_BUTTON_B3 : 0) |
                ((report->buttons & MOUSE_BUTTON_FORWARD) ? JP_BUTTON_S1 : 0) |
                ((report->buttons & MOUSE_BUTTON_MIDDLE)  ? JP_BUTTON_S2 : 0));
  } else {
     buttons = (((report->buttons & MOUSE_BUTTON_LEFT)    ? JP_BUTTON_B1 : 0) |
                ((report->buttons & MOUSE_BUTTON_RIGHT)   ? JP_BUTTON_B2 : 0) |
                ((report->buttons & MOUSE_BUTTON_BACKWARD)? JP_BUTTON_B3 : 0) |
                ((report->buttons & MOUSE_BUTTON_FORWARD) ? JP_BUTTON_S1 : 0) |
                ((report->buttons & MOUSE_BUTTON_MIDDLE)  ? JP_BUTTON_S2 : 0));
  }

  // Pass raw mouse deltas - console output layer handles any axis inversion
  local_x = report->x;
  local_y = report->y;

  // Pass raw mouse deltas (platform-agnostic)
  // Console-side decides how to interpret (e.g., Nuon converts to spinner)
  input_event_t event = {
    .dev_addr = dev_addr,
    .instance = instance,
    .type = INPUT_TYPE_MOUSE,
        .transport = INPUT_TRANSPORT_USB,
        .transport = INPUT_TRANSPORT_USB,
        .transport = INPUT_TRANSPORT_USB,
    .buttons = buttons,
    .analog = {128, 128, 128, 128, 0, 0},
    .delta_x = local_x,
    .delta_y = local_y,
    .delta_wheel = report->wheel,
    .keys = 0
  };
  router_submit_input(&event);

#if USE_SERMOUSE
  // Feed the serial-mouse UART (COM2) with the raw HID report so it works in
  // Windows 3.x + DOS (Windows reads a serial mouse directly; the 8042 aux
  // inject is virtualized away in 386 Enhanced mode).
  extern void dev_sermouse_feed(const void *hid_report);
  dev_sermouse_feed(report);
#endif

  //------------- cursor movement -------------//
  //cursor_movement(report->x, report->y, report->wheel, 0);
}

DeviceInterface hid_mouse_interface = {
  .name = "Mouse",
  .is_device = NULL,
  .init = NULL,
  .task = NULL,
  .process = process_hid_mouse,
};