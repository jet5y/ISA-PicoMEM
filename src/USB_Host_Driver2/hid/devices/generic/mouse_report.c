// mouse_report.c : See mouse_report.h. No dependency on the Pico, so that it can be tested on a computer
#include <string.h>
#include "mouse_report.h"

#define IDS 8

bool mouse_layout_parse(const uint8_t *d, uint16_t len, mouse_layout_t *out)
{
  uint16_t page = 0, at[IDS] = { 0 };
  uint8_t  ids[IDS] = { 0 }, nb = 1, cur = 0;     // Report numbers seen, with the position reached in each
  uint32_t size = 0, count = 0;
  uint32_t usage[8]; uint8_t nu = 0;
  uint32_t umin = 0, umax = 0;
  mouse_layout_t l[IDS];
  memset(out, 0, sizeof *out);
  memset(l, 0, sizeof l);

  for (uint16_t i = 0; i < len; ) {
    const uint8_t item = d[i++];
    if (item == 0xFE) return false;                       // Long items are not used by mice
    uint8_t n = item & 3; if (n == 3) n = 4;
    if (n > len - i) return false;
    uint32_t v = 0;
    for (uint8_t k = 0; k < n; k++) v |= (uint32_t)d[i + k] << (8 * k);
    i += n;
    switch (item & 0xFC) {
    case 0x04: page = (uint16_t)v; break;                 // Global items
    case 0x74: size = v; break;
    case 0x94: count = v; break;
    case 0x84:                                            // Report number
      if (!v || v > 255) return false;
      for (cur = 0; cur < nb && ids[cur] != v; cur++) ;
      if (cur == nb) {
        if (nb == 1 && !ids[0] && !at[0]) cur = 0;        // The first number, nothing before it
        else if (nb == IDS) return false;
        else nb++;
        ids[cur] = (uint8_t)v; at[cur] = 0;
      }
      break;
    case 0xA4: case 0xB4: return false;                   // Push, pop : not used by mice
    case 0x08: if (nu < 8) usage[nu++] = n == 4 ? v : ((uint32_t)page << 16 | v); break;   // Local items
    case 0x18: umin = n == 4 ? v : ((uint32_t)page << 16 | v); break;
    case 0x28: umax = n == 4 ? v : ((uint32_t)page << 16 | v); break;
    case 0x80:                                            // Input
      if (size > 32 || count > 512) return false;
      for (uint32_t k = 0; k < count; k++) {
        const uint32_t pos = at[cur] + k * size;
        if (pos + size > 512) return false;
        if (v & 1) continue;                              // Constant : padding
        const uint32_t u = nu ? usage[k < nu ? k : (uint32_t)nu - 1] : umin && umin + k <= umax ? umin + k : 0;
        mouse_layout_t *m = &l[cur];
        if ((u >> 16) == 9 && size == 1 && (v & 2)) {
          const uint32_t b = u & 0xFFFF;
          if (b == 1) { m->buttons = (uint16_t)pos; m->nb_buttons = 1; }
          else if (b <= 5 && m->nb_buttons == b - 1 && b > 1 && pos == (uint32_t)m->buttons + b - 1) m->nb_buttons = (uint8_t)b;
        }
        else if ((v & 6) == 6 && size >= 2 && size <= 16) {   // Variable and relative
          if (u == 0x10030 && !m->x_bits) { m->x = (uint16_t)pos; m->x_bits = (uint8_t)size; }
          if (u == 0x10031 && !m->y_bits) { m->y = (uint16_t)pos; m->y_bits = (uint8_t)size; }
          if (u == 0x10038 && !m->w_bits) { m->w = (uint16_t)pos; m->w_bits = (uint8_t)size; }
        }
      }
      at[cur] = (uint16_t)(at[cur] + size * count);
      break;
    default: break;
    }
    if (!(item & 0x0C)) { nu = 0; umin = umax = 0; }      // A main item ends the local ones
  }
  for (uint8_t k = 0; k < nb; k++) if (l[k].nb_buttons && l[k].x_bits && l[k].y_bits && l[k].w_bits) {
    *out = l[k]; out->id = ids[k]; out->ok = true;
    return true;
  }
  return false;
}

static int32_t field(const uint8_t *r, uint16_t bit, uint8_t bits, bool sign)
{
  uint32_t v = 0;
  for (uint8_t i = 0; i < bits; i++) v |= (uint32_t)((r[(bit + i) >> 3] >> ((bit + i) & 7)) & 1) << i;
  if (sign && (v >> (bits - 1) & 1)) v |= ~0u << bits;
  return (int32_t)v;
}
static int8_t clamp(int32_t v) { return (int8_t)(v > 127 ? 127 : v < -127 ? -127 : v); }

bool mouse_layout_read(const mouse_layout_t *l, const uint8_t *r, uint16_t len, mouse_move_t *m)
{
  memset(m, 0, sizeof *m);
  if (!l->ok) return false;
  if (l->id) { if (!len || r[0] != l->id) return false; r++; len--; }
  const uint32_t bits = (uint32_t)len * 8;
  if ((uint32_t)l->buttons + l->nb_buttons > bits || (uint32_t)l->x + l->x_bits > bits || (uint32_t)l->y + l->y_bits > bits) return false;
  m->buttons = (uint8_t)field(r, l->buttons, l->nb_buttons, false);
  m->x = clamp(field(r, l->x, l->x_bits, true));
  m->y = clamp(field(r, l->y, l->y_bits, true));
  if ((uint32_t)l->w + l->w_bits <= bits) m->wheel = clamp(field(r, l->w, l->w_bits, true));
  return true;
}
