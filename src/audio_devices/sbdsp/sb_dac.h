/* Sound Blaster direct mode (DSP command 10h) : the program sends each sample itself, at its own rate.
 *
 * The time of each sample is recorded, and the mixer plays them with the same times, 12 ms later.
 * An output sample is the mean of the DAC level during its time.
 * Same principle as the ts_dac of PicoMemBlaster, by HitoriSensei.
 */
#pragma once
#include <stdint.h>
#include "pico/stdlib.h"
#include "hardware/sync.h"

#define SBD_RING  512                    // Power of 2 : 22 ms at 23 kHz
#define SBD_LATE  12000                  // us. More than the audio output queue (5 * 64 samples)
#define SBD_STOP  200000                 // us without sample : back to the silence

static uint32_t sbd_ts[SBD_RING];
static uint8_t  sbd_val[SBD_RING];
static volatile uint32_t sbd_head=0;     // Only changed by the ISA side
static uint32_t sbd_tail=0, sbd_last=0;  // The others : only for the mixer
static uint64_t sbd_cur=0;               // Time of the next output sample, us * 65536
static bool     sbd_on=false;
static uint8_t  sbd_hold=0;
static int32_t  sbd_level=0;             // -128 to 127

static __force_inline void sb_dac_write(uint8_t v)
{
  const uint32_t h=sbd_head;
  sbd_ts[h&(SBD_RING-1)]=time_us_32();
  sbd_val[h&(SBD_RING-1)]=v;
  __dmb();
  sbd_head=h+1;
}

static __force_inline void sbd_next(void)
{
  sbd_level=(int32_t)sbd_val[sbd_tail&(SBD_RING-1)]-128;
  sbd_last=sbd_ts[sbd_tail&(SBD_RING-1)];
  sbd_tail++;
}

static void __not_in_flash_func(sb_dac_render)(int16_t *buff,uint32_t samples,bool mute)
{
  const uint32_t head=sbd_head;
  __dmb();
  if (!sbd_on && sbd_tail==head) return;
  const uint32_t step=(uint32_t)((1000000ull<<16)/PM_AUDIO_FREQUENCY), now=time_us_32();
  if (head-sbd_tail>SBD_RING-8) sbd_tail=head-(SBD_RING-8);            // Too late for these ones. 8 : being written now
  if (!sbd_on)
    {
      while (sbd_tail!=head && (int32_t)(now-sbd_ts[sbd_tail&(SBD_RING-1)])>2*SBD_LATE) sbd_tail++;
      if (sbd_tail==head) return;
      sbd_on=true; sbd_level=0; sbd_hold=0;
      sbd_last=now-SBD_LATE;
      sbd_cur=(uint64_t)(now-SBD_LATE)<<16;
    }
  const int32_t lag=(int32_t)(now-(uint32_t)(sbd_cur>>16));
  if (lag<(int32_t)(((uint64_t)samples*step)>>16) || lag>SBD_LATE+25000)   // The mixer was stopped : start again from here
    {
      const uint32_t t=now-SBD_LATE;
      sbd_cur=(uint64_t)t<<16;
      while (sbd_tail!=head && (int32_t)(sbd_ts[sbd_tail&(SBD_RING-1)]-t)<=0) sbd_next();
    }
  for (uint32_t sn=0;sn<samples*2;sn+=2)
    {
      uint32_t t=(uint32_t)(sbd_cur>>8);              // us * 256
      sbd_cur+=step;
      const uint32_t end=(uint32_t)(sbd_cur>>8), all=end-t;
      int32_t sum=0;
      while (sbd_tail!=head)
        {
          const uint32_t w=sbd_ts[sbd_tail&(SBD_RING-1)]<<8;
          if ((int32_t)(w-end)>=0) break;
          if ((int32_t)(w-t)>0) { sum+=sbd_level*(int32_t)(w-t); t=w; }
          sbd_next();
          sbd_hold=0;
        }
      sum+=sbd_level*(int32_t)(end-t);
      if (sbd_tail==head && (int32_t)((uint32_t)(sbd_cur>>16)-sbd_last)>SBD_STOP && (++sbd_hold&15)==0)
        {
          if (sbd_level>0) sbd_level--; else if (sbd_level<0) sbd_level++; else sbd_on=false;   // Slowly : no click
        }
      if (mute) continue;
      const int32_t o=sum*64/(int32_t)all, l=buff[sn]+o, r=buff[sn+1]+o;
      buff[sn]  =(int16_t)(l>32767 ? 32767 : l<-32768 ? -32768 : l);
      buff[sn+1]=(int16_t)(r>32767 ? 32767 : r<-32768 ? -32768 : r);
      if (!sbd_on) return;
    }
}
