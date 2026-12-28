// The production UNO firmware drives a simulated chassis with unequal motors.
// Motor outputs move the chassis, its rotation feeds the MPU6050 stub. All
// chassis numbers are assumptions; see straight_drive.cpp for the wide range.
#include <stddef.h>
#include <simavr/sim_avr.h>
#include <simavr/sim_elf.h>
#include <simavr/sim_io.h>
#include <simavr/avr_ioport.h>
#include <simavr/avr_uart.h>
#include <simavr/avr_twi.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include "simavr_link.h"

static avr_t *a;
static avr_irq_t *uart;
static uint8_t regs[128];
static double right, left, yaw, along, aside; // m/s, rad clockwise, m
static const double gyroBias = 3;             // degrees/s

// MPU6050 registers on the I2C bus. Unlike simavr's EEPROM part it keeps the
// register pointer over the STOP between selecting and reading a register.
static avr_irq_t *twi;
static void mpu_bus(avr_irq_t *irq, uint32_t value, void *arg) {
    static uint8_t selected, pointed, reg;
    (void)irq; (void)arg;
    avr_twi_msg_irq_t v;
    v.u.v = value;
    if (v.u.twi.msg & TWI_COND_STOP) selected = 0;
    if (v.u.twi.msg & TWI_COND_START) {
        selected = pointed = 0;
        if ((v.u.twi.addr & 0xfe) == 0xd0) {
            selected = v.u.twi.addr;
            avr_raise_irq(twi + TWI_IRQ_INPUT, avr_twi_irq_msg(TWI_COND_ACK, selected, 1));
        }
    }
    if (!selected) return;
    if (v.u.twi.msg & TWI_COND_WRITE) {
        avr_raise_irq(twi + TWI_IRQ_INPUT, avr_twi_irq_msg(TWI_COND_ACK, selected, 1));
        if (pointed) regs[reg++ & 127] = v.u.twi.data;
        else reg = v.u.twi.data;
        pointed = 1;
    }
    if (v.u.twi.msg & TWI_COND_READ)
        avr_raise_irq(twi + TWI_IRQ_INPUT, avr_twi_irq_msg(TWI_COND_READ, selected, regs[reg++ & 127]));
}
static void attach_mpu(void) {
    static const char *names[2] = {"8>mpu.out", "32<mpu.in"};
    const uint32_t bus = AVR_IOCTL_TWI_GETIRQ(0);
    twi = avr_alloc_irq(&a->irq_pool, 0, 2, names);
    avr_irq_register_notify(twi + TWI_IRQ_OUTPUT, mpu_bus, NULL);
    avr_connect_irq(twi + TWI_IRQ_INPUT, avr_io_getirq(a, bus, TWI_IRQ_INPUT));
    avr_connect_irq(avr_io_getirq(a, bus, TWI_IRQ_OUTPUT), twi + TWI_IRQ_OUTPUT);
}

static int port(char name, int bit) {
    avr_ioport_state_t p = {.name = (unsigned long)name};
    avr_ioctl(a, AVR_IOCTL_IOPORT_GETSTATE(name), &p);
    return !!(p.port & (1u << bit));
}
// Applied duty of one track. TCCR0A 0x44, OCR0A 0x47 (D6), OCR0B 0x48 (D5).
// analogWrite() disconnects the timer for 0 and 255 and sets the pin directly.
static int duty(int compareBit, int reg) {
    if (!port('D', 3)) return 0;
    if (!(a->data[0x44] & (1 << compareBit))) return port('D', compareBit == 7 ? 6 : 5) ? 255 : 0;
    return a->data[reg];
}
static double speed(int pwm, int forward, double gain) {
    const double v = pwm <= 60 ? 0 : (pwm - 60) / 195.0 * 0.4 * gain;
    return forward ? v : -v;
}
static void chassis_ms(void) {
    right += (speed(duty(5, 0x48), port('D', 7), 1.0) - right) * 0.01;
    left += (speed(duty(7, 0x47), port('B', 0), 1.1) - left) * 0.01;
    const double turn = (left - right) / 0.2;
    yaw += turn * 0.001;
    along += (left + right) / 2 * cos(yaw) * 0.001;
    aside += (left + right) / 2 * sin(yaw) * 0.001;
    const int raw = (int)lround((gyroBias - turn * 57.29578) * 131);
    const int clipped = raw > 32767 ? 32767 : raw < -32768 ? -32768 : raw;
    regs[0x47] = (uint8_t)((unsigned)clipped >> 8);
    regs[0x48] = (uint8_t)clipped;
}
static void run_ms(unsigned ms) {
    while (ms--) {
        const avr_cycle_count_t end = a->cycle + 16000;
        while (a->cycle < end) {
            const int state = avr_run(a);
            if (state == cpu_Crashed || state == cpu_Done) {
                fprintf(stderr, "CPU stopped: %d\n", state);
                exit(1);
            }
        }
        chassis_ms();
    }
}
static void send(const char *msg) {
    unsigned char wire[32];
    const unsigned n = link_encode(msg, wire);
    for (unsigned i = 0; i < n; ++i) { avr_raise_irq(uart, wire[i]); run_ms(1); }
}
static void stop(void) {
    send("{\"N\":100}");
    run_ms(1000);
}
static double three_metres(const char *command, const char *label) {
    yaw = along = aside = 0;
    send(command);
    for (unsigned t = 0; fabs(along) < 3 && fabs(yaw) < 1.5 && t < 200; ++t) {
        run_ms(300);
        send("{\"H\":\"t\",\"N\":121}");
    }
    printf("%s: %.2f m along, %.2f m aside, %.1f degrees\n", label, along, aside, yaw * 57.29578);
    const double result = fabs(along) < 3 ? 99 : fabs(aside);
    stop();
    return result;
}
static void check(int ok, const char *label) {
    printf("%s: %s\n", label, ok ? "PASS" : "FAIL");
    if (!ok) exit(1);
}

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: %s firmware.elf\n", argv[0]); return 2; }
    elf_firmware_t fw = {0};
    if (elf_read_firmware(argv[1], &fw) < 0) return 2;
    a = avr_make_mcu_by_name("atmega328p");
    if (!a) return 2;
    avr_init(a);
    a->vcc = a->avcc = a->aref = 5000;
    avr_load_firmware(a, &fw);
    a->frequency = 16000000;
    regs[0x75] = 0x68;
    attach_mpu();
    uart = avr_io_getirq(a, AVR_IOCTL_UART_GETIRQ('0'), UART_IRQ_INPUT);
    run_ms(3000);

    check(three_metres("{\"H\":\"t\",\"N\":122,\"D1\":500,\"D2\":0}", "forward, no assist") > 0.5,
          "unequal motors turn the robot without assistance");
    check(three_metres("{\"H\":\"t\",\"N\":122,\"D1\":500,\"D2\":0,\"G\":1}", "forward") <= 0.15,
          "assisted forward stays within 15 cm");
    check(three_metres("{\"H\":\"t\",\"N\":122,\"D1\":-500,\"D2\":0,\"G\":1}", "backward") <= 0.15,
          "assisted backward stays within 15 cm");
    check(three_metres("{\"H\":\"t\",\"N\":122,\"D1\":1000,\"D2\":0,\"G\":1}", "full speed") <= 0.15,
          "assisted full speed stays within 15 cm");
    check(!port('D', 3) && fabs(right) < 0.01 && fabs(left) < 0.01, "STOP ends assisted driving");
    return 0;
}
