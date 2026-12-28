// Optional AVR integration test: observe synthetic camera servo PWM pins of
// the production ELF with a virtual MPU6050 and UART. No hardware connected.
#include <stddef.h>
#include <simavr/sim_avr.h>
#include <simavr/sim_elf.h>
#include <simavr/sim_io.h>
#include <simavr/avr_ioport.h>
#include <simavr/avr_uart.h>
#include <simavr/avr_twi.h>
#include <simavr/parts/i2c_eeprom.h>
#include <stdio.h>
#include <stdlib.h>
#include "simavr_link.h"

static avr_t *a;
static avr_irq_t *uart;
typedef struct {
    avr_cycle_count_t rise;
    unsigned width, count;
    int high;
} pulse_t;
static pulse_t pan, tilt;
static void pulse_irq(avr_irq_t *irq, uint32_t value, void *arg) {
    (void)irq;
    pulse_t *p = arg;
    int high = value & 1;
    if (high == p->high) return;
    if (high) p->rise = a->cycle;
    else if (p->high) {
        p->width = (unsigned)((a->cycle - p->rise) / 16);
        ++p->count;
    }
    p->high = high;
}
static void run_ms(unsigned ms) {
    avr_cycle_count_t end=a->cycle + (avr_cycle_count_t)16000*ms;
    while(a->cycle<end) {
        int state=avr_run(a);
        if(state==cpu_Crashed || state==cpu_Done) { fprintf(stderr,"AVR stopped\n"); exit(1); }
    }
}
static void send(const char *msg) {
    unsigned char wire[32];
    const unsigned n=link_encode(msg,wire);
    for(unsigned i=0;i<n;++i) { avr_raise_irq(uart,wire[i]); run_ms(2); }
    run_ms(70);
}
static void check(const char *label,int ok) {
    printf("%s: pan=%u us tilt=%u us %s\n",label,pan.width,tilt.width,ok?"PASS":"FAIL");
    if(!ok) exit(1);
}
static int near(pulse_t p,unsigned expected) {
    return p.count && abs((int)p.width - (int)expected) <= 35;
}
int main(int argc, char **argv) {
    if(argc != 2) { fprintf(stderr,"usage: %s firmware.elf\n", argv[0]); return 2; }
    elf_firmware_t fw={0};
    if(elf_read_firmware(argv[1], &fw)<0) return 2;
    a=avr_make_mcu_by_name("atmega328p"); if(!a)return 2;
    avr_init(a); a->frequency=16000000; a->vcc=a->avcc=a->aref=5000;
    avr_load_firmware(a,&fw); a->frequency=16000000;
    uint8_t regs[128]={0}; regs[0x75]=0x68;
    i2c_eeprom_t stub;
    i2c_eeprom_init(a,&stub,0xd0,1,regs,sizeof(regs));
    i2c_eeprom_attach(a,&stub,AVR_IOCTL_TWI_GETIRQ(0));
    uart=avr_io_getirq(a,AVR_IOCTL_UART_GETIRQ('0'),UART_IRQ_INPUT);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_IOPORT_GETIRQ('B'),IOPORT_IRQ_PIN2),pulse_irq,&pan);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_IOPORT_GETIRQ('B'),IOPORT_IRQ_PIN3),pulse_irq,&tilt);
    run_ms(2200);
    check("both channels centered",near(pan,1472) && near(tilt,1472));
    unsigned pan_before=pan.count, tilt_before=tilt.count;
    send("{\"H\":\"t\",\"N\":5,\"D1\":1,\"D2\":0}");
    check("pan does not jump to target",pan.width<1472 && pan.width>900 && near(tilt,1472));
    send("{\"H\":\"t\",\"N\":5,\"D1\":2,\"D2\":180}");
    run_ms(400);
    check("both channels progress independently",pan.width < 1440 && tilt.width > 1500 &&
          pan.count > pan_before && tilt.count > tilt_before);
    // Supported telemetry and RGB commands must not replace either target.
    send("{\"H\":\"line\",\"N\":22,\"D1\":2}");
    send("{\"H\":\"d\",\"N\":21,\"D1\":2}");
    send("{\"H\":\"led\",\"N\":7,\"D1\":0,\"D2\":12,\"D3\":34,\"D4\":56,\"T\":300}");
    send("{\"H\":\"led\",\"N\":8,\"D1\":0,\"D2\":12,\"D3\":34,\"D4\":56}");
    send("{\"H\":\"bright\",\"N\":105,\"D1\":1}");
    run_ms(4500);
    check("telemetry and RGB preserve both camera targets and calibrated limits",near(pan,544) && near(tilt,1678));
    pan_before=pan.count; tilt_before=tilt.count;
    run_ms(400);
    check("both channels hold and still emit pulses",near(pan,544) && near(tilt,1678) &&
          pan.count > pan_before && tilt.count > tilt_before);
    send("{\"H\":\"t\",\"N\":5,\"D1\":257,\"D2\":90}");
    send("{\"H\":\"t\",\"N\":5,\"D1\":2}");
    run_ms(1000);
    check("invalid camera commands ignored",near(pan,544) && near(tilt,1678));
    send("{\"H\":\"t\",\"N\":106,\"D1\":3}");
    run_ms(1000);
    check("legacy nudge uses last absolute target",near(pan,647) && near(tilt,1678));
    send("{\"H\":\"t\",\"N\":106,\"D1\":5}");
    // Nominal rate is a ceiling; existing loop work can delay ticks.
    run_ms(5000);
    check("legacy center updates both",near(pan,1472) && near(tilt,1472));
    // At nominal 45 degrees/s the pan advances at most 36 degrees
    // (371 us of the Servo library pulse range) over 800 ms. Allow
    // GPIO/tick jitter and slower updates from other main-loop work.
    // Exact steady-cruise rate is asserted by the injected-clock host test.
    send("{\"H\":\"t\",\"N\":5,\"D1\":1,\"D2\":180}");
    run_ms(400);
    unsigned cruising = pan.width;
    run_ms(800);
    printf("pan cruise pulse change: %d us in 800 ms\n", (int)pan.width - (int)cruising);
    check("pan progress remains below nominal 45 degree/s ceiling",
          pan.width > cruising + 20 && pan.width < cruising + 430 &&
          near(tilt,1472));
    // Ordinary manual two-axis direction is received by the actual AVR
    // parser. The encoder-free servo indication is PWM only, not a measured angle.
    send("{\"N\":5,\"D1\":3,\"D2\":90}");run_ms(4300);
    check("absolute Center before directional input",near(pan,1472) && near(tilt,1472));
    for(int i=0;i<4;++i){send("{\"N\":123,\"D1\":-1,\"D2\":-1}");run_ms(25);}
    check("N123 moves both channels at bounded local rate",pan.width<1435 && tilt.width<1435);
    unsigned movingPan=pan.width,movingTilt=tilt.width;
    send("{\"N\":122,\"D1\":0,\"D2\":0}");
    send("{\"N\":123,\"D1\":-1,\"D2\":-1}");
    check("ordinary drive neutral does not stop camera direction",pan.width+10<movingPan && tilt.width+10<movingTilt);
    send("{\"N\":123,\"D1\":0,\"D2\":0}");run_ms(250);
    unsigned holdPan=pan.width,holdTilt=tilt.width;run_ms(350);
    check("N123 neutral brakes and holds both channels",near(pan,holdPan) && near(tilt,holdTilt) &&
          pan.width>544+35 && tilt.width>853+35);
    send("{\"N\":123,\"D1\":1,\"D2\":1}");run_ms(200);
    send("{\"N\":100}");run_ms(250);holdPan=pan.width;holdTilt=tilt.width;run_ms(300);
    check("global STOP cancels directional camera",near(pan,holdPan) && near(tilt,holdTilt));
    send("{\"N\":5,\"D1\":3,\"D2\":90}");run_ms(4000);
    check("absolute Center still works after directional release",near(pan,1472) && near(tilt,1472));
    avr_terminate(a);
    return 0;
}
