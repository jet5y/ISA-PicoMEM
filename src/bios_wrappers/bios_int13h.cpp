#include "bios_int13h.h"
#include <string.h>
#include "hardware/sync.h"

#include "pico/stdlib.h"
#include "pm_debug.h"
#include "pm_defines.h"
#include "pm_gvars.h"
#include "pmdev.h"
#include "pm_pccmd.h"
#include "pm_libs/pm_libs.h"
#include "bios_disk.h"

extern "C" void sd_stream_begin(void);  // sd_card_spi.c
extern "C" int  sd_stream_end(void);

extern volatile uint8_t PM_Status;
extern uint8_t PM_Int13h_LEDCount;
extern uint32_t PM_DiskLED_LastUs;
uint32_t PM_Int13h_Nb=0, PM_Int13h_MaxUs=0;   // For the problem report of the web page
uint64_t PM_Int13h_TotalUs=0;
/*
// INT 13h disk services receive the BIOS register image through PM_DP_RAM.
// PM_EnableSD() may temporarily disable PSRAM while the image is accessed.
// PM_Int13h_LEDCount and PM_DiskLED_LastUs keep the disk activity indicator
// alive across a burst of BIOS disk calls.
*/

// The shared drive (PMDFS) uses the disk buffer for its requests and answers. A disk cache (SMARTDRV) writes to C:
// from an interrupt, also when PMDFS prepares a request or reads an answer : the buffer must be given back unchanged,
// if not the request has a wrong handle or offset (COPY from the shared drive stopped after 64 KB)
#define INT13_BUFFER 1024u        // Two sectors, one is copied by the PC and the other one is used by the SD
static uint32_t buffer_before[INT13_BUFFER / 4];

void bios_int13h_execute()
{
  BV_PCCMD_SOURCE = 1;
  memcpy(buffer_before, (const void *)PM_PTR_DISKBUFFER, INT13_BUFFER);
  const uint32_t start_us = time_us_32();
/*     if (BV_PCCMD_SOURCE!=0)  // If the PC Command is running
        {
          // PM_ERROR("[DSK] Int13h: PC Command already running ! (%d)\n",BV_PCCMD_SOURCE);
          reg_ah=4;     // Return error 4
          reg_al=0xFF;
          reg_flagl=1;  // Set Carry (Bit 0)
          PM_Status=STAT_READY;
          return;
         }
*/
  if (PM_EnableSD()) {

  // Mark disk activity and blink the LED only after several consecutive calls.
  PM_DiskLED_LastUs = time_us_32();   // mark last disk access (for idle-off)
  if (PM_Int13h_LEDCount++ == 3) {
  pm_led(1);  // Don't blink the LED all the time
#if BOARD_WM10
  screenpad_set_led(true);   // mirror disk activity on screenpad P7 LED
#endif
  }

    // Read/Write of more than one sector : Use one SD command for all the sectors
    bool stream = ((reg_ah == 0x02) || (reg_ah == 0x03)) && (reg_al > 1);
    if (stream) sd_stream_begin();
    INT13_DiskHandler();
    // The end of the write is checked here : Never report Ok to the PC before
    if (stream && (sd_stream_end() != 0) && !(reg_flagl & 1)) {
      reg_ah = 4;
      reg_flagl |= 1;  // Set Carry (Bit 0)
    }
  } else {
    reg_ah = 4;
    reg_al = 0xFF;
    reg_flagl = 1;
  }

  // Turn the LED off at the end of the access burst.
  if (PM_Int13h_LEDCount == 6) {
  pm_led(0);
#if BOARD_WM10
  screenpad_set_led(false);  // disk activity done -> screenpad P7 LED off
#endif
  PM_Int13h_LEDCount = 0;
  }  

  PM_PICO_EnablePSRAM();
  const uint32_t t_us = time_us_32() - start_us;
  PM_Int13h_Nb++;
  PM_Int13h_TotalUs += t_us;
  if (t_us > PM_Int13h_MaxUs) PM_Int13h_MaxUs = t_us;
  if (PCCR_PCSTATE == PCC_PCS_INPROGRESS) PC_Wait_CMD_End_Timeout(100000);    // After an error, the last copy can be in progress
  memcpy((void *)PM_PTR_DISKBUFFER, buffer_before, INT13_BUFFER);
  __dmb();
  PC_End();
  BV_PCCMD_SOURCE = 0;

  if (PM_Status == STAT_CMDINPROGRESS) PM_Status = STAT_READY;
}
