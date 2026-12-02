// Host tests for src/net/http_stream.* (no Arduino needed).
// Run: make -C test/host
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "../../src/net/http_stream.h"

static int checks, failures;
#define CHECK(c) do { checks++; if (!(c)) { failures++; \
    std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static const uint8_t *B(const std::string &s) { return (const uint8_t *)s.data(); }

static void test_head() {
    std::puts("http head");
    std::string r = "HTTP/1.1 429 Too Many Requests\r\nContent-Type: application/x-ndjson\r\n"
                    "Retry-After: 42\r\nTransfer-Encoding: chunked\r\n\r\nBODY";
    // Feed one byte at a time; body bytes must not be consumed.
    HttpHead h;
    size_t used = 0;
    for (size_t i = 0; i < r.size() && !h.done(); i++) used += h.feed(B(r) + i, 1);
    CHECK(h.done() && !h.error());
    CHECK(h.status() == 429);
    CHECK(h.chunked());
    CHECK(h.retryAfter() == 42);
    CHECK(r.substr(used) == "BODY");

    HttpHead h2;
    std::string r2 = "HTTP/1.1 200 OK\r\ncontent-length: 17\r\n\r\n";
    CHECK(h2.feed(B(r2), r2.size()) == r2.size() && h2.done());
    CHECK(!h2.chunked() && h2.contentLength() == 17 && h2.retryAfter() == -1);

    HttpHead bad;
    std::string r3 = "SSH-2.0-OpenSSH\r\n";
    bad.feed(B(r3), r3.size());
    CHECK(bad.error());

    HttpHead huge;
    std::string r4 = "HTTP/1.1 200 OK\r\nX: " + std::string(5000, 'a');
    huge.feed(B(r4), r4.size());
    CHECK(huge.error());
}

static std::string dechunk(const std::string &in, size_t step, bool *done, bool *err) {
    ChunkedDecoder d;
    std::string out;
    for (size_t i = 0; i < in.size(); i += step) {
        size_t n = std::min(step, in.size() - i);
        d.feed(B(in) + i, n, [&](const uint8_t *p, size_t k) { out.append((const char *)p, k); });
    }
    *done = d.done();
    *err = d.error();
    return out;
}

static void test_chunked() {
    std::puts("chunked");
    std::string body = "1f\r\n{\"type\":\"start\",\"model\":\"fast\"}\r\n"
                       "A;ext=1\r\n{\"t\":\"ab\"}\r\n"
                       "0\r\nX-Trailer: y\r\n\r\n";
    for (size_t step : {1u, 2u, 3u, 7u, 1000u}) {
        bool done, err;
        std::string out = dechunk(body, step, &done, &err);
        CHECK(out == "{\"type\":\"start\",\"model\":\"fast\"}{\"t\":\"ab\"}");
        CHECK(done && !err);
    }
    bool done, err;
    dechunk("zz\r\n", 1, &done, &err);
    CHECK(err);
    dechunk("123456789\r\n", 1, &done, &err);          // > 8 hex digits
    CHECK(err);
    std::string out = dechunk("5\r\nhel", 1, &done, &err); // truncated stream
    CHECK(out == "hel" && !done && !err);
    out = dechunk("3\nabc\n0\n\n", 1, &done, &err);    // bare LF tolerated
    CHECK(out == "abc" && done && !err);
}

static void test_lines() {
    std::puts("line splitter");
    LineSplitter ls(16);
    std::vector<std::string> got;
    auto on = [&](const std::string &l) { got.push_back(l); };
    std::string in = "one\r\ntwo\n\n" + std::string(40, 'x') + "\nthr";
    for (char c : in) ls.feed((const uint8_t *)&c, 1, on);
    ls.feed(B(std::string("ee\n")), 3, on);
    CHECK(got.size() == 3);
    CHECK(got[0] == "one" && got[1] == "two" && got[2] == "three");
    CHECK(ls.dropped() == 1);
    ls.feed(B(std::string("tail")), 4, on);
    ls.finish(on);
    CHECK(got.back() == "tail");
}

static void test_url() {
    std::puts("gateway url");
    GatewayUrl g = parseGatewayUrl("https://calcchat-gateway.x.workers.dev");
    CHECK(g.valid && g.tls && g.port == 443 && g.host == "calcchat-gateway.x.workers.dev" && g.prefix.empty());
    g = parseGatewayUrl("http://192.168.1.20:8790/api/");
    CHECK(g.valid && !g.tls && g.port == 8790 && g.host == "192.168.1.20" && g.prefix == "/api");
    CHECK(!parseGatewayUrl("ftp://x").valid);
    CHECK(!parseGatewayUrl("https://").valid);
    CHECK(!parseGatewayUrl("https://host:99999").valid);
    CHECK(!parseGatewayUrl("https://ho st/").valid);
    CHECK(!parseGatewayUrl("https://a\r\nHost: evil").valid); // header injection
}

static void test_ascii() {
    std::puts("ascii clean");
    std::string s = "a\tb\r\nc\x01\xC3\xA9";
    asciiClean(s);
    CHECK(s == "a b \nc???");
}

int main() {
    test_head();
    test_chunked();
    test_lines();
    test_url();
    test_ascii();
    if (failures) {
        std::printf("%d of %d checks FAILED\n", failures, checks);
        return 1;
    }
    std::printf("all %d firmware host checks passed\n", checks);
    return 0;
}
