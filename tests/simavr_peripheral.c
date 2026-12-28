// Passive ordinary sensor sampling against the production UNO ELF.
// Synthetic healthy ADC and 40 cm echo; existing MPU register stub; no motion commands.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <simavr/sim_avr.h>
#include <simavr/sim_elf.h>
#include <simavr/sim_io.h>
#include <simavr/sim_cycle_timers.h>
#include <simavr/avr_adc.h>
#include <simavr/avr_ioport.h>
#include <simavr/avr_twi.h>
#include <simavr/avr_uart.h>
#include <simavr/parts/i2c_eeprom.h>
#include "simavr_link.h"

static avr_t *a;
static avr_irq_t *uart, *echo, *adcs[4];
static unsigned adc_count, ping_count;
static avr_cycle_count_t trigger_rise, previous_ping;
static unsigned min_ping_ms = UINT32_MAX;
static int trigger_high;
static char replies[512];
static size_t replies_len;

static void adc_trigger(avr_irq_t *irq, uint32_t value, void *arg) {
    (void)irq; (void)value; (void)arg;
    ++adc_count;
    for(unsigned i=0;i<4;++i)
        avr_raise_irq(adcs[i], i==3 ? 1100 : 1000 + i*500);
}
static avr_cycle_count_t echo_fall(avr_t *avr, avr_cycle_count_t when, void *arg) {
    (void)avr; (void)when; (void)arg;
    avr_raise_irq(echo,0);
    return 0;
}
static avr_cycle_count_t echo_rise(avr_t *avr, avr_cycle_count_t when, void *arg) {
    (void)when; (void)arg;
    avr_raise_irq(echo,1);
    avr_cycle_timer_register_usec(avr,2320,echo_fall,NULL);
    return 0;
}
static void trigger_irq(avr_irq_t *irq, uint32_t value, void *arg) {
    (void)irq; (void)arg;
    const int high = value & 1;
    if(high == trigger_high) return;
    if(high) trigger_rise = a->cycle;
    else if(a->cycle - trigger_rise >= 6*16 && a->cycle-trigger_rise <= 100*16) {
        ++ping_count;
        if(previous_ping) {
            unsigned gap = (unsigned)((a->cycle-previous_ping)/16000);
            if(gap < min_ping_ms) min_ping_ms = gap;
        }
        previous_ping = a->cycle;
        avr_cycle_timer_register_usec(a,200,echo_rise,NULL);
    }
    trigger_high = high;
}
static void capture_reply(avr_irq_t *irq, uint32_t value, void *arg) {
    (void)irq; (void)arg;
    // Room for the NUL is always kept; a reply that does not fit is lost.
    replies_len+=link_decode((unsigned char)value,replies+replies_len,
                             (unsigned)(sizeof(replies)-replies_len));
}
static void run_ms(unsigned ms) {
    avr_cycle_count_t end = a->cycle + (avr_cycle_count_t)16000*ms;
    while(a->cycle < end) {
        int state = avr_run(a);
        if(state==cpu_Crashed || state==cpu_Done) {fprintf(stderr,"CPU stopped: %d\n",state);exit(1);}
    }
}
static void send(const char *msg) {
    unsigned char wire[32];
    const unsigned n=link_encode(msg,wire);
    for(unsigned i=0;i<n;++i) { avr_raise_irq(uart,wire[i]); run_ms(2); }
    run_ms(70);
}
static void check(const char *label,int ok) {
    printf("%s: %s\n",label,ok?"PASS":"FAIL");
    if(!ok) exit(1);
}
static int value(const char *tag) {
    char key[24];
    snprintf(key,sizeof(key),"{%s_",tag);
    const char *found = strstr(replies,key);
    if(!found) return -1;
    return atoi(found+strlen(key));
}
int main(int argc,char **argv) {
    if(argc < 2 || argc > 3 || (argc==3 && strcmp(argv[2],"--observe"))) return 2;
    elf_firmware_t fw={0};
    if(elf_read_firmware(argv[1], &fw)<0) return 2;
    a=avr_make_mcu_by_name("atmega328p");if(!a)return 2;
    avr_init(a);a->frequency=16000000;a->vcc=a->avcc=a->aref=5000;
    avr_load_firmware(a,&fw);a->frequency=16000000;
    uint8_t regs[128]={0};regs[0x75]=0x68;
    i2c_eeprom_t stub;
    i2c_eeprom_init(a,&stub,0xd0,1,regs,sizeof(regs));
    i2c_eeprom_attach(a,&stub,AVR_IOCTL_TWI_GETIRQ(0));
    for(unsigned i=0;i<4;++i) adcs[i]=avr_io_getirq(a,AVR_IOCTL_ADC_GETIRQ,ADC_IRQ_ADC0+i);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_ADC_GETIRQ,ADC_IRQ_OUT_TRIGGER),adc_trigger,NULL);
    echo=avr_io_getirq(a,AVR_IOCTL_IOPORT_GETIRQ('B'),IOPORT_IRQ_PIN4);
    avr_raise_irq(echo,0);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_IOPORT_GETIRQ('B'),IOPORT_IRQ_PIN5),trigger_irq,NULL);
    uart=avr_io_getirq(a,AVR_IOCTL_UART_GETIRQ('0'),UART_IRQ_INPUT);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_UART_GETIRQ('0'),UART_IRQ_OUTPUT),capture_reply,NULL);
    run_ms(2200);
    replies_len=0;replies[0]=0;
    unsigned adc_before=adc_count,ping_before=ping_count;
    run_ms(1000);
    const unsigned adc_idle=adc_count-adc_before,ping_idle=ping_count-ping_before;
    printf("idle 1000 ms: ADC conversions=%u, pings=%u\n", adc_idle, ping_idle);
    send("{\"H\":\"range\",\"N\":21,\"D1\":2}");
    send("{\"H\":\"status\",\"N\":21,\"D1\":1}");
    send("{\"H\":\"left\",\"N\":22,\"D1\":0}");
    send("{\"H\":\"middle\",\"N\":22,\"D1\":1}");
    send("{\"H\":\"right\",\"N\":22,\"D1\":2}");
    send("{\"H\":\"ground\",\"N\":23}");
    printf("ordinary telemetry: %s\n",replies);
    const int range=value("range"),left=value("left"),middle=value("middle"),right=value("right");
    if(argc==2) {
        check("shared cache samples 3 line channels and battery about 390 times/s",adc_idle>=370 && adc_idle<=410);
        check("background sonar samples about 5 times/s",ping_idle>=4 && ping_idle<=6 && min_ping_ms>=190);
        check("40 cm echo retained in ordinary range reply",range>=39 && range<=41);
        check("ordinary boolean range status retains the wire format",strstr(replies,"{status_false}")!=NULL);
        check("line sensor replies use coherent ADC channels",left>=405 && left<=410 && middle>=303 && middle<=308 && right>=202 && right<=207);
        check("ground reply retains the wire format",strstr(replies,"{ground_false}")!=NULL);
    }
    avr_ioport_state_t p={.name='D'};
    avr_ioctl(a,AVR_IOCTL_IOPORT_GETSTATE('D'),&p);
    check("chassis stays idle",!(p.port & (1u<<3)));
    avr_terminate(a);
    return 0;
}
