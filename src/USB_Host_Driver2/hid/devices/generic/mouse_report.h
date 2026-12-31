// mouse_report.h : Where a USB mouse puts its buttons, movement and wheel, from its report descriptor
#pragma once
#include <stdint.h>
#include <stdbool.h>

typedef struct {
  bool     ok;                 // Buttons, X, Y and a wheel were found in one report
  uint8_t  id;                 // Report number, 0 : the reports have no number
  uint8_t  nb_buttons;         // 1 to 5
  uint8_t  x_bits, y_bits, w_bits;
  uint16_t buttons, x, y, w;   // Position in bits, after the report number
} mouse_layout_t;

typedef struct { uint8_t buttons; int8_t x, y, wheel; } mouse_move_t;

bool mouse_layout_parse(const uint8_t *desc, uint16_t len, mouse_layout_t *l);
bool mouse_layout_read(const mouse_layout_t *l, const uint8_t *report, uint16_t len, mouse_move_t *m);   // false : another report
