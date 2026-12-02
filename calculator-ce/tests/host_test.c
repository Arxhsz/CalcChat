/*
 * Host-side tests for the portable parts of the CE app:
 * framing, payload codec, word wrap, and the link engine talking to the
 * demo responder (including a lossy transport to exercise retries).
 *
 * Build and run:  make -C tests
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "frame.h"
#include "../src/link.h"
#include "payload.h"
#include "../src/transport.h"
#include "../src/wrap.h"

static int failures, checks;
#define CHECK(cond) do { checks++; if (!(cond)) { \
    printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); failures++; } \
} while (0)

/* The UART transport is not linked on the host. */
static bool no_open(void) { return false; }
static void no_close(void) {}
static void no_wake(void) {}
static bool no_write(const uint8_t *d, size_t n) { (void)d; (void)n; return false; }
static int  no_read(void) { return -1; }
const transport_t transport_uart = { "UART", no_open, no_close, no_wake,
                                     no_write, no_read };

/* ---- framing ---------------------------------------------------------- */

static bool feed_all(frame_parser_t *p, const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (frame_parser_feed(p, b[i]))
            return true;
    return false;
}

static void test_frames(void)
{
    uint8_t f[CC_MAX_FRAME], junk[CC_MAX_FRAME + 16];
    frame_parser_t p;
    const uint8_t pl[] = "hello";

    puts("framing");
    uint16_t n = frame_encode(f, CC_PING, 7, pl, 5);
    CHECK(n == CC_HEADER_LEN + 5 + CC_CRC_LEN);

    frame_parser_reset(&p);
    CHECK(feed_all(&p, f, n));
    CHECK(FRAME_TYPE(&p) == CC_PING && FRAME_SEQ(&p) == 7 && FRAME_LEN(&p) == 5);
    CHECK(!memcmp(FRAME_PAYLOAD(&p), "hello", 5));

    /* Garbage (including fake SOF bytes) before the frame. */
    const uint8_t pre[] = { 0x00, 0xA5, 0x09, 0xA5, 0x01, 0xFF, 0xFF, 0x13 };
    memcpy(junk, pre, sizeof pre);
    memcpy(junk + sizeof pre, f, n);
    frame_parser_reset(&p);
    CHECK(feed_all(&p, junk, sizeof pre + n));
    CHECK(FRAME_SEQ(&p) == 7);

    /* Corrupted payload byte: rejected, CRC error counted. */
    memcpy(junk, f, n);
    junk[CC_HEADER_LEN + 1] ^= 0x40;
    frame_parser_reset(&p);
    p.crc_errors = 0;
    CHECK(!feed_all(&p, junk, n));
    CHECK(p.crc_errors == 1);

    /* Corrupt frame followed by a good one: parser recovers. */
    memcpy(junk + n, f, n);
    frame_parser_reset(&p);
    CHECK(feed_all(&p, junk, 2 * n));

    /* Oversize length field is rejected without reading 64 KB. */
    uint8_t big[] = { 0xA5, 0x01, 0x02, 0x00, 0xFF, 0xFF };
    frame_parser_reset(&p);
    CHECK(!feed_all(&p, big, sizeof big));
    CHECK(p.pos == 0);

    /* Max payload round trip; oversize refused by encoder. */
    static uint8_t maxpl[CC_MAX_PAYLOAD + 1];
    for (unsigned i = 0; i < sizeof maxpl; i++)
        maxpl[i] = (uint8_t)i;
    n = frame_encode(f, CC_PROMPT, 1, maxpl, CC_MAX_PAYLOAD);
    frame_parser_reset(&p);
    CHECK(feed_all(&p, f, n) && FRAME_LEN(&p) == CC_MAX_PAYLOAD);
    CHECK(frame_encode(f, CC_PROMPT, 1, maxpl, CC_MAX_PAYLOAD + 1) == 0);

    /* Known CRC-16/CCITT-FALSE check value. */
    CHECK(cc_crc16((const uint8_t *)"123456789", 9) == 0x29B1);
}

/* ---- payload ---------------------------------------------------------- */

static void test_payload(void)
{
    uint8_t b[8];
    pw_t w;
    pr_t r;
    char s[4];

    puts("payload");
    pw_init(&w, b, sizeof b);
    pw_u16(&w, 0xBEEF);
    pw_lstr(&w, "abcdefgh");
    CHECK(w.overflow && w.len == 8);

    pr_init(&r, b, 3);
    CHECK(pr_u16(&r) == 0xBEEF);
    pr_lstr(&r, s, sizeof s);         /* length 8 but only 1 byte left */
    CHECK(r.err);
    CHECK(strlen(s) <= 3);

    const uint8_t z[] = { 'h', 'i', 0, 'x' };
    pr_init(&r, z, sizeof z);
    pr_str(&r, s, sizeof s);
    CHECK(!r.err && !strcmp(s, "hi") && pr_u8(&r) == 'x');
    const uint8_t nz[] = { 'a', 'b', 'c', 'd', 'e' };
    pr_init(&r, nz, sizeof nz);
    pr_str(&r, s, sizeof s);          /* missing terminator */
    CHECK(r.err && !strcmp(s, "abc"));
}

/* ---- wrap ------------------------------------------------------------- */

static void test_wrap(void)
{
    uint16_t adv, len;
    const char *s;

    puts("wrap");
    s = "hello world";
    len = wrap_next(s, 11, 8, &adv);
    CHECK(len == 5 && adv == 6);

    s = "abcdefghij";
    len = wrap_next(s, 10, 4, &adv);
    CHECK(len == 4 && adv == 4);

    s = "ab\ncd";
    len = wrap_next(s, 5, 10, &adv);
    CHECK(len == 2 && adv == 3);

    s = "abcd efgh";
    len = wrap_next(s, 9, 4, &adv);   /* break exactly at a space */
    CHECK(len == 4 && adv == 5);

    s = "\n\nx";
    len = wrap_next(s, 3, 10, &adv);
    CHECK(len == 0 && adv == 1);

    /* Every input makes progress (no infinite layout loops). */
    const char *cases[] = { " ", "  a", "a  b", "\n", "x\n", "   long" };
    for (unsigned c = 0; c < 6; c++) {
        uint16_t n = (uint16_t)strlen(cases[c]), pos = 0, guard = 0;
        while (pos < n && guard++ < 50) {
            wrap_next(cases[c] + pos, n - pos, 2, &adv);
            CHECK(adv > 0);
            pos += adv;
        }
        CHECK(pos == n);
    }
}

/* ---- link + demo ------------------------------------------------------ */

static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static uint16_t stream_all(char *out, uint16_t cap)
{
    uint16_t off = 0;
    for (int guard = 0; guard < 500; guard++) {
        uint8_t pl[2] = { (uint8_t)off, (uint8_t)(off >> 8) };
        link_reply_t r;
        if (link_request(CC_STREAM, pl, 2, &r) != LINK_OK)
            return 0xFFFF;
        uint8_t flags = r.data[0];
        uint16_t roff = rd16(r.data + 1);
        uint16_t n = r.len - 3;
        CHECK(roff == off);
        CHECK(n <= CC_CHUNK_SIZE);
        if (off + n < cap) {
            memcpy(out + off, r.data + 3, n);
            off += n;
        }
        if ((flags & CC_STREAM_DONE) && n < CC_CHUNK_SIZE)
            break;
    }
    out[off] = '\0';
    return off;
}

static void test_link_demo(void)
{
    link_reply_t r;
    char text[2048];

    puts("link + demo responder");
    CHECK(link_open(LINK_MODE_DEMO));
    CHECK(link_hello() == LINK_OK);
    CHECK(g_link.up && (g_link.caps & CC_CAP_DEMO));
    CHECK(g_link.wifi_state == CC_WIFI_CONNECTED);

    CHECK(link_request(CC_PING, NULL, 0, &r) == LINK_OK && r.len == 3);

    /* Chat list holds the two seeded chats, newest first. */
    uint8_t page = 0;
    CHECK(link_request(CC_CHAT_LIST, &page, 1, &r) == LINK_OK);
    CHECK(r.data[0] == 2 && r.data[2] == 2);
    uint16_t newest = rd16(r.data + 3);

    /* New chat: prompt, then stream the reply to completion. */
    uint8_t pl[64];
    pw_t w;
    pw_init(&w, pl, sizeof pl);
    pw_u16(&w, 0);
    pw_text(&w, "explain derivatives");
    CHECK(link_request(CC_PROMPT, pl, w.len, &r) == LINK_OK);
    uint16_t id = rd16(r.data);
    CHECK(id > newest);

    /* A second prompt while answering is refused as BUSY. */
    CHECK(link_request(CC_PROMPT, pl, w.len, &r) == LINK_REMOTE_ERROR);
    CHECK(r.err_code == CC_ERR_BUSY);

    uint16_t n = stream_all(text, sizeof text);
    CHECK(n != 0xFFFF && n > 100);
    CHECK(strstr(text, "Power rule") != NULL);

    /* After DONE, the stored transcript has user + assistant messages. */
    uint8_t rq[4] = { (uint8_t)id, (uint8_t)(id >> 8), 0, 0 };
    char tr[1300];
    uint16_t got = 0, total = 0;
    do {
        rq[2] = (uint8_t)got; rq[3] = (uint8_t)(got >> 8);
        CHECK(link_request(CC_CHAT_READ, rq, 4, &r) == LINK_OK);
        total = rd16(r.data);
        memcpy(tr + got, r.data + 4, r.len - 4);
        got += r.len - 4;
    } while (got < total && r.len > 4);
    CHECK(got == total);
    CHECK(tr[0] == CC_ROLE_USER);
    CHECK(memchr(tr, CC_ROLE_ASSISTANT, total) != NULL);
    CHECK(total == 1 + strlen("explain derivatives") + 1 + n);

    /* Rename, then delete. */
    pw_init(&w, pl, sizeof pl);
    pw_u16(&w, id);
    pw_lstr(&w, "Calculus");
    CHECK(link_request(CC_CHAT_RENAME, pl, w.len, &r) == LINK_OK);
    uint8_t del[2] = { (uint8_t)id, (uint8_t)(id >> 8) };
    CHECK(link_request(CC_CHAT_DELETE, del, 2, &r) == LINK_OK);
    CHECK(link_request(CC_CHAT_DELETE, del, 2, &r) == LINK_REMOTE_ERROR);
    CHECK(r.err_code == CC_ERR_NOT_FOUND);

    /* Cancel mid-stream. */
    pw_init(&w, pl, sizeof pl);
    pw_u16(&w, 0);
    pw_text(&w, "long test");
    CHECK(link_request(CC_PROMPT, pl, w.len, &r) == LINK_OK);
    uint8_t s0[2] = { 0, 0 };
    CHECK(link_request(CC_STREAM, s0, 2, &r) == LINK_OK);
    CHECK(!(r.data[0] & CC_STREAM_DONE));
    CHECK(link_request(CC_CANCEL, NULL, 0, &r) == LINK_OK);
    n = stream_all(text, sizeof text);
    CHECK(n != 0xFFFF && n < 100);

    /* Wi-Fi scan: start, poll until done. */
    uint8_t start = 1;
    CHECK(link_request(CC_NET_SCAN, &start, 1, &r) == LINK_OK);
    CHECK(r.data[0] == CC_SCAN_RUNNING);
    start = 0;
    int polls = 0;
    do {
        CHECK(link_request(CC_NET_SCAN, &start, 1, &r) == LINK_OK);
    } while (r.data[0] == CC_SCAN_RUNNING && ++polls < 10);
    CHECK(r.data[0] == CC_SCAN_DONE && r.data[1] == 5);

    /* Wrong (short) password on a secured network -> FAILED. */
    pw_init(&w, pl, sizeof pl);
    pw_lstr(&w, "ESP_TEST");
    pw_lstr(&w, "short");
    CHECK(link_request(CC_NET_CONNECT, pl, w.len, &r) == LINK_OK);
    CHECK(link_request(CC_NET_STATUS, NULL, 0, &r) == LINK_OK);
    CHECK(r.data[0] == CC_WIFI_FAILED);

    /* Prompts are refused without Wi-Fi. */
    pw_init(&w, pl, sizeof pl);
    pw_u16(&w, 0);
    pw_text(&w, "hello");
    CHECK(link_request(CC_PROMPT, pl, w.len, &r) == LINK_REMOTE_ERROR);
    CHECK(r.err_code == CC_ERR_NO_WIFI);

    /* Good password -> connecting -> connected. */
    pw_init(&w, pl, sizeof pl);
    pw_lstr(&w, "ESP_TEST");
    pw_lstr(&w, "correct horse");
    CHECK(link_request(CC_NET_CONNECT, pl, w.len, &r) == LINK_OK);
    for (polls = 0; polls < 5; polls++)
        link_request(CC_NET_STATUS, NULL, 0, &r);
    CHECK(r.data[0] == CC_WIFI_CONNECTED);

    /* Settings: cycle the model. */
    pw_init(&w, pl, sizeof pl);
    pw_u8(&w, CC_SET_MODEL);
    pw_text(&w, "demo-precise");
    CHECK(link_request(CC_SETTING_SET, pl, w.len, &r) == LINK_OK);
    CHECK(r.len - 1 == strlen("demo-precise") &&
          !memcmp(r.data + 1, "demo-precise", r.len - 1));

    /* Setup: the demo ESP32 has the enrollment key (flags byte), so a name
     * and an empty PIN register it. */
    uint8_t act = CC_PAIR_ACT_STATUS;
    CHECK(link_request(CC_PAIR, &act, 1, &r) == LINK_OK);
    CHECK(r.len >= 5 && (r.data[r.len - 1] & CC_PAIR_FLAG_KEY));
    pw_init(&w, pl, sizeof pl);
    pw_u8(&w, CC_PAIR_ACT_REGISTER);
    pw_lstr(&w, "Desk CE");
    pw_lstr(&w, "");
    CHECK(link_request(CC_PAIR, pl, w.len, &r) == LINK_OK);
    CHECK(r.data[0] == CC_PAIR_PAIRED);

    /* Firmware: check -> available -> install -> ready -> current. */
    act = CC_FW_ACT_CHECK;
    CHECK(link_request(CC_FW_STATUS, &act, 1, &r) == LINK_OK && r.data[0] == CC_FW_AVAILABLE);
    act = CC_FW_ACT_INSTALL;
    CHECK(link_request(CC_FW_STATUS, &act, 1, &r) == LINK_OK && r.data[0] == CC_FW_DOWNLOADING);
    act = CC_FW_ACT_STATUS;
    for (polls = 0; polls < 15 && r.data[0] == CC_FW_DOWNLOADING; polls++)
        CHECK(link_request(CC_FW_STATUS, &act, 1, &r) == LINK_OK);
    CHECK(r.data[0] == CC_FW_READY && r.data[1] == 100);

    /* An available update is announced in the PING flags byte. */
    act = CC_FW_ACT_CHECK;
    CHECK(link_request(CC_FW_STATUS, &act, 1, &r) == LINK_OK && r.data[0] == CC_FW_AVAILABLE);
    CHECK(link_request(CC_PING, NULL, 0, &r) == LINK_OK);
    CHECK(r.len >= 3 && (r.data[2] & CC_FLAG_UPDATE));

    /* Factory reset needs the confirmation word. */
    CHECK(link_request(CC_FACTORY_RESET, (const uint8_t *)"ERAS", 4, &r) == LINK_REMOTE_ERROR);
    CHECK(r.err_code == CC_ERR_BAD_PAYLOAD);

    /* The retired phone-setup request is now unknown. */
    CHECK(link_request(0x14, &act, 1, &r) == LINK_REMOTE_ERROR);
    CHECK(r.err_code == CC_ERR_UNKNOWN_TYPE);

    /* Unknown request type -> ERROR, not a hang. */
    CHECK(link_request(0x5E, NULL, 0, &r) == LINK_REMOTE_ERROR);
    CHECK(r.err_code == CC_ERR_UNKNOWN_TYPE);

    /* SYSINFO is tab-separated text. */
    CHECK(link_request(CC_SYSINFO, NULL, 0, &r) == LINK_OK);
    CHECK(memchr(r.data, '\t', r.len) != NULL);

    link_close();
}

/* ---- retries over a lossy transport ---------------------------------- */

static int drop_next_reply;   /* drop the whole reply to the next N requests */
static int corrupt_next_reply;
static int reply_byte_index;
static int dropping;

static bool lossy_open(void) { return transport_demo.open(); }
static void lossy_close(void) { transport_demo.close(); }
static void lossy_wake(void) {}
static bool lossy_write(const uint8_t *d, size_t n)
{
    reply_byte_index = 0;
    dropping = 0;
    if (drop_next_reply > 0) {
        drop_next_reply--;
        dropping = 1;
    }
    return transport_demo.write(d, n);
}
static int lossy_read(void)
{
    int b = transport_demo.read();
    if (b < 0)
        return b;
    if (dropping)
        return -1;  /* byte lost on the wire */
    if (corrupt_next_reply && reply_byte_index++ == 8) {
        corrupt_next_reply--;
        return b ^ 0x01;
    }
    return b;
}

static void test_retries(void)
{
    link_reply_t r;

    puts("retries and duplicate suppression");
    /* Reuse the demo responder through a wrapper by swapping mode: the
     * link layer only knows the two built-in transports, so drive the
     * demo directly while intercepting bytes. */
    extern const transport_t transport_demo;
    static transport_t lossy;
    lossy = (transport_t){ "Lossy", lossy_open, lossy_close, lossy_wake,
                           lossy_write, lossy_read };

    /* link.c picks transports by mode; patch via a tiny shim. */
    extern void link_test_set_transport(const transport_t *t);
    link_test_set_transport(&lossy);
    CHECK(link_hello() == LINK_OK);

    /* Drop the reply to the first PROMPT attempt: the retry must return
     * the cached reply, not create a second user message. */
    uint8_t pl[32];
    pw_t w;
    pw_init(&w, pl, sizeof pl);
    pw_u16(&w, 0);
    pw_text(&w, "retry me");
    uint32_t retries0 = g_link_stats.retries;
    drop_next_reply = 1;
    CHECK(link_request(CC_PROMPT, pl, w.len, &r) == LINK_OK);
    CHECK(g_link_stats.retries == retries0 + 1);
    uint16_t id = (uint16_t)(r.data[0] | (r.data[1] << 8));

    char text[1500];
    CHECK(stream_all(text, sizeof text) != 0xFFFF);
    uint8_t rq[4] = { (uint8_t)id, (uint8_t)(id >> 8), 0, 0 };
    CHECK(link_request(CC_CHAT_READ, rq, 4, &r) == LINK_OK);
    int users = 0;
    for (uint16_t i = 4; i < r.len; i++)
        users += r.data[i] == CC_ROLE_USER;
    CHECK(users == 1);

    /* Corrupt one byte of a reply: CRC rejects it, retry succeeds. */
    uint32_t crc0 = g_link_stats.crc_errors;
    corrupt_next_reply = 1;
    CHECK(link_request(CC_PING, NULL, 0, &r) == LINK_OK);
    CHECK(g_link_stats.crc_errors == crc0 + 1);

    /* Total silence: times out after CC_RETRIES attempts, no hang. */
    drop_next_reply = 3;
    CHECK(link_request(CC_PING, NULL, 0, &r) == LINK_TIMEOUT);
    drop_next_reply = 0;
    CHECK(link_request(CC_PING, NULL, 0, &r) == LINK_OK);

    link_close();
}

int main(void)
{
    test_frames();
    test_payload();
    test_wrap();
    test_link_demo();
    test_retries();

    if (failures) {
        printf("%d check(s) FAILED\n", failures);
        return 1;
    }
    printf("all %d host checks passed\n", checks);
    return 0;
}
