import XCTest
@testable import CalcChatProtocol

final class ProtocolTests: XCTestCase {
    func testCrcCheckValue() {
        XCTAssertEqual(crc16(Array("123456789".utf8)), 0x29B1)
    }

    // Same bytes as shared/frame.c and firmware/tools/calcsim.py produce.
    func testFrameMatchesCAndPython() {
        let f = Frame(type: 0x02, seq: 7, payload: Array("hello".utf8)).encoded()
        XCTAssertEqual(f.map { String(format: "%02x", $0) }.joined(), "a5010207050068656c6c6fc635")
    }

    func testParserResyncsAndCountsCrcErrors() {
        let good = Frame(type: 2, seq: 7, payload: Array("hello".utf8)).encoded()
        var p = FrameParser()
        let junk: [UInt8] = [0x00, 0xA5, 0x09, 0xA5, 0x01, 0xFF, 0xFF, 0x13]
        let got = (junk + good).compactMap { p.feed($0) }
        XCTAssertEqual(got, [Frame(type: 2, seq: 7, payload: Array("hello".utf8))])

        var bad = good
        bad[7] ^= 0x40
        var q = FrameParser()
        let got2 = (bad + good).compactMap { q.feed($0) }
        XCTAssertEqual(got2.count, 1)
        XCTAssertEqual(q.crcErrors, 1)
    }

    func testPayloadRoundTrip() {
        var w = PayloadWriter()
        w.u8(1); w.u16(0xBEEF); w.u32(0x1234_5678); w.lstr("ssid"); w.raw(Array("ip".utf8) + [0])
        var r = PayloadReader(w.bytes)
        XCTAssertEqual(r.u8(), 1)
        XCTAssertEqual(r.u16(), 0xBEEF)
        XCTAssertEqual(r.u32(), 0x1234_5678)
        XCTAssertEqual(r.lstr(), "ssid")
        XCTAssertEqual(r.str(), "ip")
        XCTAssertFalse(r.failed)
        _ = r.u8()
        XCTAssertTrue(r.failed)
    }

    func testAsciiOnlyText() {
        var w = PayloadWriter()
        w.text("café π")
        XCTAssertEqual(String(decoding: w.bytes, as: UTF8.self), "caf? ?")
    }
}
