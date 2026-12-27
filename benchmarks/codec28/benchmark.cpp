#include "codec.h"
#include <string.h>
#ifdef __AVR__
#include <avr/io.h>
#else
#include <chrono>
#include <stdio.h>
#endif

// Separate buffer for mutable decode input. Copies and fixture preparation are
// excluded from codec timing. No files, hardware I/O or communications.
static uint8_t encoded[capacity], input[capacity];
constexpr unsigned rounds =
#ifdef ROUNDS
    ROUNDS;
#elif defined(__AVR__)
    2048;
#else
    30000;
#endif

extern "C" {
volatile uint8_t phase=0, shape_id=0, finished=0, failed=0;
volatile uint16_t payload_length=0;
volatile uint16_t heap_calls=0;
volatile uint32_t wire_digest=2166136261u;
#ifdef __AVR__
void* __real_malloc(size_t);
void* __real_calloc(size_t,size_t);
void* __real_realloc(void*,size_t);
void __real_free(void*);
void* __wrap_malloc(size_t n){++heap_calls;return __real_malloc(n);}
void* __wrap_calloc(size_t n,size_t s){++heap_calls;return __real_calloc(n,s);}
void* __wrap_realloc(void* p,size_t n){++heap_calls;return __real_realloc(p,n);}
void __wrap_free(void* p){++heap_calls;__real_free(p);}
#endif
}

// Ordinary numerical fixtures; no control dispatch. Vary values to prevent the
// compiler from optimizing a constant round-trip away.
static Record fixture(Shape s,unsigned i) {
    Record r{};r.tag='a'+i%26;
    static const uint8_t kinds[]={100,21,5,120,7,0}; r.kind=kinds[s];
    r.a=uint8_t(i%256);
    r.b=int16_t(i%256);r.c=uint8_t(255-i%256);r.d=uint8_t(i%256);
    if(s==SCALAR)r.a=1+i%2;
    if(s==PAIR){r.a=1+i%3;r.b=int16_t(i%361)-180;}
    if(s==QUAD){r.b=i%3;r.d=(i+1)%3;}
    if(s==TIMED)r.duration=uint32_t(i)*100001u+12345u;
    if(s==READING)r.value=uint16_t(i%1024);
    return r;
}
static bool equal(Shape s,const Record& r,const Record& v){
    if(r.tag!=v.tag)return false;
    if(s==READING)return r.value==v.value;
    if(r.kind!=v.kind)return false;
    if(s>=SCALAR && r.a!=v.a)return false;
    if(s>=PAIR && r.b!=v.b)return false;
    if(s>=QUAD && (r.c!=v.c || r.d!=v.d))return false;
    return s!=TIMED || r.duration==v.duration;
}
int main(){
#ifndef __AVR__
    using Clock=std::chrono::steady_clock;
    uint64_t times[SHAPE_COUNT][2]={};
    uint64_t bytes[SHAPE_COUNT]={};
#endif
    for(unsigned i=0;i<rounds;i++){
        for(uint8_t sid=0;sid<SHAPE_COUNT;sid++){
            Shape s=static_cast<Shape>(sid);shape_id=sid;
            Record src=fixture(s,i),dst{};
            memset(encoded,0,capacity);memset(input,0,capacity);
#ifndef __AVR__
            auto a=Clock::now();
#endif
            phase=1;size_t n=encode(s,src,encoded);phase=0;
#ifndef __AVR__
            auto b=Clock::now();
            times[sid][0]+=std::chrono::duration_cast<std::chrono::nanoseconds>(b-a).count();
            bytes[sid]+=n;
#endif
            if(!n || n>=capacity){failed=1;break;}
            payload_length=uint16_t(n);
            memcpy(input,encoded,n);
            uint32_t digest=wire_digest;
            for(size_t k=0;k<n;k++)digest=(digest^encoded[k])*16777619u;
            wire_digest=digest;
#ifndef __AVR__
            a=Clock::now();
#endif
            phase=2;bool ok=decode(s,input,n,dst);phase=0;
#ifndef __AVR__
            b=Clock::now();
            times[sid][1]+=std::chrono::duration_cast<std::chrono::nanoseconds>(b-a).count();
#endif
            if(!ok||!equal(s,src,dst)){failed=1;break;}
        }
        if(failed)break;
    }
    if(heap_calls)failed=1;
    finished=1;
#ifdef __AVR__
    for(;;){} // the offline simulator stops when it observes finished
#else
    if(failed){fprintf(stderr,"round-trip failure\n");return 1;}
    printf("shape,roundtrips,payload_mean_B,encode_mean_ns,decode_mean_ns\n");
    for(uint8_t s=0;s<SHAPE_COUNT;s++)
        printf("%u,%u,%.3f,%.1f,%.1f\n",s,rounds,double(bytes[s])/rounds,
               double(times[s][0])/rounds,double(times[s][1])/rounds);
    printf("wire_digest=%08lx\n",static_cast<unsigned long>(wire_digest));
    return 0;
#endif
}
