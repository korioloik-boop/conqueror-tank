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
#include "simavr_link.h"

static avr_t *a;
static avr_irq_t *uart;
static char replies[1024];
static size_t replies_len;
static void capture_reply(avr_irq_t *irq, uint32_t value, void *arg) {
    (void)irq; (void)arg;
    // Room for the NUL is always kept; a reply that does not fit is lost.
    replies_len+=link_decode((unsigned char)value,replies+replies_len,
                             (unsigned)(sizeof(replies)-replies_len));
}
static void reply_once(const char *expected) {
    const char *found=strstr(replies,expected);
    int ok=found && !strstr(found+strlen(expected),expected);
    printf("tagged reply %s %s\n",expected,ok?"PASS":"FAIL");
    if(!ok) exit(1);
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
static void send(const char *msg) {
    unsigned char wire[32];
    const unsigned n=link_encode(msg,wire);
    for(unsigned i=0;i<n;++i) { avr_raise_irq(uart,wire[i]); run_ms(2); }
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
    avr_irq_register_notify(avr_io_getirq(a,AVR_IOCTL_UART_GETIRQ('0'),UART_IRQ_OUTPUT),
                            capture_reply,NULL);
    run_ms(2200);
    replies_len=0; replies[0]=0;
    check(0,"boot idle");
    // Ordinary additional N120 field fits the production AVR JSON parser.
    // The existing MPU register stub does not establish physical heading
    // feedback. These checks cover admission, fallback and immediate STOP.
    send("{\"H\":\"gyro\",\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1,\"G\":1}");
    check(1,"explicit heading-request command keeps ordinary manual drive");
    reply_once("{gyro_ok}");
    send("{\"H\":\"raw\",\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}");
    check(1,"unflagged equal-track request retains ordinary drive");
    reply_once("{raw_ok}");
    send("{\"H\":\"gyrooff\",\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1,\"G\":0}");
    check(1,"explicit heading-off request retains ordinary drive");
    reply_once("{gyrooff_ok}");
    send("{\"N\":100}");
    check(0,"STOP after heading-request command");
    send("{\"H\":\"arc\",\"N\":122,\"D1\":500,\"D2\":0,\"G\":1}");
    check(1,"ordinary manual body demand accepted");
    reply_once("{arc_ok}");
    send("{\"H\":\"turn\",\"N\":122,\"D1\":500,\"D2\":50}");
    check(1,"ordinary manual turn accepted");
    reply_once("{turn_ok}");
    run_ms(500);
    check(1,"held body demand survives a short pause of the link");
    send("{\"H\":\"t\",\"N\":121}");
    run_ms(500);
    check(1,"renewal keeps held body demand");
    run_ms(350);
    check(0,"held body demand ends 0.8 s after the last renewal");
    send("{\"H\":\"turn2\",\"N\":122,\"D1\":500,\"D2\":50}");
    check(1,"new explicit body demand after expiry");
    send("{\"N\":122,\"D1\":1,\"D2\":-1}");
    check(0,"quantized neutral body demand stops directly on UNO");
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
    // All ordinary queries leave movement and the existing lease intact.
    send("{\"H\":\"line\",\"N\":22,\"D1\":0}");
    check(1,"line telemetry leaves active manual movement intact");
    send("{\"H\":\"d\",\"N\":21,\"D1\":2}");
    check(1,"range telemetry leaves active manual movement intact");
    send("{\"H\":\"lift\",\"N\":23}");
    check(1,"ground-status query leaves active manual movement intact");
    send("{\"H\":\"ka\",\"N\":121}");
    send("{\"H\":\"led7\",\"N\":7,\"D1\":0,\"D2\":40,\"D3\":80,\"D4\":20,\"T\":300}");
    check(1,"timed RGB request leaves active manual movement intact");
    send("{\"H\":\"line2\",\"N\":22,\"D1\":1}");
    send("{\"H\":\"ka\",\"N\":121}");
    run_ms(700);
    check(1,"timed RGB completion leaves active manual movement intact");
    reply_once("{led7_ok}");
    send("{\"H\":\"led8\",\"N\":8,\"D1\":0,\"D2\":10,\"D3\":60,\"D4\":100}");
    check(1,"persistent RGB request leaves active manual movement intact");
    reply_once("{led8_ok}");
    send("{\"H\":\"bright\",\"N\":105,\"D1\":1}");
    check(1,"brightness request leaves active manual movement intact");
    send("{\"H\":\"ka\",\"N\":121}");
    send("{\"N\":100}");
    check(0,"explicit stop");
    send("{\"H\":\"t\",\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}");
    check(1,"new movement after clear");
    send("{\"H\":\"clear\",\"N\":110}");
    check(0,"explicit clear/programming mode still stops");
    send("{\"H\":\"ka\",\"N\":121}");
    check(0,"keepalive after explicit clear cannot restart");
    // Finite legacy motion still stops on its own timer, and its reply is
    // associated with the original request rather than a later RGB/query.
    send("{\"H\":\"drive2\",\"N\":2,\"D1\":3,\"D2\":100,\"T\":600}");
    check(1,"timed manual movement starts");
    send("{\"H\":\"line3\",\"N\":22,\"D1\":2}");
    check(1,"line query does not cancel timed manual movement");
    send("{\"H\":\"rgb2\",\"N\":8,\"D1\":0,\"D2\":1,\"D3\":2,\"D4\":3}");
    check(1,"RGB does not cancel timed manual movement");
    run_ms(1000);
    check(0,"intentional timed movement still ends");
    reply_once("{drive2_ok}");
    // Peripheral commands are not motion lease renewals.
    send("{\"H\":\"t\",\"N\":120,\"D1\":180,\"D2\":1,\"D3\":180,\"D4\":1}");
    check(1,"manual command after timed movement");
    run_ms(700);
    send("{\"H\":\"line4\",\"N\":22,\"D1\":1}");
    check(1,"line query leaves movement active before expiry");
    send("{\"H\":\"rgb3\",\"N\":8,\"D1\":0,\"D2\":1,\"D3\":1,\"D4\":1}");
    run_ms(1500);
    check(0,"RGB and line telemetry do not renew motion lease");
    avr_terminate(a);
    return 0;
}
