// TI link port (2.5 mm jack) transport for the TI-84 Plus SE build.
// Both lines are open-drain: we only ever pull low or let go, never drive
// high. Byte handshake (same as calculator-se/src/tilink.h):
//   bit 0: sender pulls TIP low, receiver acks with RING low, sender
//          releases TIP, receiver releases RING. Bit 1: roles of the lines
//          swapped. 8 bits, LSB first.
// A high-priority task watches the lines and receives bytes into a buffer;
// write() sends synchronously. The calculator is always the master, so the
// two directions never overlap.
#pragma once

#include <Arduino.h>

class TiLinkStream : public Stream {
public:
    void begin(int tipPin, int ringPin);
    void end();                         // release both lines (before sleep)

    int available() override;
    int read() override;
    int peek() override;
    size_t write(uint8_t b) override;
    size_t write(const uint8_t *buf, size_t n) override;
    void flush() override {}

    struct Stats { uint32_t rxBytes, txBytes, rxTimeouts, txTimeouts; };
    const Stats &stats() const { return st_; }

private:
    static void taskEntry(void *self);
    void taskLoop();
    bool sendByte(uint8_t b);
    int recvByte();
    bool waitLevel(int pin, int level, uint32_t us);
    void pull(int pin) const;
    void release(int pin) const;
    int level(int pin) const;

    int tip_ = -1, ring_ = -1;
    TaskHandle_t task_ = nullptr;
    SemaphoreHandle_t lock_ = nullptr;
    volatile bool run_ = false;
    static constexpr size_t BUF = 1024;
    uint8_t rx_[BUF];
    volatile size_t head_ = 0, tail_ = 0;
    Stats st_{};
};
