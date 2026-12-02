#include "ota.h"

#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <mbedtls/sha256.h>

#include "log.h"

// Keep the bootloader's rollback window open until we confirm (Arduino core
// hook; by default every boot is marked valid immediately).
extern "C" bool verifyRollbackLater() { return true; }

namespace {

bool active_ = false;
Ota::Source src_ = Ota::SRC_NONE;
uint32_t size_ = 0, written_ = 0, lastWrite_ = 0;
uint8_t want_[32];
mbedtls_sha256_context sha_;
esp_ota_handle_t handle_ = 0;
const esp_partition_t *target_ = nullptr;
bool confirmed_ = false;

// Staged image (also kept in NVS so it survives deep sleep).
bool staged_ = false;
String stagedVer_;
uint32_t stagedSize_ = 0;
uint8_t stagedSha_[32];

Preferences prefs;

void clearStaged() {
    staged_ = false;
    stagedVer_ = "";
    prefs.begin("ota", false);
    prefs.clear();
    prefs.end();
}

bool hashPartition(const esp_partition_t *p, uint32_t size, uint8_t out[32]) {
    static uint8_t buf[4096];
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, 0);
    for (uint32_t off = 0; off < size; off += sizeof buf) {
        uint32_t n = size - off < sizeof buf ? size - off : sizeof buf;
        if (esp_partition_read(p, off, buf, n) != ESP_OK) {
            mbedtls_sha256_free(&c);
            return false;
        }
        mbedtls_sha256_update(&c, buf, n);
    }
    mbedtls_sha256_finish(&c, out);
    mbedtls_sha256_free(&c);
    return true;
}

}

namespace Ota {

void begin() {
    prefs.begin("ota", true);
    stagedVer_ = prefs.getString("ver", "");
    stagedSize_ = prefs.getUInt("size", 0);
    size_t n = prefs.getBytes("sha", stagedSha_, sizeof stagedSha_);
    prefs.end();
    staged_ = stagedVer_.length() && stagedSize_ && n == sizeof stagedSha_;
    if (staged_) LOGF("ota: staged %s waiting to be installed", stagedVer_.c_str());
}

bool begin(uint32_t size, const uint8_t sha256[32], Source src, String &err) {
    if (active_) abort();
    target_ = esp_ota_get_next_update_partition(nullptr);
    if (!target_) { err = "No update slot."; return false; }
    if (size < 64 * 1024 || size > target_->size) {
        err = "Image size not valid for this board.";
        return false;
    }
    // Writing the slot replaces any staged image.
    if (staged_) clearStaged();
    esp_err_t e = esp_ota_begin(target_, size, &handle_);
    if (e != ESP_OK) {
        err = String("Update begin failed: ") + esp_err_to_name(e);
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
    esp_err_t e = esp_ota_write(handle_, data, n);
    if (e != ESP_OK) {
        err = String("Flash write failed: ") + esp_err_to_name(e);
        abort();
        return false;
    }
    mbedtls_sha256_update(&sha_, data, n);
    written_ += n;
    lastWrite_ = millis();
    return true;
}

bool finish(bool activate, const char *version, String &err) {
    if (!active_) { err = "No update in progress."; return false; }
    active_ = false;
    if (written_ != size_) {
        err = "Image incomplete.";
        esp_ota_abort(handle_);
        mbedtls_sha256_free(&sha_);
        return false;
    }
    uint8_t got[32];
    mbedtls_sha256_finish(&sha_, got);
    mbedtls_sha256_free(&sha_);
    if (memcmp(got, want_, 32) != 0) {
        err = "Checksum mismatch; update discarded.";
        esp_ota_abort(handle_);
        return false;
    }
    // Also checks the ESP32 image format and its own appended hash.
    esp_err_t e = esp_ota_end(handle_);
    if (e != ESP_OK) {
        err = String("Image rejected: ") + esp_err_to_name(e);
        return false;
    }
    if (activate) {
        e = esp_ota_set_boot_partition(target_);
        if (e != ESP_OK) {
            err = String("Activate failed: ") + esp_err_to_name(e);
            return false;
        }
        LOGF("ota: verified %lu bytes, next boot uses the new image", (unsigned long)size_);
        return true;
    }
    staged_ = true;
    stagedVer_ = version ? version : "";
    stagedSize_ = size_;
    memcpy(stagedSha_, got, 32);
    prefs.begin("ota", false);
    prefs.putString("ver", stagedVer_);
    prefs.putUInt("size", stagedSize_);
    prefs.putBytes("sha", stagedSha_, 32);
    prefs.end();
    LOGF("ota: %s downloaded and verified; waiting for Install", stagedVer_.c_str());
    return true;
}

void abort() {
    if (!active_) return;
    esp_ota_abort(handle_);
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

bool staged() { return staged_; }
String stagedVersion() { return stagedVer_; }

bool activateStaged(String &err) {
    if (!staged_) { err = "No update downloaded."; return false; }
    const esp_partition_t *p = esp_ota_get_next_update_partition(nullptr);
    uint8_t got[32];
    if (!p || stagedSize_ > p->size || !hashPartition(p, stagedSize_, got) ||
        memcmp(got, stagedSha_, 32) != 0) {
        clearStaged();
        err = "Downloaded update is no longer intact. Check again.";
        return false;
    }
    esp_err_t e = esp_ota_set_boot_partition(p);
    if (e != ESP_OK) {
        err = String("Activate failed: ") + esp_err_to_name(e);
        return false;
    }
    LOGF("ota: installing staged %s", stagedVer_.c_str());
    clearStaged();
    return true;
}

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
