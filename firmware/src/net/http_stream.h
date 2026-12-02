// Incremental HTTP/1.1 response parsing for the gateway stream.
// Pure C++ (no Arduino), so it is unit-tested on the host: test/host/.
#pragma once

#include <stddef.h>
#include <stdint.h>
#include <string>

// Parses the status line and headers. Feed bytes until done() or error().
class HttpHead {
public:
    // Returns how many bytes of `data` were consumed (the rest is body).
    size_t feed(const uint8_t *data, size_t n);

    bool done() const { return state_ == DONE; }
    bool error() const { return state_ == ERROR; }
    int status() const { return status_; }
    bool chunked() const { return chunked_; }
    long contentLength() const { return contentLength_; } // -1 if absent
    long retryAfter() const { return retryAfter_; }       // -1 if absent

    static constexpr size_t MAX_LINE = 1024;
    static constexpr int MAX_HEADERS = 64;

private:
    void line(const std::string &l);
    enum { STATUS, HEADERS, DONE, ERROR } state_ = STATUS;
    std::string cur_;
    int status_ = 0;
    bool chunked_ = false;
    long contentLength_ = -1;
    long retryAfter_ = -1;
    int headers_ = 0;
};

// Decodes a Transfer-Encoding: chunked body. Output via callback.
class ChunkedDecoder {
public:
    template <typename F>
    void feed(const uint8_t *data, size_t n, F &&out) {
        for (size_t i = 0; i < n && state_ != DONE && state_ != ERROR;) {
            if (state_ == DATA) {
                size_t take = n - i;
                if (take > remaining_) take = (size_t)remaining_;
                out(data + i, take);
                i += take;
                remaining_ -= take;
                if (remaining_ == 0) state_ = DATA_CR;
            } else {
                step(data[i++]);
            }
        }
    }
    bool done() const { return state_ == DONE; }
    bool error() const { return state_ == ERROR; }

private:
    void step(uint8_t c);
    enum { SIZE, EXT, SIZE_LF, DATA, DATA_CR, DATA_LF, TRAILER, TRAILER_LF, DONE, ERROR } state_ = SIZE;
    uint64_t remaining_ = 0;
    int digits_ = 0;
    bool trailerEmpty_ = true;
};

// Splits a byte stream into '\n'-terminated lines (CR stripped).
// Lines longer than maxLine are dropped and counted.
class LineSplitter {
public:
    explicit LineSplitter(size_t maxLine = 2048) : max_(maxLine) {}

    template <typename F>
    void feed(const uint8_t *data, size_t n, F &&onLine) {
        for (size_t i = 0; i < n; i++) {
            char c = (char)data[i];
            if (c == '\n') {
                if (!overflow_) {
                    if (!buf_.empty() && buf_.back() == '\r') buf_.pop_back();
                    if (!buf_.empty()) onLine(buf_);
                } else {
                    dropped_++;
                }
                buf_.clear();
                overflow_ = false;
            } else if (!overflow_) {
                if (buf_.size() >= max_) {
                    overflow_ = true;
                    buf_.clear();
                } else {
                    buf_.push_back(c);
                }
            }
        }
    }

    template <typename F>
    void finish(F &&onLine) {
        if (!overflow_ && !buf_.empty()) onLine(buf_);
        buf_.clear();
    }

    unsigned dropped() const { return dropped_; }

private:
    std::string buf_;
    size_t max_;
    bool overflow_ = false;
    unsigned dropped_ = 0;
};

// Parsed gateway URL: https://host[:port][/prefix]
struct GatewayUrl {
    bool tls = true;
    std::string host;
    uint16_t port = 443;
    std::string prefix; // no trailing slash
    bool valid = false;
};

GatewayUrl parseGatewayUrl(const std::string &url);

// Replace anything outside printable ASCII + '\n' with '?' (tabs -> space).
void asciiClean(std::string &s);
