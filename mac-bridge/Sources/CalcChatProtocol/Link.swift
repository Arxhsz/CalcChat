// Request engine: the Mac is the master, like the calculator. Each request
// is retried with the same sequence number; the ESP32 replays its cached
// reply for a repeat, so retries never run a request twice.
import Foundation

public struct RemoteError: LocalizedError {
    public let code: UInt8
    public let message: String
    public var errorDescription: String? { message.isEmpty ? "ESP32 error \(code)" : message }
}

public enum LinkError: LocalizedError {
    case timeout, unexpected(UInt8), notOpen

    public var errorDescription: String? {
        switch self {
        case .timeout: return "The ESP32 did not answer."
        case .unexpected(let t): return String(format: "Unexpected reply type 0x%02X.", t)
        case .notOpen: return "Not connected."
        }
    }
}

public struct Hello {
    public var firmware: String
    public var caps: UInt16
    public var wifi: UInt8
}

// Not thread-safe by design: the app drives it from one serial queue.
public final class Link: @unchecked Sendable {
    public let port: SerialPort
    private var seq: UInt8 = 0
    private var parser = FrameParser()
    public private(set) var stats = (requests: 0, retries: 0, timeouts: 0)
    // Called with any bytes outside frames (ESP32 console text on its own USB).
    public var onText: ((String) -> Void)?

    public init(port: SerialPort) { self.port = port }

    public var crcErrors: Int { parser.crcErrors }

    public func request(_ type: Proto.MsgType, _ payload: [UInt8] = [],
                        timeout: TimeInterval = 0.6, retries: Int = 3) throws -> [UInt8] {
        guard port.isOpen else { throw LinkError.notOpen }
        seq &+= 1
        let frame = Frame(type: type.rawValue, seq: seq, payload: payload).encoded()
        stats.requests += 1
        for attempt in 0..<retries {
            if attempt > 0 { stats.retries += 1 }
            parser.reset()
            try port.write(frame)
            let end = Date().addingTimeInterval(timeout)
            var text: [UInt8] = []
            while Date() < end {
                for b in try port.read(timeout: end.timeIntervalSinceNow) {
                    if let f = parser.feed(b) {
                        guard f.seq == seq else { continue }   // stale reply
                        flushText(&text)
                        if f.type == Proto.MsgType.error.rawValue {
                            var r = PayloadReader(f.payload)
                            let code = r.u8()
                            throw RemoteError(code: code, message: String(decoding: r.rest(), as: UTF8.self))
                        }
                        guard f.type == type.rawValue | 0x80 else { throw LinkError.unexpected(f.type) }
                        return f.payload
                    } else if b != Proto.sof, b == 0x0A || (b >= 0x20 && b < 0x7F) {
                        text.append(b)
                    }
                }
            }
            flushText(&text)
        }
        stats.timeouts += 1
        throw LinkError.timeout
    }

    private func flushText(_ t: inout [UInt8]) {
        if !t.isEmpty, let cb = onText { cb(String(decoding: t, as: UTF8.self)) }
        t.removeAll()
    }

    // HELLO, retried for a few seconds (the ESP32 may be waking from sleep).
    public func hello(tries: Int = 4) throws -> Hello {
        var last: Error = LinkError.timeout
        for _ in 0..<tries {
            do {
                var w = PayloadWriter()
                w.u8(Proto.version)
                w.u8(Proto.modelHost)
                w.raw(Array("bridge-mac".utf8) + [0])
                var r = PayloadReader(try request(.hello, w.bytes))
                _ = r.u8()
                let fw = "\(r.u8()).\(r.u8()).\(r.u8())"
                let caps = r.u16()
                return Hello(firmware: fw, caps: caps, wifi: r.u8())
            } catch LinkError.timeout {
                last = LinkError.timeout
            }
        }
        throw last
    }
}
