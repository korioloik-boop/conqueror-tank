// Mismatched boards: only one of the UNO and the ESP32 has the binary protocol.
// Default: this repository's UNO against the former JSON ESP32.
// --former: an UNO ELF built before the binary protocol against today's ESP32.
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
#include <string.h>
#include "simavr_link.h"

static avr_t *a;
static avr_irq_t *uart;
static char replies[1024];
static size_t replies_len;
static void capture_reply(avr_irq_t *irq, uint32_t value, void *arg) {
    (void)irq; (void)arg;
    if(replies_len<sizeof(replies)-1) {
        replies[replies_len++]=(char)value;
        replies[replies_len]=0;
    }
    char text[128];
    link_decode((unsigned char)value,text,sizeof(text));
}
static int stby(void) {
    avr_ioport_state_t p = {.name='D'};
    avr_ioctl(a, AVR_IOCTL_IOPORT_GETSTATE('D'), &p);
    return !!(p.port & (1u<<3));  // D3 TB6612 standby output
}
static void run_ms(unsigned ms) {
    avr_cycle_count_t end=a->cycle + (avr_cycle_count_t)16000*ms;
    while(a->cycle<end) {
        int state=avr_run(a);
        if(state==cpu_Crashed || state==cpu_Done){fprintf(stderr,"CPU stopped: %d\n",state);exit(1);}
    }
}
static void bytes(const void *data, unsigned n) {
    const unsigned char *p=data;
    replies_len=0; replies[0]=0;
    for(unsigned i=0;i<n;++i) { avr_raise_irq(uart,p[i]); run_ms(2); }
    run_ms(70);
}
static void json(const char *text) { bytes(text,(unsigned)strlen(text)); }
static void binary(const char *command) {
    unsigned char wire[32];
    const unsigned n=link_encode(command,wire);
    bytes(wire,n);
}
static void press_button(void) {
    avr_irq_t *pin=avr_io_getirq(a,AVR_IOCTL_IOPORT_GETIRQ('D'),IOPORT_IRQ_PIN2);
    avr_raise_irq(pin,1); run_ms(600); // debounce time of the firmware
    avr_raise_irq(pin,0); run_ms(20);
    avr_raise_irq(pin,1); run_ms(200);
}
static void ok(int passed,const char *label) {
    printf("%s: %s\n",label,passed?"PASS":"FAIL");
    if(!passed)exit(1);
}
static void check(int expected,const char *label) {
    int got=stby();
    printf("%s: STBY=%d %s\n",label,got,got==expected?"PASS":"FAIL");
    if(got!=expected)exit(1);
}
int main(int argc,char **argv) {
    const int former=argc==3 && !strcmp(argv[2],"--former");
    if(argc!=2+former) { fprintf(stderr,"usage: %s firmware.elf [--former]\n",argv[0]); return 2; }
    elf_firmware_t fw={0};
    if(elf_read_firmware(argv[1], &fw)<0) return 2;
    a=avr_make_mcu_by_name("atmega328p"); if(!a)return 2;
    avr_init(a); a->frequency=16000000; a->vcc=a->avcc=a->aref=5000;
    avr_load_firmware(a,&fw);
    // When ELF does not contain simavr metadata the explicit MCU clock is needed.
    a->frequency=16000000;
    uint8_t regs[128]={0}; regs[0x75]=0x68;  // simulated MPU6050 WHO_AM_I
    i2c_eeprom_t stub;
    i2c_eeprom_init(a,&stub,0xd0,1,regs,sizeof(regs));
    i2c_eeprom_attach(a,&stub,AVR_IOCTL_TWI_GETIRQ(0));
    uart=avr_io_getirq(a,AVR_IOCTL_UART_GETIRQ('0'),UART_IRQ_INPUT);
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_UART_GETIRQ('0'),UART_IRQ_OUTPUT),
                            capture_reply,NULL);
    run_ms(2200);
    check(0,"boot idle");
    if(former) {
        static const char *const commands[]={
            "{\"N\":1,\"D1\":0,\"D2\":200,\"D3\":1}","{\"N\":2,\"D1\":3,\"D2\":123,\"T\":8061051}",
            "{\"N\":3,\"D1\":3,\"D2\":125}","{\"N\":4,\"D1\":123,\"D2\":125}",
            "{\"N\":101,\"D1\":1}","{\"N\":102,\"D1\":1}",
            "{\"N\":120,\"D1\":123,\"D2\":1,\"D3\":125,\"D4\":1}",
            "{\"N\":122,\"D1\":1000,\"D2\":0}","{\"N\":121}"};
        for(unsigned i=0;i<sizeof(commands)/sizeof(*commands);++i) {
            binary(commands[i]);
            check(0,commands[i]);
        }
        unsigned char wire[32];
        unsigned n=link_probe(0,wire); bytes(wire,n);
        ok(replies_len==0,"binary question is not answered");
        n=link_probe(1,wire); bytes(wire,n);
        ok(!strcmp(link_peer(),"old_firmware"),"ESP32 recognises the former UNO firmware");
        press_button();
        check(1,"button starts line mode");
        binary("{\"N\":100}");
        check(0,"STOP of the new ESP32 stops the former UNO");
        ok(!strcmp(replies,"{ok}"),"former UNO confirms STOP");
        avr_terminate(a);
        return 0;
    }
    // Nothing from the former ESP32 moves this UNO, and its cockpit gets the
    // message that it shows as "Command rejected".
    json("{\"H\":\"t\",\"N\":122,\"D1\":500,\"D2\":0}");
    check(0,"JSON drive is not executed");
    ok(!strcmp(replies,"{pilot_busy}"),"JSON drive is reported as rejected");
    json("{\"H\":\"t\",\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}");
    check(0,"JSON track drive is not executed");
    // Every form of STOP that the former ESP32 forwards still works.
    static const char *const stops[]={
        "{\"N\":100}","{\"H\":\"t\",\"N\":100}","{\"N\":100,\"H\":\"t\"}",
        "{ \"H\": \"t\", \"N\": 100 }","{\"H\":\"t\",\"N\":110}"};
    for(unsigned i=0;i<sizeof(stops)/sizeof(*stops);++i) {
        // Glued to an unfinished frame, as after a reset of the ESP32.
        json("\x05\x41{\"D");
        binary("{\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}");
        binary("{\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}");
        check(1,"drive before STOP");
        json(stops[i]);
        check(0,stops[i]);
        json("\0"); bytes("",1);
    }
    press_button();
    check(1,"button starts line mode");
    json("{\"H\":\"d\",\"N\":21,\"D1\":2}");
    check(1,"JSON query does not disturb line mode");
    json("{\"N\":100}");
    check(0,"JSON STOP ends line mode");
    // A damaged frame is dropped as a whole and the next one is accepted.
    unsigned char wire[32];
    unsigned n=link_encode("{\"N\":122,\"D1\":500,\"D2\":0}",wire);
    for(unsigned i=0;i<n;++i) {
        unsigned char damaged[32]; memcpy(damaged,wire,n); damaged[i]^=0x10;
        bytes(damaged,n);
        check(0,"damaged drive frame is not executed");
        bytes("",1);
    }
    // Another protocol version: identified, not executed.
    n=link_other_version(wire); bytes(wire,n);
    check(0,"drive of another protocol version is not executed");
    ok(!strcmp(link_peer(),"matched") && replies_len>0,"UNO states its own version");
    bytes(wire,link_encode("{\"N\":122,\"D1\":500,\"D2\":0}",wire));
    check(1,"valid drive frame is executed");
    avr_terminate(a);
    return 0;
}
