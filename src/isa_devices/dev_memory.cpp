/* Copyright (C) 2023 Freddy VETELE

This program is free software; you can redistribute it and/or
modify it under the terms of the GNU General Public License
as published by the Free Software Foundation; either version 2
of the License, or (at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along with this program. 
If not, see <https://www.gnu.org/licenses/>.
*/

/* pm_memory.cpp : RAM/ROM emulation Code
 */ 

#include <stdio.h>
#include "pico/stdlib.h"
#include "../pm_debug.h"
#include "../pm_gvars.h"
#include "pm_defines.h"
#include "../pm_cmd.h"    //PM_Config Definition 
#include "dev_memory.h"
#include "dev_ltemm.h"
#include "dev_picomem_io.h"
#include "pm_board.h"       // PicoMEM Board Definitions (GPIO, PSRAM...)

#include <string.h>

volatile uint16_t PM_BIOSADDRESS=0;

uint8_t rom_nb=0;  // Number of ROM loaded

// Debug
void display_memmap()
{
PM_INFO("\nBIOS MP        :");
for (int i=0;i<64;i++) PM_INFO("%d ",PM_Config->MEM_Map[i]); 
}

void display_memindex()
{
PM_INFO("\nMEM I (W  Mask):");
for (int i=0;i<128;i++) PM_INFO("%d ",MEM_Index_T[i]);
PM_INFO("\nMEM T (No Mask):");
for (int i=0;i<128;i++) PM_INFO("%d ",GetMEMType(i<<13));
PM_INFO("\n");
}

void dev_memory_init(uint32_t biosaddr)
{

for (int i=0;i<MEM_T_Size;i++) 
    {
      MEM_Index_T[i]=MEM_I_NULL;
      MEM_Type_T[i]=MEM_NULL;
    }
}

// To use for MEM_RAM and MEM_DISK MI_Type is ignored
// Return :
// 1: PC Address already in use
// 2: No Memory index available
uint8_t dev_memory_install(uint8_t MEM_Type, uint32_t Pico_Offset)
{
bool found=false;
uint8_t index;
uint8_t mem_index;  // Index value to use

PM_INFO("dev_memory_install(%d,%x);\n",MEM_Type,Pico_Offset);

switch(MEM_Type)
      {
       case MEM_RAM:         // RAM No Wait State  128Kb Maximum
               mem_index=MEM_RAM;
               RAM_InitialAddress=0;
               int InitialIndex;
                if (BV_TdyRAM==0)   // IF Tandy RAM <>0 PMRAM is already used
                 for (int i=0;i<64;i++)  
                   { 
                    if ((BV_PC_Model!=0)&&(i<0x0A*4)) continue;  
                    uint32_t MEM_Addr=i<<14;  // Shift 14 for 16Kb Block         
                    if (PM_Config->MEM_Map[i]==MEM_RAM)
                       {
                        if (RAM_InitialAddress==0) 
                           {
                            RAM_InitialAddress=i<<14;
                            RAM_Offset_Table[mem_index]=&PM_Memory[-RAM_InitialAddress];
                            PM_INFO("RAM_Offset_Table[mem_index] %x\n",RAM_Offset_Table[mem_index]);                             
                            InitialIndex=i;
                           }
                        if ((i-InitialIndex)<MAX_PMRAM)
                           {
                            SetMEMType(MEM_Addr,MEM_RAM,MEM_S_16k);     // Define a 16Kb RAM Block Type
                            SetMEMIndex(MEM_Addr,mem_index,MEM_S_16k);  // Define a 16Kb RAM Block Index
                           }
                       }
                   }
               break;
       case MEM_DISK:               //  RAM No Wait State, 16Kb
               mem_index=MEM_DISK;  // Already defined somewhere else
               break;
       case MEM_PSRAM:              // RAM With Wait State any address possible (1Mb)
            //   mem_index=MEM_PSRAM;
#if USE_RP2350_PSRAM   // Define also the memory Address for this Index
               RAM_Offset_Table[MEM_PSRAM]=(uint8_t *) (PSRAM_RAM_START);
#endif
               for (int i=0;i<64;i++)
                        { 
                        if ((BV_PC_Model!=0)&&(i<0x0A*4)) continue;  // Skip conv memory add if Tandy (Done by BIOS)
                        uint32_t MEM_Addr=i<<14;  // Shift 14 for 16Kb Block         
                        if ((PM_Config->MEM_Map[i]==MEM_PSRAM)) 
                         {
                          SetMEMType(MEM_Addr,MEM_PSRAM,MEM_S_16k);   // Define a 16Kb RAM Block Type
                          SetMEMIndex(MEM_Addr,MEM_PSRAM,MEM_S_16k);  // Define a 16Kb RAM Block Index
#if !USE_RP2350_PSRAM   // Define also the memory Address for this Index                          
                          BV_SPIPSRAM=1;                              // Tell that SPI PSRAM is used
                          BV_Int13hCLI=1;                             // Block interrupt during Int13h
#endif                          
                         }
                        }
               break;
       default :
               return 1;
               break;                 
       }
return 0;
}

// ** Map RAM in the 8Kb left free after the PicoMEM BIOS **
// The BIOS use 16Kb of ROM + 8Kb of RAM (BIOS variables and Disk buffer), but the BIOS
// Memory MAP (16Kb granularity) reserve 2 full blocks, so 8Kb are lost :
//   BIOS @C800 > ROM C8000-CBFFF, RAM CC000-CDFFF, Free CE000-CFFFF
//   BIOS @D000 > ROM D0000-D3FFF, RAM D4000-D5FFF, Free D6000-D7FFF
// The ISA bus code already use 8Kb blocks (MEM_Type_T / MEM_Index_T), so this 8Kb can be emulated.
// Written by fondow (PicoMEM Discord). Enabled in the Memory page of the setup. Must be called after the RAM/PSRAM/EMS install.
// Return the Memory type used (MEM_RAM or MEM_PSRAM), MEM_NULL if nothing done.
uint8_t dev_memory_fill_bios_hole()
{
 if (PM_Config->BiosUMB!=1 || (PM_BIOSADDRESS==0)) return MEM_NULL;

 uint32_t hole=((uint32_t)PM_BIOSADDRESS<<4)+0x6000;            // First byte after the BIOS RAM

 if ((hole&0x3FFF)!=0x2000) return MEM_NULL;                      // The BIOS RAM must end in the middle of a 16Kb block
 if (hole>=0xF0000) return MEM_NULL;                              // Never in the System BIOS segment
 if (GetMEMType(hole-MEM_BlockSize)!=MEM_DISK) return MEM_NULL;   // The previous 8Kb must be the PicoMEM BIOS RAM
 if (GetMEMType(hole)!=MEM_NULL)                                  // Already used (EMS, ROM...)
    {
     PM_INFO("BIOS hole @%x already used (%d)\n",hole,GetMEMType(hole));
     return MEM_NULL;
    }

 uint8_t mtype=MEM_NULL;

#if MAX_PMRAM>0
 // 1- Pico internal RAM ("Fast RAM", no Wait State)
 //    PMRAM is a linear window : PC @ RAM_InitialAddress -> PM_Memory[0], size MAX_PMRAM*16Kb
 //    RAM_Offset_Table[MEM_RAM] and RAM_InitialAddress must stay coherent (Used by the Disk code)
 const uint32_t pm_size=16*1024*MAX_PMRAM;
 uint32_t ram_max=0;                                              // End of the PC range emulated with PMRAM
 for (uint32_t a=0;a<1024*1024;a+=MEM_BlockSize)
     if (GetMEMType(a)==MEM_RAM) ram_max=a+MEM_BlockSize;

 if (ram_max==0)                                                  // No PMRAM used : Start the window at the hole
    {
     RAM_InitialAddress=hole;
     RAM_Offset_Table[MEM_RAM]=&PM_Memory[-hole];
     mtype=MEM_RAM;
    }
 else if ((hole>=RAM_InitialAddress)&&((hole+MEM_BlockSize)<=(RAM_InitialAddress+pm_size)))
    {
     mtype=MEM_RAM;                                               // Already inside the PMRAM window
    }
 else if ((hole<RAM_InitialAddress)&&(BV_TdyRAM==0)&&(BV_PC_Model==0)&&((ram_max-hole)<=pm_size))
    {                                                             // Move the window down by 8Kb (Done before the boot,
     RAM_InitialAddress=hole;                                     // the emulated RAM content does not matter yet)
     RAM_Offset_Table[MEM_RAM]=&PM_Memory[-hole];
     mtype=MEM_RAM;
    }
#endif

 // 2- PSRAM (Wait State), if the PMRAM can't be used
 if ((mtype==MEM_NULL)&&(BV_PSRAMInit!=0)&&(BV_PSRAMInit<INIT_SKIPPED))   // BV_PSRAMInit : PSRAM size in Mb or error code
    {
#if USE_RP2350_PSRAM
     RAM_Offset_Table[MEM_PSRAM]=(uint8_t *) (PSRAM_RAM_START);   // PSRAM is mapped 1:1 with the PC address
     mtype=MEM_PSRAM;
#elif USE_SPI_PSRAM
     BV_SPIPSRAM=1;                                               // Tell that SPI PSRAM is used
     BV_Int13hCLI=1;                                              // Block interrupt during Int13h
     mtype=MEM_PSRAM;
#endif
    }

 if (mtype==MEM_NULL)
    {
     PM_INFO("BIOS hole @%x : No RAM available\n",hole);
     return MEM_NULL;
    }

 // Clear the 8Kb before mapping it : an old 55AA must never be seen as an option ROM
 // (Not done for the SPI PSRAM : Core 1 may use the SPI bus at the same time)
 if (mtype==MEM_RAM) memset((void *) &RAM_Offset_Table[MEM_RAM][hole],0,MEM_BlockSize);
#if USE_RP2350_PSRAM
 else memset((void *) &RAM_Offset_Table[MEM_PSRAM][hole],0,MEM_BlockSize);
#endif

 SetMEMType(hole,mtype,1);                                        // 1 block of 8Kb
 SetMEMIndex(hole,mtype,1);

 PM_INFO("BIOS hole @%x : 8Kb of %s\n",hole,(mtype==MEM_RAM) ? "PMRAM" : "PSRAM");
 return mtype;
}

// Install all the RAM defined in the Memory MAP
void dev_memory_install_all()
{

  PM_INFO("PC RAM: %dKb\n",PC_MEM+256*PC_MEM_H);
  // 1- Remove all emulated RAM
  dev_memory_remove_ram();

  // 2- Initialize the EMS Port and RAM

  DelPortType(DEV_LTEMS);
  dev_ems_install(EMS_Port_List[PM_Config->EMS_Port]<<3,EMS_Addr_List[PM_Config->EMS_Addr]<<14);

    // 3- Configure the RAM and PSRAM
  dev_memory_install(MEM_RAM,0);
  dev_memory_install(MEM_DISK,0);
  dev_memory_install(MEM_PSRAM,0);

  // 4- Add the 8Kb left free after the PicoMEM BIOS RAM
  dev_memory_fill_bios_hole();

#if PM_PRINTF
  PM_INFO("Mem Type: ");
  for (int i=0;i<MEM_T_Size;i++)
        { if (i==10*8) PM_INFO("- "); 
          PM_INFO("%d ",MEM_Type_T[i]);
        }  
#endif

  PM_INFO ("\n   !! BV_SPIPSRAM=%d\n",BV_SPIPSRAM);
}

bool dev_rom_add(uint32_t address, uint8_t size_kb, uint8_t *data)
{
  uint32_t final_address=address<<4;
  if (rom_nb>=MAX_ROM) return false;  // Max number of ROM loaded
  if (GetMEMType(final_address)!=MEM_NULL) return false;        // Address already in use
  if (address<0xC000) return false;  // ROM Address must be >= 0xC000
  if (size_kb>32) return false;      // ROM Size must be <= 32Kb
  if (size_kb==0) return false;      // ROM Size must be > 0Kb
  if (size_kb<4) size_kb=4;          // Minimum size is 4Kb
  rom_nb++;

  PM_INFO("dev_rom_add: %dKb @%x\n",size_kb,address);

//  return true;

  RAM_Offset_Table[MEM_ROM+rom_nb-1]=(uint8_t *) (data-final_address);  // Define the ROM Offset Table
  SetMEMType(final_address,MEM_ROM+rom_nb-1,size_kb/4);        // Define a ROM Block Type
  SetMEMIndex(final_address,MEM_ROM+rom_nb-1,size_kb/4);       // Define a ROM Block Index

  display_memindex();

  return true;
}

// Remove all the Emulated RAM (PSRAM, RAM, EMS)
void dev_memory_remove_ram()
{
 int Addr=0;
 uint8_t MT;
// PM_INFO("dev_memory_remove_ram");
  do
 {
//  PM_INFO("@%x, ",Addr);
  if ((BV_PC_Model!=0)&&(Addr<640*1024)) 
    { 
//      PM_INFO("Sk ");
      Addr+=4096;
      continue;  // Skiv Conv memory emulation removal if Tandy
    }
  MT=GetMEMType(Addr);
  if ((MT==MEM_PSRAM)||(MT==MEM_RAM)||(MT==MEM_EMS))
     {
//       PM_INFO("Clean 4Kb");
       SetMEMType(Addr,MEM_NULL,1);
       SetMEMIndex(Addr,MEM_I_NULL,1);
     }
  Addr+=4096;
 } while (Addr<1024*1024);

}

// Remove one type of Emulated RAM/ROM
void dev_memorytype_remove(uint8_t type)  // Used only for BIOS and disk for the moment, so no Tandy Code needed
{
 for (int i=0;i<MEM_T_Size;i++)
     { 
//       if ((BV_PC_Model!=0)&&(i<10*8)) continue;  // Skiv Conv memory emulation removal if Tandy (8k block)
       if (MEM_Type_T[i]==type)
           {
             MEM_Index_T[i]=MEM_I_NULL;
             MEM_Type_T[i]=MEM_NULL;
            }
      }
}

