#include "tilink.h"

#include <driver/gpio.h>

namespace {
constexpr uint32_t STEP_US = 30000;   // a handshake step gives up after 30 ms
}

void TiLinkStream::pull(int pin) const { gpio_set_level((gpio_num_t)pin, 0); }
void TiLinkStream::release(int pin) const { gpio_set_level((gpio_num_t)pin, 1); }
int TiLinkStream::level(int pin) const { return gpio_get_level((gpio_num_t)pin); }

bool TiLinkStream::waitLevel(int pin, int lvl, uint32_t us) {
    uint32_t t0 = micros();
    while (level(pin) != lvl)
        if (micros() - t0 > us) return false;
    return true;
}

void TiLinkStream::begin(int tipPin, int ringPin) {
    tip_ = tipPin;
    ring_ = ringPin;
    for (int p : {tip_, ring_}) {
        gpio_reset_pin((gpio_num_t)p);
        // Open drain with input: level 1 = let go, 0 = pull low. The pull-up
        // only keeps the line defined when no calculator is plugged in.
        gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT_OUTPUT_OD);
        gpio_set_pull_mode((gpio_num_t)p, GPIO_PULLUP_ONLY);
        release(p);
    }
    if (!lock_) lock_ = xSemaphoreCreateMutex();
    run_ = true;
    if (!task_) xTaskCreatePinnedToCore(taskEntry, "tilink", 3072, this, 5, &task_, 1);
}

void TiLinkStream::end() {
    run_ = false;
    if (tip_ < 0) return;
    for (int p : {tip_, ring_}) {
        release(p);
        gpio_set_direction((gpio_num_t)p, GPIO_MODE_INPUT);
        gpio_set_pull_mode((gpio_num_t)p, GPIO_FLOATING);
    }
}

void TiLinkStream::taskEntry(void *self) { static_cast<TiLinkStream *>(self)->taskLoop(); }

void TiLinkStream::taskLoop() {
    for (;;) {
        if (!run_ || (level(tip_) && level(ring_))) {
            vTaskDelay(1);                 // idle: check every 1 ms
            continue;
        }
        xSemaphoreTake(lock_, portMAX_DELAY);
        // Receive bytes for as long as the calculator keeps sending.
        for (;;) {
            int b = recvByte();
            if (b < 0) break;
            size_t next = (head_ + 1) % BUF;
            if (next != tail_) {
                rx_[head_] = (uint8_t)b;
                head_ = next;
            }
            st_.rxBytes++;
            // Next byte starts within a few ms when a frame is in flight.
            uint32_t t0 = micros();
            while (level(tip_) && level(ring_) && micros() - t0 < 3000) {}
            if (level(tip_) && level(ring_)) break;
        }
        xSemaphoreGive(lock_);
    }
}

int TiLinkStream::recvByte() {
    uint8_t b = 0;
    for (int i = 0; i < 8; i++) {
        uint32_t t0 = micros();
        int t, r;
        while ((t = level(tip_)) && (r = level(ring_)))
            if (micros() - t0 > STEP_US) goto fail;
        r = level(ring_);
        bool one = !r;                         // RING low = 1, TIP low = 0
        int theirs = one ? ring_ : tip_;
        int ack = one ? tip_ : ring_;
        pull(ack);                             // acknowledge
        if (!waitLevel(theirs, 1, STEP_US)) goto fail;
        release(ack);
        b >>= 1;
        if (one) b |= 0x80;
        (void)t;
    }
    return b;
fail:
    release(tip_);
    release(ring_);
    st_.rxTimeouts++;
    return -1;
}

bool TiLinkStream::sendByte(uint8_t b) {
    if (!waitLevel(tip_, 1, STEP_US) || !waitLevel(ring_, 1, STEP_US)) return false;
    // Give the calculator time to see its own last ack released before our
    // first bit: a byte sent right on its heels makes it give up (found in
    // the TilEm emulator; the SE polls its port in a loop, ~10 us/check).
    delayMicroseconds(200);
    for (int i = 0; i < 8; i++, b >>= 1) {
        int mine = (b & 1) ? ring_ : tip_;
        int ack = (b & 1) ? tip_ : ring_;
        pull(mine);
        if (!waitLevel(ack, 0, STEP_US)) { release(mine); return false; }
        release(mine);
        if (!waitLevel(ack, 1, STEP_US)) return false;
    }
    return true;
}

size_t TiLinkStream::write(uint8_t b) { return write(&b, 1); }

size_t TiLinkStream::write(const uint8_t *buf, size_t n) {
    if (!run_) return 0;
    xSemaphoreTake(lock_, portMAX_DELAY);
    size_t done = 0;
    for (; done < n; done++) {
        if (!sendByte(buf[done])) {
            st_.txTimeouts++;
            break;
        }
    }
    st_.txBytes += done;
    xSemaphoreGive(lock_);
    return done;
}

int TiLinkStream::available() { return (int)((head_ + BUF - tail_) % BUF); }

int TiLinkStream::read() {
    if (head_ == tail_) return -1;
    uint8_t b = rx_[tail_];
    tail_ = (tail_ + 1) % BUF;
    return b;
}

int TiLinkStream::peek() { return head_ == tail_ ? -1 : rx_[tail_]; }
