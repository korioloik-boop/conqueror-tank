// Passive GPIO observation of the ordinary idle UNO sketch and supported RGB
// commands. No physical device and no track/camera motion commands are used.
#include <limits.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <simavr/sim_avr.h>
#include <simavr/sim_elf.h>
#include <simavr/sim_io.h>
#include <simavr/avr_adc.h>
#include <simavr/avr_ioport.h>
#include <simavr/avr_twi.h>
#include <simavr/avr_uart.h>
#include <simavr/parts/i2c_eeprom.h>
#include "simavr_link.h"

static avr_t *a;
static avr_irq_t *uart, *battery_adc;
typedef struct {
    avr_cycle_count_t rise;
    unsigned min, max, count;
    int high;
} pulse_t;
static pulse_t pan, tilt;
static struct {
    avr_cycle_count_t rise, last_rise;
    unsigned frames, bits, black_frames, during_pulse;
    uint32_t shift, pixel;
    avr_cycle_count_t last_fall;
    unsigned min_gap_us;
    int high, touched;
} led;

static void adc_trigger(avr_irq_t *irq, uint32_t value, void *arg) {
    (void)irq; (void)value; (void)arg;
    // Ordinary healthy battery: 1.1 V on virtual A3 gives ~8.4 V reported.
    avr_raise_irq(battery_adc,1100);
}
static void pulse_irq(avr_irq_t *irq, uint32_t value, void *arg) {
    (void)irq;
    pulse_t *p=arg;
    int high=value&1;
    if(high==p->high) return;
    if(high) p->rise=a->cycle;
    else if(p->high) {
        unsigned width=(unsigned)((a->cycle-p->rise)/16);
        if(width<p->min) p->min=width;
        if(width>p->max) p->max=width;
        ++p->count;
    }
    p->high=high;
}
static void led_irq(avr_irq_t *irq, uint32_t value, void *arg) {
    (void)irq; (void)arg;
    int high=value&1;
    if(high==led.high) return;
    if(pan.high || tilt.high) led.touched=1;
    if(high) {
        // WS2812 frame latch gap is far longer than any within-pixel bit.
        if(a->cycle-led.last_rise>800 || !led.last_rise) {
            const unsigned gap=(unsigned)((a->cycle-led.last_fall)/16);
            if(led.last_fall && gap<led.min_gap_us) led.min_gap_us=gap;
            led.bits=0;
            led.shift=0;
            led.touched=pan.high || tilt.high;
        }
        led.rise=led.last_rise=a->cycle;
    } else if(led.high && led.bits<24) {
        // The 16 MHz AVR FastLED NEOPIXEL short/long high pulses are clearly
        // separated by this threshold; count only complete 24-bit frames.
        led.shift=(led.shift<<1)|(a->cycle-led.rise>=9);
        if(++led.bits==24) {
            led.pixel=led.shift;
            ++led.frames;
            led.during_pulse+=led.touched;
            if(!led.pixel) ++led.black_frames;
        }
    }
    if(!high) led.last_fall=a->cycle;
    led.high=high;
}
static void run_ms(unsigned ms) {
    avr_cycle_count_t end=a->cycle+(avr_cycle_count_t)16000*ms;
    while(a->cycle<end) {
        int state=avr_run(a);
        if(state==cpu_Crashed || state==cpu_Done) {fprintf(stderr,"AVR stopped\n");exit(1);}
    }
}
static void send(const char *msg) {
    unsigned char wire[32];
    const unsigned n=link_encode(msg,wire);
    for(unsigned i=0;i<n;++i) { avr_raise_irq(uart,wire[i]); run_ms(2); }
    run_ms(70);
}
static int stopped(void) {
    avr_ioport_state_t p={.name='D'};
    avr_ioctl(a,AVR_IOCTL_IOPORT_GETSTATE('D'),&p);
    return !(p.port & (1u<<3));
}
static void check(const char *label,int ok) {
    printf("%s: %s\n",label,ok?"PASS":"FAIL");
    if(!ok) exit(1);
}
int main(int argc,char **argv) {
    if(argc<2 || argc>3 || (argc==3 && strcmp(argv[2],"--observe"))) {
        fprintf(stderr,"usage: %s firmware.elf [--observe]\n",argv[0]);return 2;
    }
    elf_firmware_t fw={0};
    if(elf_read_firmware(argv[1],&fw)<0) return 2;
    a=avr_make_mcu_by_name("atmega328p");if(!a)return 2;
    avr_init(a);a->frequency=16000000;a->vcc=a->avcc=a->aref=5000;
    avr_load_firmware(a,&fw);a->frequency=16000000;
    uint8_t regs[128]={0};regs[0x75]=0x68;
    i2c_eeprom_t stub;
    i2c_eeprom_init(a,&stub,0xd0,1,regs,sizeof(regs));
    i2c_eeprom_attach(a,&stub,AVR_IOCTL_TWI_GETIRQ(0));
    uart=avr_io_getirq(a,AVR_IOCTL_UART_GETIRQ('0'),UART_IRQ_INPUT);
    battery_adc=avr_io_getirq(a,AVR_IOCTL_ADC_GETIRQ,ADC_IRQ_ADC3);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_ADC_GETIRQ,ADC_IRQ_OUT_TRIGGER),adc_trigger,NULL);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_IOPORT_GETIRQ('D'),IOPORT_IRQ_PIN4),led_irq,NULL);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_IOPORT_GETIRQ('B'),IOPORT_IRQ_PIN2),pulse_irq,&pan);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_IOPORT_GETIRQ('B'),IOPORT_IRQ_PIN3),pulse_irq,&tilt);
    led.min_gap_us=UINT_MAX;
    run_ms(2500);
    led.during_pulse=0;
    unsigned before=led.frames, pan_before=pan.count, tilt_before=tilt.count;
    pan.min=tilt.min=UINT_MAX; pan.max=tilt.max=0;
    run_ms(1000);
    unsigned idle=led.frames-before;
    printf("idle 1000 ms: LED transfers during a servo pulse=%u\n",led.during_pulse);
    printf("idle 1000 ms: LED frames=%u pan pulses=%u (%u..%u us) tilt pulses=%u (%u..%u us)\n",
           idle,pan.count-pan_before,pan.min,pan.max,tilt.count-tilt_before,tilt.min,tilt.max);
    check("chassis remains idle",stopped());
    if(argc==3) {avr_terminate(a);return 0;} // compare only the idle trace on old firmware
    check("standby breathing refreshes only on updated brightness",idle>=20 && idle<=40);
    check("both centered servo channels keep normal pulses",pan.count-pan_before>=45 && tilt.count-tilt_before>=45 &&
          pan.min>=1437 && pan.max<=1507 && tilt.min>=1437 && tilt.max<=1507);

    send("{\"H\":\"rgb\",\"N\":8,\"D1\":0,\"D2\":200,\"D3\":100,\"D4\":50}");
    check("all-LED selector displays a nonblack pixel",led.pixel!=0);
    before=led.frames;run_ms(400);
    check("persistent RGB holds without repeated frames",led.frames==before && led.pixel!=0);
    before=led.frames;
    send("{\"H\":\"bright\",\"N\":105,\"D1\":1}");
    check("one refresh for a brightness change",led.frames==before+1 && led.pixel!=0);
    before=led.frames;run_ms(400);
    check("unchanged new brightness stays latched",led.frames==before);

    send("{\"H\":\"timed\",\"N\":7,\"D1\":0,\"D2\":30,\"D3\":200,\"D4\":100,\"T\":300}");
    check("timed RGB request displays color",led.pixel!=0);
    before=led.black_frames;run_ms(450);
    check("timed expiry emits black before returning to status",led.black_frames>before);
    send("{\"H\":\"clear\",\"N\":110}");
    before=led.frames;run_ms(400);
    check("explicit programming clear stays black without refresh",led.pixel==0 && led.frames==before && stopped());
    send("{\"N\":100}");
    before=led.frames;run_ms(400);
    check("standby stop resumes breathing and stays motionless",led.frames>before && led.frames-before<=15 && stopped());
    // Colour changes in quick succession: the light ends in an active mode.
    // Various durations hit various phases of the servo and main loops.
    send("{\"N\":101,\"D1\":1}");
    for(unsigned i=0;i<20;++i) {
        char msg[80];
        snprintf(msg,sizeof(msg),"{\"N\":7,\"D1\":0,\"D2\":200,\"D3\":%u,\"D4\":9,\"T\":%u}",i,41+i);
        send("{\"N\":121}");send(msg);
    }
    send("{\"N\":100}");
    printf("shortest pause between LED frames=%u us\n",led.min_gap_us);
    check("every LED frame follows the 280 us reset pause",led.min_gap_us>=280);
    check("no LED transfer overlaps a servo pulse",led.during_pulse==0);
    avr_terminate(a);
    return 0;
}
