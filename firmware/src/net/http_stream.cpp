#include "http_stream.h"

#include <ctype.h>
#include <stdlib.h>
#include <strings.h>

static std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t')) a++;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t')) b--;
    return s.substr(a, b - a);
}

size_t HttpHead::feed(const uint8_t *data, size_t n) {
    size_t i = 0;
    while (i < n && state_ != DONE && state_ != ERROR) {
        char c = (char)data[i++];
        if (c == '\n') {
            if (!cur_.empty() && cur_.back() == '\r') cur_.pop_back();
            std::string l;
            l.swap(cur_);
            line(l);
        } else {
            if (cur_.size() >= MAX_LINE) {
                state_ = ERROR;
                break;
            }
            cur_.push_back(c);
        }
    }
    return i;
}

void HttpHead::line(const std::string &l) {
    if (state_ == STATUS) {
        // "HTTP/1.1 200 OK"
        if (l.compare(0, 5, "HTTP/") != 0) {
            state_ = ERROR;
            return;
        }
        size_t sp = l.find(' ');
        if (sp == std::string::npos || sp + 4 > l.size()) {
            state_ = ERROR;
            return;
        }
        int code = 0;
        for (size_t k = sp + 1; k < sp + 4; k++) {
            if (!isdigit((unsigned char)l[k])) {
                state_ = ERROR;
                return;
            }
            code = code * 10 + (l[k] - '0');
        }
        status_ = code;
        state_ = HEADERS;
        return;
    }

    if (l.empty()) {
        state_ = DONE;
        return;
    }
    if (++headers_ > MAX_HEADERS) {
        state_ = ERROR;
        return;
    }
    size_t colon = l.find(':');
    if (colon == std::string::npos) return; // ignore malformed header
    std::string name = trim(l.substr(0, colon));
    std::string value = trim(l.substr(colon + 1));

    if (strcasecmp(name.c_str(), "transfer-encoding") == 0) {
        std::string v = value;
        for (auto &ch : v) ch = (char)tolower((unsigned char)ch);
        chunked_ = v.find("chunked") != std::string::npos;
    } else if (strcasecmp(name.c_str(), "content-length") == 0) {
        char *end = nullptr;
        long v = strtol(value.c_str(), &end, 10);
        if (end && *end == '\0' && v >= 0) contentLength_ = v;
    } else if (strcasecmp(name.c_str(), "retry-after") == 0) {
        char *end = nullptr;
        long v = strtol(value.c_str(), &end, 10);
        if (end && *end == '\0' && v >= 0) retryAfter_ = v;
    }
}

void ChunkedDecoder::step(uint8_t c) {
    switch (state_) {
    case SIZE: {
        int d = -1;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        if (d >= 0) {
            if (++digits_ > 8) { state_ = ERROR; return; } // > 4 GB chunk: reject
            remaining_ = remaining_ * 16 + (uint64_t)d;
        } else if (c == ';' || c == ' ' || c == '\t') {
            state_ = digits_ ? EXT : ERROR;
        } else if (c == '\r') {
            state_ = digits_ ? SIZE_LF : ERROR;
        } else if (c == '\n') {
            if (!digits_) { state_ = ERROR; return; }
            state_ = remaining_ ? DATA : TRAILER;
            trailerEmpty_ = true;
        } else {
            state_ = ERROR;
        }
        break;
    }
    case EXT:
        if (c == '\n') {
            state_ = remaining_ ? DATA : TRAILER;
            trailerEmpty_ = true;
        } else if (c == '\r') {
            state_ = SIZE_LF;
        }
        break;
    case SIZE_LF:
        if (c != '\n') { state_ = ERROR; return; }
        state_ = remaining_ ? DATA : TRAILER;
        trailerEmpty_ = true;
        break;
    case DATA_CR:
        if (c == '\r') state_ = DATA_LF;
        else if (c == '\n') { state_ = SIZE; remaining_ = 0; digits_ = 0; }
        else state_ = ERROR;
        break;
    case DATA_LF:
        if (c != '\n') { state_ = ERROR; return; }
        state_ = SIZE;
        remaining_ = 0;
        digits_ = 0;
        break;
    case TRAILER:
        // After the 0-size chunk: optional trailer lines, then empty line.
        if (c == '\r') state_ = TRAILER_LF;
        else if (c == '\n') state_ = trailerEmpty_ ? DONE : TRAILER, trailerEmpty_ = true;
        else trailerEmpty_ = false;
        break;
    case TRAILER_LF:
        if (c != '\n') { state_ = ERROR; return; }
        if (trailerEmpty_) state_ = DONE;
        else { state_ = TRAILER; trailerEmpty_ = true; }
        break;
    default:
        break;
    }
}

GatewayUrl parseGatewayUrl(const std::string &url) {
    GatewayUrl g;
    std::string rest;
    if (url.compare(0, 8, "https://") == 0) {
        g.tls = true;
        g.port = 443;
        rest = url.substr(8);
    } else if (url.compare(0, 7, "http://") == 0) {
        g.tls = false;
        g.port = 80;
        rest = url.substr(7);
    } else {
        return g;
    }
    size_t slash = rest.find('/');
    std::string hostport = rest.substr(0, slash);
    g.prefix = slash == std::string::npos ? "" : rest.substr(slash);
    while (!g.prefix.empty() && g.prefix.back() == '/') g.prefix.pop_back();

    size_t colon = hostport.rfind(':');
    if (colon != std::string::npos) {
        std::string p = hostport.substr(colon + 1);
        char *end = nullptr;
        long v = strtol(p.c_str(), &end, 10);
        if (p.empty() || !end || *end || v < 1 || v > 65535) return g;
        g.port = (uint16_t)v;
        hostport = hostport.substr(0, colon);
    }
    if (hostport.empty() || hostport.size() > 253) return g;
    for (char c : hostport) {
        if (!(isalnum((unsigned char)c) || c == '-' || c == '.')) return g;
    }
    g.host = hostport;
    g.valid = true;
    return g;
}

void asciiClean(std::string &s) {
    for (auto &c : s) {
        unsigned char u = (unsigned char)c;
        if (c == '\t' || c == '\r') c = ' ';
        else if (c != '\n' && (u < 0x20 || u > 0x7E)) c = '?';
    }
}
