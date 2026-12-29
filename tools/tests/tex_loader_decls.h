#pragma once
#include <stdint.h>
#include <string.h>
typedef float v4f __attribute__((vector_size(16)));
typedef struct { uint64_t rax, rdx; } wn_ret_rax_rdx; typedef struct { uint64_t rdx; } wn_ret_rdx;
#define WN_FN
extern uint8_t cfg[64]; uint64_t S(uint64_t);
static inline uint64_t LD64(uint64_t a){uint64_t v;memcpy(&v,(void*)a,8);return v;} static inline uint32_t LD32(uint64_t a){uint32_t v;memcpy(&v,(void*)a,4);return v;}
static inline void ST64(uint64_t a,uint64_t v){memcpy((void*)a,&v,8);} static inline void ST32(uint64_t a,uint32_t v){memcpy((void*)a,&v,4);} static inline void ST8(uint64_t a,uint8_t v){*(uint8_t*)a=v;}
void f_eb9c70(uint64_t,uint64_t,uint64_t,uint64_t); void f_eb9cb0(uint64_t,uint64_t,uint64_t,uint64_t);
wn_ret_rax_rdx f_ebc740(uint64_t,uint64_t,uint64_t), f_debb00(uint64_t,uint64_t);
void f_e68100(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,v4f,v4f,v4f,v4f,v4f,v4f,v4f,v4f);
