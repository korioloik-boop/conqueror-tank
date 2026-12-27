// CPU-only observer for the isolated codec ELF. No peripherals or UART.
#include <simavr/sim_avr.h>
#include <simavr/sim_elf.h>
#include <stdint.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { SHAPES=6 };
struct stats { uint64_t cycles; uint32_t count; uint16_t peak, extra; };
static uint16_t address(const elf_firmware_t* fw,const char* name) {
    for(uint32_t i=0;i<fw->symbolcount;i++) {
        const avr_symbol_t* s=fw->symbol[i];
        if(!strcmp(s->symbol,name) && s->addr>=0x800000 && s->addr<0x801000)
            return s->addr-0x800000;
    }
    fprintf(stderr,"missing SRAM symbol %s\n",name);exit(2);
}
static uint16_t load16(const avr_t* a,uint16_t p) {
    return a->data[p]|((uint16_t)a->data[p+1]<<8);
}
int main(int argc,char** argv){
    if(argc!=3){fprintf(stderr,"usage: %s codec.elf rounds-per-shape\n",argv[0]);return 2;}
    const unsigned long rounds=strtoul(argv[2],NULL,10);
    if(!rounds || rounds>65534)return 2;
    const uint64_t budget=UINT64_C(1000000)+rounds*UINT64_C(500000);
    elf_firmware_t fw={0};
    if(elf_read_firmware(argv[1],&fw)<0)return 2;
    uint16_t phase=address(&fw,"phase"), shape=address(&fw,"shape_id");
    uint16_t done=address(&fw,"finished"), failed=address(&fw,"failed");
    uint16_t size=address(&fw,"payload_length"), alloc=address(&fw,"heap_calls");
    uint16_t digest=address(&fw,"wire_digest");
    avr_t* a=avr_make_mcu_by_name("atmega328p");if(!a)return 2;
    avr_init(a);avr_load_firmware(a,&fw);a->frequency=16000000;
    struct stats data[SHAPES][2]={0};
    uint64_t payload[SHAPES]={0}, start=0;
    uint8_t prior=0, sid=0;
    uint16_t entry=0, minimum=0;
    while(!a->data[done]){
        if(avr_run(a)==cpu_Crashed || a->state==cpu_Done ||
           a->cycle>budget){fprintf(stderr,"simulation did not complete\n");return 2;}
        uint8_t p=a->data[phase];uint16_t sp=load16(a,R_SPL);
        if(p>2)return 2;
        if(p && !prior){start=a->cycle;sid=a->data[shape];entry=minimum=sp;if(sid>=SHAPES)return 2;}
        if(prior && p && p!=prior)return 2;
        if(p && sp<minimum)minimum=sp;
        if(prior && !p){
            struct stats* x=&data[sid][prior-1];
            x->cycles+=a->cycle-start;x->count++;
            uint16_t peak=a->ramend-minimum,extra=entry-minimum;
            if(peak>x->peak)x->peak=peak;
            if(extra>x->extra)x->extra=extra;
            if(prior==2)payload[sid]+=load16(a,size);
        }
        prior=p;
    }
    printf("shape,roundtrips,payload_mean_B,encode_mean_cycles,decode_mean_cycles,encode_peak_stack_B,decode_peak_stack_B,encode_extra_stack_B,decode_extra_stack_B\n");
    if(a->data[failed]){fprintf(stderr,"fixture failure\n");return 1;}
    for(unsigned s=0;s<SHAPES;s++){
        const struct stats x=data[s][0],y=data[s][1];
        if(x.count!=rounds || x.count!=y.count)return 2;
        printf("%u,%" PRIu32 ",%.3f,%.1f,%.1f,%u,%u,%u,%u\n",s,x.count,
          (double)payload[s]/y.count,(double)x.cycles/x.count,(double)y.cycles/y.count,
          x.peak,y.peak,x.extra,y.extra);
    }
    uint32_t hash=load16(a,digest)|((uint32_t)load16(a,digest+2)<<16);
    printf("heap_calls=%u\nwire_digest=%08" PRIx32 "\n",load16(a,alloc),hash);
    avr_terminate(a);return 0;
}
