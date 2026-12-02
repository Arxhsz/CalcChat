#include "ota.h"

#include <Update.h>
#include <esp_ota_ops.h>
#include <mbedtls/sha256.h>

#include "log.h"

// Keep the bootloader's rollback window open until we confirm (Arduino core
// hook; default marks every boot valid immediately).
extern "C" bool verifyRollbackLater() { return true; }

namespace {

bool active_ = false;
Ota::Source src_ = Ota::SRC_NONE;
uint32_t size_ = 0, written_ = 0, lastWrite_ = 0;
uint8_t want_[32];
mbedtls_sha256_context sha_;
bool confirmed_ = false;

}

namespace Ota {

bool begin(uint32_t size, const uint8_t sha256[32], Source src, String &err) {
    if (active_) abort();
    const esp_partition_t *next = esp_ota_get_next_update_partition(nullptr);
    if (!next) { err = "No update slot."; return false; }
    if (size < 64 * 1024 || size > next->size) {
        err = "Image size not valid for this board.";
        return false;
    }
    if (!Update.begin(size, U_FLASH)) {
        err = String("Update begin failed: ") + Update.errorString();
        return false;
    }
    memcpy(want_, sha256, 32);
    mbedtls_sha256_init(&sha_);
    mbedtls_sha256_starts(&sha_, 0);
    size_ = size;
    written_ = 0;
    src_ = src;
    active_ = true;
    lastWrite_ = millis();
    LOGF("ota: begin %lu bytes (%s)", (unsigned long)size, src == SRC_NET ? "network" : "link");
    return true;
}

bool write(uint32_t offset, const uint8_t *data, size_t n, String &err) {
    if (!active_) { err = "No update in progress."; return false; }
    if (offset < written_ && offset + n <= written_) return true;   // retry
    if (offset != written_) { err = "Out-of-order block."; return false; }
    if (written_ + n > size_) { err = "Image larger than announced."; return false; }
    if (Update.write((uint8_t *)data, n) != n) {
        err = String("Flash write failed: ") + Update.errorString();
        abort();
        return false;
    }
    mbedtls_sha256_update(&sha_, data, n);
    written_ += n;
    lastWrite_ = millis();
    return true;
}

bool finish(String &err) {
    if (!active_) { err = "No update in progress."; return false; }
    if (written_ != size_) {
        err = "Image incomplete.";
        abort();
        return false;
    }
    uint8_t got[32];
    mbedtls_sha256_finish(&sha_, got);
    mbedtls_sha256_free(&sha_);
    if (memcmp(got, want_, 32) != 0) {
        err = "Checksum mismatch; update discarded.";
        Update.abort();
        active_ = false;
        return false;
    }
    if (!Update.end(true)) {
        err = String("Activate failed: ") + Update.errorString();
        active_ = false;
        return false;
    }
    active_ = false;
    LOGF("ota: verified %lu bytes, next boot uses the new image", (unsigned long)size_);
    return true;
}

void abort() {
    if (!active_) return;
    Update.abort();
    mbedtls_sha256_free(&sha_);
    active_ = false;
    LOGF("ota: aborted at %lu/%lu", (unsigned long)written_, (unsigned long)size_);
}

bool active() { return active_; }
Source source() { return active_ ? src_ : SRC_NONE; }
uint32_t size() { return size_; }
uint32_t written() { return written_; }
uint8_t percent() { return size_ ? (uint8_t)((uint64_t)written_ * 100 / size_) : 0; }
uint32_t lastWriteMs() { return lastWrite_; }

void confirmRunning() {
    if (confirmed_) return;
    confirmed_ = true;
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (run && esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
        LOGF("ota: new firmware confirmed");
    }
}

bool runningUnconfirmed() {
    if (confirmed_) return false;
    esp_ota_img_states_t st;
    const esp_partition_t *run = esp_ota_get_running_partition();
    return run && esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY;
}

const char *runningSlot() {
    const esp_partition_t *run = esp_ota_get_running_partition();
    return run ? run->label : "?";
}

} // namespace Ota
