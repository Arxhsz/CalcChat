import XCTest
@testable import CalcChatProtocol

/// Drives the same library calls the Mac app's buttons make, against the
/// virtual ESP32 (firmware/tools/vesp32.py) and the live gateway.
/// Runs only when CALCCHAT_E2E=1 and the virtual port exists; the setup PIN
/// comes from CALCCHAT_PIN (never hard-coded).
final class VirtualDeviceTests: XCTestCase {
    func testFullFlowThroughTheAppLibrary() throws {
        let env = ProcessInfo.processInfo.environment
        guard env["CALCCHAT_E2E"] == "1", let pin = env["CALCCHAT_PIN"],
              FileManager.default.fileExists(atPath: "/tmp/calcchat-vesp32") else {
            throw XCTSkip("set CALCCHAT_E2E=1 and CALCCHAT_PIN, and run vesp32.py")
        }
        let port = SerialPort(path: "/tmp/calcchat-vesp32")
        try port.open()
        let link = Link(port: port)

        let hello = try link.hello()
        print("  hello: firmware \(hello.firmware), wifi \(Proto.wifiText(hello.wifi))")

        let nets = try link.scan()
        XCTAssertTrue(nets.contains { $0.ssid == "HomeNet-2G" })
        print("  scan: \(nets.map(\.ssid).joined(separator: ", "))")
        try link.connect(ssid: "HomeNet-2G", password: "calcchat")
        var st = try link.netStatus()
        for _ in 0..<20 where st.state != 3 { Thread.sleep(forTimeInterval: 0.5); st = try link.netStatus() }
        XCTAssertEqual(st.state, 3)
        print("  wifi: connected to \(st.ssid)")

        _ = try link.register(name: "Mac E2E", pin: pin)
        var p = try link.pair(0)
        for _ in 0..<30 where p.state == 1 { Thread.sleep(forTimeInterval: 0.5); p = try link.pair(0) }
        XCTAssertEqual(p.state, PairState.paired.rawValue, p.message)
        print("  setup: registered as \(p.name)")

        var reply = ""
        _ = try link.ask("Say hello in exactly two words.", chat: 0, onText: { reply += $0 })
        XCTAssertFalse(reply.isEmpty)
        print("  chat: \(reply.trimmingCharacters(in: .whitespacesAndNewlines))")
        XCTAssertGreaterThanOrEqual(try link.chats().count, 1)

        let info = try link.sysinfo()
        XCTAssertTrue(info.contains { $0.0 == "Paired" && $0.1 == "Mac E2E" })
        let f = try link.fw(0)
        print("  firmware: running \(f.current)")

        try link.factoryReset()
        Thread.sleep(forTimeInterval: 1.5)
        _ = try link.hello()
        XCTAssertEqual(try link.pair(0).state, PairState.none.rawValue)
        print("  factory reset: done")
    }
}
