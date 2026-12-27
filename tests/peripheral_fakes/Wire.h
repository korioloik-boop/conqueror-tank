#pragma once
#include <cassert>
#include <cstdint>

// A small ordinary MPU6050 register fixture. All transactions succeed.
// It also counts operations to verify the cooperative step budget.
struct FakeWire {
    bool begun = false;
    bool resetOnTimeout = false;
    uint32_t timeoutUs = 0;
    uint8_t regs[128]{};
    uint8_t cursor = 0, bytes = 0, availableBytes = 0;
    unsigned reads = 0, gyroReads = 0, writes = 0;

    void begin() { begun = true; }
    void setWireTimeout(uint32_t us, bool reset) {
        timeoutUs = us;
        resetOnTimeout = reset;
    }
    void clearWireTimeoutFlag() {}
    bool getWireTimeoutFlag() const { return false; }
    void beginTransmission(uint8_t addr) {
        assert(addr == 0x68);
        bytes = 0;
    }
    void write(uint8_t b) {
        if (bytes++ == 0) cursor = b;
        else { regs[cursor] = b; ++writes; }
    }
    uint8_t endTransmission() { return 0; }
    uint8_t requestFrom(uint8_t addr, uint8_t count) {
        assert(addr == 0x68 && count > 0 && count <= 2);
        ++reads;
        if (cursor == 0x47 && count == 2) ++gyroReads;
        availableBytes = count;
        return count;
    }
    uint8_t available() const { return availableBytes; }
    uint8_t read() {
        assert(availableBytes > 0);
        --availableBytes;
        return regs[cursor++];
    }
    void gyro(int16_t value) {
        const auto raw = uint16_t(value);
        regs[0x47] = uint8_t(raw >> 8);
        regs[0x48] = uint8_t(raw);
    }
};
extern FakeWire Wire;
