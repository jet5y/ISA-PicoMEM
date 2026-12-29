#if USE_CDROM
/*
Title  : Panasonic MKE CDROM Emulation
Date   : 2024-04-04
Author : Kevin Moonlight <me@yyzkevin.com>

Copyright (C) 2024 Kevin Moonlight

Permission is hereby granted, free of charge, to any person obtaining a copy of
this software and associated documentation files (the "Software"), to deal in
the Software without restriction, including without limitation the rights to
use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
of the Software, and to permit persons to whom the Software is furnished to do
so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

SPDX-License-Identifier: MIT
*/
/*
SB2CD I/O MAP (From SoundBlaster Programmers Guide Page 119)

Base 0x250h     (250h to 255h)
Base 0x260h     (260h to 265h)

Base + 0x0h     CD-ROM Command or Data Register (Read/Write)
Base + 0x1h     CD-ROM Status Register          (Read Only)
Base + 0x2h     CD-ROM Reset Register           (Write Only)
Base + 0x3h     CD-ROM Enable Register          (Write Only)
Base + 0x4h     Mixer Chip Register Address     (Write Only)
Base + 0x5h     Mixer Chip Data                 (Read/Write)

    CDo_command=sbpcd_ioaddr;       250
	CDi_info=sbpcd_ioaddr;          250
	CDi_status=sbpcd_ioaddr+1;      251
	CDo_sel_i_d=sbpcd_ioaddr+1;     251
	CDo_reset=sbpcd_ioaddr+2;       252
	CDo_enable=sbpcd_ioaddr+3;      253

Addresses:
Command (output)    = base
Select  (output)    = base + 1
Reset   (output)    = base + 2
Enable  (output)    = base + 3

Info    (input)     = base
Status  (input)     = base + 1
Data    (input)     = base + 2  (base)
*/
#include "mke.h"
#include "../cdrom/cdrom.h"
#include "../cdrom/cdrom_image_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pico/time.h"

//#define mke_log printf
#define mke_log(fmt, ...)   // Called by the bus core with the CD lock

#define MKE_STATUS_FIFO_SIZE  32
#define MKE_DATA_FIFO_SIZE    4096

typedef struct mke_t {
    bool    tray_open;
    
    uint8_t enable_register;

    uint8_t command_buffer[7];
    uint8_t command_buffer_pending; 

    uint8_t data_select;
    uint8_t errors[8];    

    uint8_t media_selected;//temporary hack


} mke_t;
mke_t mke;


void media_update();

// The last commands of the PC, for the problem report of the web page
#define MKE_LOG 24
static struct { uint32_t us; uint8_t c[7]; } mke_last[MKE_LOG];
static uint32_t mke_last_nb;

static void mke_do_command(uint8_t value) {  
    uint16_t i,len;
    uint8_t x[12];//this is wasteful handling of buffers for compatibility, but will optimize later.
    subchannel_t subc;

    if(mke.command_buffer_pending) {                 
        mke.command_buffer[6-mke.command_buffer_pending+1]=value;
        mke.command_buffer_pending--;        
    }

    if(mke.command_buffer[0] == CMD1_ABORT) {
        mke_log("CMD_ABORT\n");
        cdrom_read_cancel(&cdrom);
        cdrom_fifo_clear(&cdrom.info_fifo);
        mke.command_buffer[0]=0;
        mke.command_buffer_pending=7;
        cdrom_output_status(&cdrom);
    }

    if(!mke.command_buffer_pending && mke.command_buffer[0]) { // We are done and we have a command        
        // The same command sent again and again is written once
        uint32_t ln = mke_last_nb;
        if (!ln || memcmp(mke_last[(ln-1)%MKE_LOG].c,mke.command_buffer,7)) mke_last_nb = ++ln;
        memcpy(mke_last[(ln-1)%MKE_LOG].c,mke.command_buffer,7);
        mke_last[(ln-1)%MKE_LOG].us = time_us_32();
        switch(mke.command_buffer[0]) { 
            case 06: //TRAY OUT
                cdrom_fifo_clear(&cdrom.info_fifo);
                mke_log("[MKE] TRAY OUT\n");
                cdman_unload_image(&cdrom);
                cdrom_output_status(&cdrom);
                mke.tray_open=true;
                break;
            case 07: //TRAY IN
                cdrom_fifo_clear(&cdrom.info_fifo);                
                mke_log("[MKE] TRAY IN\n");
                cdman_reload_image(&cdrom);
                cdrom_output_status(&cdrom);                                
                mke.tray_open=false;
                break;
            case CMD1_READ:                
                cdrom_read_request(&cdrom, mke.command_buffer[1], mke.command_buffer[2], mke.command_buffer[3], mke.command_buffer[6]);
                break;
            case CMD1_READSUBQ:                
                cdrom_get_subq(&cdrom,(uint8_t *)&x);    
                cdrom_fifo_clear(&cdrom.info_fifo);                                                            
                cdrom_fifo_write_multiple(&cdrom.info_fifo, x, 11);
                /*
                for(i=0;i<11;i++) {                
                    cdrom_fifo_write(&cdrom.info_fifo,x[i]);                                
                }
                */
                cdrom_output_status(&cdrom);
                break;
            case CMD1_SETMODE: //Returns 1
                cdrom_fifo_clear(&cdrom.info_fifo);                                                                            
                mke_log("[MKE] SET MODE:");
                for(i=0;i<6;i++) {
                    mke_log("%02x ",mke.command_buffer[i+1]);
                }
                mke_log("\n");                
                cdrom_output_status(&cdrom);
                break;
            case CMD1_GETMODE://6
                mke_log("[MKE] GET MODE\n");
                uint8_t mode[5] = {[1] = 0x08};
                cdrom_fifo_write_multiple(&cdrom.info_fifo, mode, 5);
                cdrom_output_status(&cdrom);
                break;
            case CMD1_PAUSERESUME:                
                cdrom_audio_pause_resume(&cdrom,mke.command_buffer[1] >> 7);
                cdrom_output_status(&cdrom);
                break;
            case CMD1_CAPACITY://6
                mke_log("[MKE] DISK CAPACITY\n");
                cdrom_disc_capacity(&cdrom, (uint8_t *)&x);
                cdrom_fifo_write_multiple(&cdrom.info_fifo, x, 5);
                cdrom_output_status(&cdrom);
                break;
            case CMD1_DISKINFO: //7
                mke_log("[MKE] DISK INFO\n");
                cdrom_disc_info(&cdrom, (uint8_t *)&x);
                cdrom_fifo_write_multiple(&cdrom.info_fifo, x, 6);
                /*
                for(i=0;i<6;i++) {
                    mke_log("%02x ",x[i]);
                    cdrom_fifo_write(&cdrom.info_fifo,x[i]);
                }
                mke_log("\n");
                */
                cdrom_output_status(&cdrom);
                break;
            case CMD1_READTOC:
                cdrom_fifo_clear(&cdrom.info_fifo);
                /*
                mke_log("[MKE] READ TOC:");
                for(i=0;i<6;i++) {
                    mke_log("%02x ",mke.command_buffer[i+1]);
                }
                mke_log(" | ");                                
                */
                cdrom_read_toc(&cdrom,(uint8_t *)&x,mke.command_buffer[2]);                
                cdrom_fifo_write_multiple(&cdrom.info_fifo, x, 8);
                /*
                for(i=0;i<8;i++) {
                    mke_log("%02x ",x[i]);
                    cdrom_fifo_write(&cdrom.info_fifo,x[i]);
                }
                */
                /* mke_log("\n"); */
                cdrom_output_status(&cdrom);
                break;
            case CMD1_PLAY_MSF:
                cdrom_fifo_clear(&cdrom.info_fifo);                                                                                            
                mke_log("PLAY MSF:");  
                for(i=0;i<6;i++) {
                    mke_log("%02x ",mke.command_buffer[i+1]);
                }
                mke_log("\n");                
                cdrom_audio_playmsf(&cdrom,
                    mke.command_buffer[1],
                    mke.command_buffer[2],
                    mke.command_buffer[3],
                    mke.command_buffer[4],
                    mke.command_buffer[5],
                    mke.command_buffer[6]
                );
                cdrom_output_status(&cdrom);
                break;            
            case CMD1_SEEK :
                cdrom_fifo_clear(&cdrom.info_fifo);                                                                                                
                mke_log("[MKE] SEEK MSF:");  //TODO: DOES THIS IMPACT CURRENT PLAY LENGTH?
                for(i=0;i<6;i++) {
                    mke_log("%02x ",mke.command_buffer[i+1]);
                }
                cdrom_seek(&cdrom,mke.command_buffer[1],mke.command_buffer[2],mke.command_buffer[3]);
                cdrom_output_status(&cdrom);
                break;            
            case CMD1_SESSINFO:
                cdrom_fifo_clear(&cdrom.info_fifo);                                                                                                                
                mke_log("[MKE] READ SESSION INFO\n");
                uint8_t session_info[6] = {0};
                cdrom_fifo_write_multiple(&cdrom.info_fifo, session_info, 6);
                cdrom_output_status(&cdrom);
                break;
            case CMD1_READ_UPC:
                cdrom_fifo_clear(&cdrom.info_fifo);
                mke_log("[MKE] READ UPC\n");
                uint8_t upc[8] = {[0] = 80};
                cdrom_fifo_write_multiple(&cdrom.info_fifo, upc, 8);
                cdrom_output_status(&cdrom);
                break;
            case CMD1_READ_ERR:
                cdrom_fifo_clear(&cdrom.info_fifo);                
                mke_log("[MKE] READ ERR\n");                
                cdrom_read_errors(&cdrom,(uint8_t *)x);
                cdrom_fifo_write_multiple(&cdrom.info_fifo, x, 8);
                cdrom_output_status(&cdrom);
                break;        
            case CMD1_READ_VER:
                /*
                SB2CD Expects 12 bytes, but drive only returns 11.
                */
                cdrom_fifo_clear(&cdrom.info_fifo);                
                mke_log("[MKE] READ VER\n");
                uint8_t ver[10] = "CR-5630.75";
                cdrom_fifo_write_multiple(&cdrom.info_fifo, ver, 10);
                cdrom_output_status(&cdrom);
                break;
            case CMD1_STATUS:
                cdrom_fifo_clear(&cdrom.info_fifo);                                
                cdrom_output_status(&cdrom);                
                break;
            case CMD1_RESET:  // No status is sent, the PC asks for it later
                cdrom_read_cancel(&cdrom);
                cdrom_fifo_clear(&cdrom.info_fifo);
                cdrom_stop(&cdrom);
                memset(cdrom.errors,0,sizeof cdrom.errors);
                cdrom_error(&cdrom,0x12);   // Power on or reset : the driver checks that it gets this one
                break;
            case CMD1_LOCK_CTL:
            case CMD1_SPINUP:
                cdrom_fifo_clear(&cdrom.info_fifo);
                cdrom_output_status(&cdrom);
                break;
            default:
                mke_log("[MKE] Unknown Command [%02x]\n",mke.command_buffer[0]);
        }
        mke.command_buffer[0]=0;
    }
    else if(!mke.command_buffer_pending) {//we are done byt not in a command.  should we make sure it is a valid command here?        
        mke.command_buffer[0]=value;
        mke.command_buffer_pending=6;
    }        
}


void MKE_COMMAND(uint8_t value) {
    uint32_t l = cdrom_lock();
    mke_do_command(value);
    cdrom_unlock(l);
}

void MKE_WRITE(uint16_t address, uint8_t value) {    
    if(mke.enable_register && ((address & 0xF) != 3)) {
        //mke_log("Ignore Write Unit %u\n",mke.enable_register);
        return;
    }
    //mke_log("MKE WRITE: %02x => %03x\n",value,address);
    switch(address & 0xF) {
        case 0:
            MKE_COMMAND(value);
            break;
        case 1:            
            mke.data_select=value;
            break;
        case 3:
            mke.enable_register=value;
            // A driver selects the drive before it looks for it : forget a command not complete (something else wrote to
            // the port), or all the next commands are shifted and the drive is never found
            if(mke.command_buffer_pending<7) { mke.command_buffer_pending=0; mke.command_buffer[0]=0; }
            mke.data_select=0;
            break;
        default:
            break;
    }    
}

uint8_t MKE_READ(uint16_t address) {
    uint8_t x;        
    if(mke.enable_register ) {
      //  printf("Ignore Read Unit %u\n",mke.enable_register);
        return 0;
    }    
    switch(address & 0xF) {        
        case 0://Info            
            if(mke.data_select) {                                       
                   return cdrom_fifo_read(&cdrom.data_fifo);
            }
            else {                    
                
                return cdrom_fifo_read(&cdrom.info_fifo);
            }            
            break;
            case 1://Status 
            /*
            1 = Status Change
            2 = Data Ready
            4 = Response Ready
            8 = Attention / Issue ?
            */
            x=0xFF;                        
            //if(cdrom.media_changed) x ^= 1;
            if(cdrom_fifo_level(&cdrom.data_fifo)) x ^= 2;//DATA FIFO
            if(cdrom_fifo_level(&cdrom.info_fifo)) x ^= 4;//STATUS FIFO
            if(cdrom_has_errors(&cdrom)) x ^=8;            
            return x;      
            break;
        case 2://Data
            return cdrom_fifo_read(&cdrom.data_fifo);    
            case 3:
                return mke.enable_register;
                break;
        default:
            /* mke_log("MKE Unknown Read Address: %03x\n",address); */
            break;
    }
    return 0xFF;
}

// unallocate the fifos
void mke_disable() {
    if (cdrom.data_fifo.data) {
        free(cdrom.data_fifo.data);
        cdrom.data_fifo.data=NULL;
    }
    if (cdrom.info_fifo.data) {
        free(cdrom.info_fifo.data);
        cdrom.info_fifo.data=NULL;
    }
// Audio fifo is stored in the cdrom struct.
}

// MKE init is globally allocate fifos and reset the state machine
// Fail if any of the fifo allocations fail.  This is a fatal error.
// The PC restarts : Nothing must stay from the previous session
void mke_restart() {
    uint32_t l = cdrom_lock();
    memset(&mke,0,sizeof mke);
    mke.command_buffer_pending=7;
    cdrom_read_cancel(&cdrom);
    cdrom_fifo_clear(&cdrom.info_fifo);
    cdrom_unlock(l);
}

bool mke_init() {
    cdrom_lock_init();
    cdrom_fifo_init(&cdrom.data_fifo,MKE_DATA_FIFO_SIZE);
    cdrom_fifo_init(&cdrom.info_fifo,MKE_STATUS_FIFO_SIZE);
    if (!cdrom.data_fifo.data || !cdrom.info_fifo.data) {
        mke_log("[MKE] Unable to allocate FIFOs");
        mke_disable();   // Cleanup any allocated FIFOs before returning false
        return false;
    }
#if USE_CD_AUDIO_FIFO
    cdrom_audio_fifo_init(&cdrom);
#endif
    mke_log("[MKE] Init : FIFOS, INFO=%p DATA=%p\n",cdrom.info_fifo,cdrom.data_fifo);

    mke.command_buffer_pending=7;
    cdrom.sound_on=1;
    return true;
}

// Text for the problem report, return its size
int mke_report(char *b, int size) {
    uint32_t now = time_us_32();
    int n = snprintf(b,size,"CD: disc %d, music %d at %lu to %lu, read %lu/%lu sector %u of %u, data %u, answer %u, error %02X\nLast CD commands, seconds ago:\n",
        cdrom.disk_loaded, cdrom.cd_status, (unsigned long)cdrom.seek_pos, (unsigned long)cdrom.cd_end, (unsigned long)cdrom.req_done, (unsigned long)cdrom.req_id,
        cdrom.req_cur, cdrom.req_total, cdrom_fifo_level(&cdrom.data_fifo), cdrom_fifo_level(&cdrom.info_fifo), cdrom.errors[1]);
    uint32_t nb = mke_last_nb;
    for (uint32_t i = nb > MKE_LOG ? nb - MKE_LOG : 0; i < nb && n < size - 48; i++) {
        uint8_t *c = mke_last[i%MKE_LOG].c;
        uint32_t ms = (now - mke_last[i%MKE_LOG].us) / 1000;
        n += snprintf(b+n,size-n,"%lu.%03lu: %02X %02X %02X %02X %02X %02X %02X\n",(unsigned long)(ms/1000),(unsigned long)(ms%1000),c[0],c[1],c[2],c[3],c[4],c[5],c[6]);
    }
    return n;
}

#endif // USE_CDROM
