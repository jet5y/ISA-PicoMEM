/* mpu_reverb.h : Small room reverb for the MT-32 mode. Integers only, 8 KB of RAM, runs at half of the sample rate */
#pragma once
#include <stdint.h>
#include <string.h>
#define RV_C0 709
#define RV_C1 811
#define RV_C2 907
#define RV_C3 1013
#define RV_A0 211
#define RV_A1 83
typedef struct { int16_t c0[RV_C0],c1[RV_C1],c2[RV_C2],c3[RV_C3],a0[2][RV_A0],a1[2][RV_A1]; int32_t lp[4]; uint16_t p[8]; } mpu_reverb_t;
static inline int16_t rv_sat(int32_t x){ return (int16_t)(x>32767?32767:x<-32768?-32768:x); }
static inline int32_t rv_comb(int16_t *b,uint16_t *p,int len,int32_t *lp,int32_t in,int fb){
    int32_t o=b[*p]; *lp+=((o-*lp)*170)/256;                 // The high notes stop first
    b[*p]=rv_sat(in+*lp*fb/256); if(++*p>=len)*p=0; return o; }
static inline int32_t rv_allp(int16_t *b,uint16_t *p,int len,int32_t in){
    int32_t o=b[*p]; int32_t v=in+o/2; b[*p]=rv_sat(v); if(++*p>=len)*p=0; return o-v/2; }
// in : left + right. out : to add to the left and right
static inline void mpu_reverb(mpu_reverb_t *r,int32_t in,int fb,int32_t *l,int32_t *rr){
    in/=8;
    int32_t a=rv_comb(r->c0,&r->p[0],RV_C0,&r->lp[0],in,fb), b=rv_comb(r->c1,&r->p[1],RV_C1,&r->lp[1],in,fb),
            c=rv_comb(r->c2,&r->p[2],RV_C2,&r->lp[2],in,fb), d=rv_comb(r->c3,&r->p[3],RV_C3,&r->lp[3],in,fb);
    *l =rv_allp(r->a1[0],&r->p[5],RV_A1,rv_allp(r->a0[0],&r->p[4],RV_A0,a+b+c+d));
    *rr=rv_allp(r->a1[1],&r->p[7],RV_A1,rv_allp(r->a0[1],&r->p[6],RV_A0,a-b+c-d)); }

#define RV_FEEDBACK 205        // /256
#define RV_WET      150        // /256
// Add the reverb to stereo 16 bit samples. frames : multiple of 2. prev : last value added to the left and right
static inline void mpu_reverb_block(mpu_reverb_t *r, int16_t *b, int frames, int32_t prev[2])
{
    for (; frames > 0; frames -= 2, b += 4) {
        int32_t l, rr;
        mpu_reverb(r, ((int32_t)b[0] + b[1] + b[2] + b[3]) / 2, RV_FEEDBACK, &l, &rr);
        l = l * RV_WET / 256; rr = rr * RV_WET / 256;
        b[0] = rv_sat(b[0] + (prev[0] + l) / 2);  b[1] = rv_sat(b[1] + (prev[1] + rr) / 2);
        b[2] = rv_sat(b[2] + l);                  b[3] = rv_sat(b[3] + rr);
        prev[0] = l; prev[1] = rr;
    }
}
