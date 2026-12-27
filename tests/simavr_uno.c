// Optional CPU-level test. Build with libsimavr-dev; run against compiled UNO ELF.
// Inputs are synthetic: an I2C register stub and UART; no motor or camera is used.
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

static avr_t *a;
static avr_irq_t *uart;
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
static void send(const char *msg) {
    while(*msg) { avr_raise_irq(uart,(unsigned char)*msg++); run_ms(2); }
    run_ms(70);
}
static void check(int expected,const char *label) {
    int got=stby();
    printf("%s: STBY=%d %s\n",label,got,got==expected?"PASS":"FAIL");
    if(got!=expected)exit(1);
}
int main(int argc,char **argv) {
    if(argc!=2) { fprintf(stderr,"usage: %s firmware.elf\n",argv[0]); return 2; }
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
    run_ms(2200);
    check(0,"boot idle");
    send("{\"H\":\"t\",\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}");
    check(1,"manual command");
    run_ms(850); send("{\"H\":\"t\",\"N\":121}"); run_ms(900);
    check(1,"pilot renewal");
    send("{\"H\":\"d\",\"N\":21,\"D1\":2}"); run_ms(1200);
    check(0,"range polling does not renew motor lease");
    send("{\"H\":\"t\",\"N\":121}");
    check(0,"expired lease cannot restart");
    send("{\"H\":\"t\",\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}");
    check(1,"new explicit movement");
    send("{\"N\":100}");
    check(0,"explicit stop");
    avr_terminate(a);
    return 0;
}
