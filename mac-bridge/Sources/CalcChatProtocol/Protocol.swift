// CalcChat protocol v1 (docs/protocol.md, shared/calcchat_protocol.h).
import Foundation

public enum Proto {
    public static let sof: UInt8 = 0xA5
    public static let version: UInt8 = 1
    public static let headerLen = 6
    public static let maxPayload = 600
    public static let fwBlock = 512

    public enum MsgType: UInt8 {
        case hello = 0x01, ping = 0x02, sleep = 0x03, sysinfo = 0x04, factoryReset = 0x05
        case netStatus = 0x10, netScan = 0x11, netSaved = 0x12, netForget = 0x13
        case netConnect = 0x15, pair = 0x16
        case chatList = 0x20, chatRead = 0x21, chatRename = 0x22, chatDelete = 0x23
        case prompt = 0x30, stream = 0x31, cancel = 0x32
        case settingGet = 0x40, settingSet = 0x41
        case fwStatus = 0x50, fwBegin = 0x52, fwData = 0x53, fwEnd = 0x54, fwAbort = 0x55
        case error = 0xFF
    }

    public static let modelHost: UInt8 = 3

    public enum Cap {
        public static let wifi: UInt16 = 0x0001, chatStore: UInt16 = 0x0002
        public static let streaming: UInt16 = 0x0004, ota: UInt16 = 0x0010
        public static let pairing: UInt16 = 0x0020, factoryReset: UInt16 = 0x0040
        public static let demo: UInt16 = 0x8000
    }

    public enum Stream {
        public static let done: UInt8 = 1, error: UInt8 = 2, truncated: UInt8 = 4, idle: UInt8 = 8
    }

    public enum Setting: UInt8 {
        case model = 1, modelOptions = 2, sleepMinutes = 3, streaming = 4
    }

    public static func wifiText(_ s: UInt8) -> String {
        ["Off", "Not set up", "Connecting", "Connected", "Failed", "Setup mode"][safe: Int(s)] ?? "Unknown"
    }
}

extension Array {
    subscript(safe i: Int) -> Element? { indices.contains(i) ? self[i] : nil }
}

// CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF.
public func crc16(_ data: some Sequence<UInt8>) -> UInt16 {
    var crc: UInt16 = 0xFFFF
    for b in data {
        crc ^= UInt16(b) << 8
        for _ in 0..<8 { crc = crc & 0x8000 != 0 ? (crc << 1) ^ 0x1021 : crc << 1 }
    }
    return crc
}

public struct Frame: Equatable {
    public var type: UInt8
    public var seq: UInt8
    public var payload: [UInt8]

    public init(type: UInt8, seq: UInt8, payload: [UInt8] = []) {
        self.type = type
        self.seq = seq
        self.payload = payload
    }

    public func encoded() -> [UInt8] {
        precondition(payload.count <= Proto.maxPayload)
        let n = UInt16(payload.count)
        var body: [UInt8] = [Proto.version, type, seq, UInt8(n & 0xFF), UInt8(n >> 8)] + payload
        let c = crc16(body)
        body.insert(Proto.sof, at: 0)
        return body + [UInt8(c & 0xFF), UInt8(c >> 8)]
    }
}

// Incremental receiver with SOF resynchronisation (mirrors shared/frame.c).
public struct FrameParser {
    private var buf: [UInt8] = []
    public private(set) var crcErrors = 0

    public init() {}

    public mutating func reset() { buf.removeAll(keepingCapacity: true) }

    public mutating func feed(_ b: UInt8) -> Frame? {
        if buf.isEmpty && b != Proto.sof { return nil }
        buf.append(b)
        while true {
            if buf.count < 2 { return nil }
            if buf[1] != Proto.version { resync(); continue }
            if buf.count < Proto.headerLen { return nil }
            let n = Int(buf[4]) | Int(buf[5]) << 8
            if n > Proto.maxPayload { resync(); continue }
            if buf.count < Proto.headerLen + n + 2 { return nil }
            let want = UInt16(buf[6 + n]) | UInt16(buf[7 + n]) << 8
            if crc16(buf[1..<(6 + n)]) == want {
                let f = Frame(type: buf[2], seq: buf[3], payload: Array(buf[6..<(6 + n)]))
                buf.removeAll(keepingCapacity: true)
                return f
            }
            crcErrors += 1
            resync()
        }
    }

    private mutating func resync() {
        if let i = buf.dropFirst().firstIndex(of: Proto.sof) {
            buf.removeFirst(i)
        } else {
            buf.removeAll(keepingCapacity: true)
        }
    }
}

// Little-endian payload writer / bounds-checked reader (shared/payload.c).
public struct PayloadWriter {
    public private(set) var bytes: [UInt8] = []
    public init() {}
    public mutating func u8(_ v: UInt8) { bytes.append(v) }
    public mutating func u16(_ v: UInt16) { bytes += [UInt8(v & 0xFF), UInt8(v >> 8)] }
    public mutating func u32(_ v: UInt32) { u16(UInt16(v & 0xFFFF)); u16(UInt16(v >> 16)) }
    public mutating func raw(_ b: [UInt8]) { bytes += b }
    public mutating func text(_ s: String) { bytes += Array(s.asciiSafe.utf8) }
    public mutating func lstr(_ s: String) {
        let b = Array(s.asciiSafe.utf8.prefix(255))
        bytes.append(UInt8(b.count))
        bytes += b
    }
}

public struct PayloadReader {
    private let b: [UInt8]
    private var i = 0
    public private(set) var failed = false

    public init(_ bytes: [UInt8]) { b = bytes }

    public var remaining: Int { b.count - i }

    public mutating func u8() -> UInt8 {
        guard i < b.count else { failed = true; return 0 }
        defer { i += 1 }
        return b[i]
    }
    public mutating func i8() -> Int8 { Int8(bitPattern: u8()) }
    public mutating func u16() -> UInt16 { UInt16(u8()) | UInt16(u8()) << 8 }
    public mutating func u32() -> UInt32 { UInt32(u16()) | UInt32(u16()) << 16 }
    public mutating func str() -> String {
        guard let end = b[i...].firstIndex(of: 0) else { failed = true; i = b.count; return "" }
        defer { i = end + 1 }
        return String(decoding: b[i..<end], as: UTF8.self)
    }
    public mutating func lstr() -> String {
        let n = Int(u8())
        guard i + n <= b.count else { failed = true; i = b.count; return "" }
        defer { i += n }
        return String(decoding: b[i..<(i + n)], as: UTF8.self)
    }
    public mutating func rest() -> [UInt8] {
        defer { i = b.count }
        return Array(b[i...])
    }
}

extension String {
    // The calculator shows ASCII only.
    var asciiSafe: String {
        String(unicodeScalars.map { $0.isASCII && $0.value >= 0x20 || $0 == "\n" ? Character($0) : "?" })
    }
}
