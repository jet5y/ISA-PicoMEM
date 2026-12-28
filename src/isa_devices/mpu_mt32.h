/* mpu_mt32.h : Play the music written for the Roland MT-32 with a General MIDI sound font
 * The MT-32 custom sounds (SysEx) are not supported : it is only an approximation.
 */
#pragma once
#include <stdint.h>

#define MT32_DRUM_CH    9      // MIDI channel 10
#define MT32_DRUM_KIT   127    // GS drum kit "CM-64/32L" : same notes as the MT-32
#define MT32_BEND_RANGE 12.0f  // Default pitch bend range of the MT-32, in semitones (General MIDI : 2)

// General MIDI program closest to each of the 128 MT-32 default programs (From 0)
static const uint8_t mt32_to_gm[128] = {
//   0    1    2    3    4    5    6    7    8    9    A    B    C    D    E    F
     0,   1,   0,   2,   4,   4,   5,   3,  16,  17,  18,  16,  16,  19,  20,  21,  // 0x Pianos, organs
     6,   6,   6,   7,   7,   7,   8, 112,  62,  62,  63,  63,  38,  38,  39,  39,  // 1x Harpsichords, clavi, synth brass and bass
    88,  95,  52,  98,  97,  99,  14,  54, 102,  96,  53, 102,  81, 100,  14,  80,  // 2x Synth
    48,  48,  49,  45,  40,  40,  42,  42,  43,  46,  45,  24,  25,  28,  27, 104,  // 3x Strings, harps, guitars, sitar
    32,  32,  34,  33,  36,  37,  35,  35,  73,  73,  72,  72,  74,  75,  64,  65,  // 4x Basses, flutes, saxes
    66,  67,  71,  71,  68,  69,  70,  22,  56,  59,  57,  57,  60,  60,  58,  61,  // 5x Reeds, brass
    61,  11,  11,  98,  14,   9,  14,  13,  12, 107, 107,  77,  78,  78,  76,  76,  // 6x Bells, mallets, ethnic
    47, 117, 118, 118, 118, 116, 115, 119, 115, 112,  55, 124, 123,   0,  14, 117   // 7x Percussion, effects
};

// The sounds of the font don't have the balance of the MT-32 : volume of the programs, tuned with Monkey Island
#define MT32_DRUM_GAIN 0.65f
static inline float mt32_program_gain(uint8_t program)
{
    switch (program & 0x7F) {
        case 9:   return 1.4f;             // Elec Org 2
        case 32:  return 1.4f;             // Fantasy
        case 64:
        case 65:  return 0.85f;            // Acou Bass 1 and 2
        case 77:  return 0.7f;             // Pan Pipes
        case 103: return 2.0f;             // Xylophone
        case 104: return 1.5f;             // Marimba
        case 110: return 2.0f;             // Bottleblow
    }
    return 1.0f;
}

// MT-32 programs of the channels 2 to 9 at power on
static const uint8_t mt32_default_program[8] = { 68, 48, 95, 78, 41, 3, 110, 122 };

// Change a MT-32 message (Status + 2 data) to its General MIDI equivalent. Return false to ignore it
static inline bool mt32_translate(uint8_t *msg)
{
    switch (msg[0] & 0xF0) {
        case 0xC0:
            if ((msg[0] & 0x0F) == MT32_DRUM_CH) return false;    // Only one drum kit
            msg[1] = mt32_to_gm[msg[1] & 0x7F];
            break;
        case 0xB0:
            switch (msg[1]) {
                case 0: case 32: case 6: case 38: case 100: case 101: return false;   // Bank, RPN : Not in the MT-32
                case 10: msg[2] = 127 - (msg[2] & 0x7F); break;                       // Left and right are inverted
            }
            break;
    }
    return true;
}
