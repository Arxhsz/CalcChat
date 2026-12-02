// TI DUSB: sends programs and app variables (.8xp / .8xv) to a TI-84 Plus CE
// over its USB port, the way TI Connect CE does. Used to install or update
// CALCHAT from the Mac. The calculator must be on its home screen (not in
// CalcChat's USB bridge mode, which makes it a serial port instead).
//
// Packet layout follows TI's DUSB protocol as implemented by tilibs and
// ticalc-usb: raw packets (u32 size BE, u8 type, data) carry virtual packets
// (u32 size BE, u16 type BE, data); every raw packet is acknowledged.
import Foundation
import IOKit
import IOUSBHost

public enum TILinkError: Error, LocalizedError {
    case notFound, open(String), io(String), protocolError(String), badFile(String)

    public var errorDescription: String? {
        switch self {
        case .notFound: return "No TI-84 Plus CE found on USB. Plug it in and go to its home screen."
        case .open(let m): return "Could not open the calculator's USB: \(m). Quit TI Connect CE if it is running."
        case .io(let m): return "USB transfer failed: \(m)"
        case .protocolError(let m): return "The calculator answered unexpectedly: \(m)"
        case .badFile(let m): return "Not a calculator file: \(m)"
        }
    }
}

/// One variable from a .8xp/.8xv file.
public struct TIVariable {
    public let name: [UInt8]       // up to 8 bytes, calculator charset
    public let type: UInt8         // 0x05/0x06 program, 0x15 appvar
    public let archived: Bool
    public let version: UInt8
    public let data: Data

    public var displayName: String { String(decoding: name, as: UTF8.self) }

    /// Parses a TI-83 Plus family file (**TI83F*). Returns its variables.
    public static func parse(_ file: Data) throws -> [TIVariable] {
        let b = [UInt8](file)
        guard b.count >= 57, Array(b[0..<8]) == Array("**TI83F*".utf8) else {
            throw TILinkError.badFile("missing **TI83F* header")
        }
        let dataLen = Int(b[53]) | Int(b[54]) << 8
        guard 55 + dataLen + 2 <= b.count else { throw TILinkError.badFile("truncated") }
        // Checksum: low 16 bits of the sum of the data section.
        let sum = b[55..<(55 + dataLen)].reduce(0) { ($0 + Int($1)) & 0xFFFF }
        let want = Int(b[55 + dataLen]) | Int(b[56 + dataLen]) << 8
        guard sum == want else { throw TILinkError.badFile("checksum mismatch") }

        var out: [TIVariable] = []
        var i = 55
        while i < 55 + dataLen {
            let headLen = Int(b[i]) | Int(b[i + 1]) << 8          // 0x0B or 0x0D
            let len = Int(b[i + 2]) | Int(b[i + 3]) << 8
            let type = b[i + 4]
            var name = Array(b[(i + 5)..<(i + 13)])
            while name.last == 0 { name.removeLast() }
            let version: UInt8 = headLen >= 0x0D ? b[i + 13] : 0
            let flag: UInt8 = headLen >= 0x0D ? b[i + 14] : 0
            let start = i + 2 + headLen + 2
            guard start + len <= b.count else { throw TILinkError.badFile("bad entry") }
            out.append(TIVariable(name: name, type: type, archived: flag & 0x80 != 0,
                                  version: version, data: Data(b[start..<(start + len)])))
            i = start + len
        }
        guard !out.isEmpty else { throw TILinkError.badFile("no variables") }
        return out
    }
}

public final class TILink {
    public static let vendor = 0x0451, productCE = 0xE008

    private let device: IOUSBHostDevice
    private let iface: IOUSBHostInterface
    private let pipeIn: IOUSBHostPipe
    private let pipeOut: IOUSBHostPipe
    private var bufSize = 1023

    private static func deviceMatch() -> CFMutableDictionary {
        IOUSBHostDevice.__createMatchingDictionary(
            withVendorID: NSNumber(value: vendor), productID: NSNumber(value: productCE), bcdDevice: nil,
            deviceClass: nil, deviceSubclass: nil, deviceProtocol: nil, speed: nil,
            productIDArray: nil).takeRetainedValue()
    }

    private static func interfaceMatch() -> CFMutableDictionary {
        IOUSBHostInterface.__createMatchingDictionary(
            withVendorID: NSNumber(value: vendor), productID: NSNumber(value: productCE), bcdDevice: nil,
            interfaceNumber: 0, configurationValue: nil, interfaceClass: nil, interfaceSubclass: nil,
            interfaceProtocol: nil, speed: nil, productIDArray: nil).takeRetainedValue()
    }

    /// Is a TI-84 Plus CE plugged in (and not in CalcChat's bridge mode)?
    public static func present() -> Bool {
        let s = IOServiceGetMatchingService(kIOMainPortDefault, deviceMatch())
        defer { if s != 0 { IOObjectRelease(s) } }
        return s != 0
    }

    public init() throws {
        let ds = IOServiceGetMatchingService(kIOMainPortDefault, Self.deviceMatch())
        guard ds != 0 else { throw TILinkError.notFound }
        defer { IOObjectRelease(ds) }
        do {
            device = try IOUSBHostDevice(__ioService: ds, options: [], queue: nil, interestHandler: nil)
        } catch {
            throw TILinkError.open(error.localizedDescription)
        }
        // Make sure configuration 1 is selected so the interface exists.
        try? device.__configure(withValue: 1, matchInterfaces: true)

        var ifs: io_service_t = 0
        for _ in 0..<20 {
            ifs = IOServiceGetMatchingService(kIOMainPortDefault, Self.interfaceMatch())
            if ifs != 0 { break }
            Thread.sleep(forTimeInterval: 0.1)
        }
        guard ifs != 0 else { device.destroy(); throw TILinkError.open("no USB interface") }
        defer { IOObjectRelease(ifs) }
        do {
            iface = try IOUSBHostInterface(__ioService: ifs, options: [], queue: nil, interestHandler: nil)
            pipeOut = try iface.copyPipe(withAddress: 0x02)
            pipeIn = try iface.copyPipe(withAddress: 0x81)
        } catch {
            device.destroy()
            throw TILinkError.open(error.localizedDescription)
        }
        try negotiate()
    }

    deinit {
        iface.destroy()
        device.destroy()
    }

    // MARK: raw packets

    private func write(_ bytes: [UInt8]) throws {
        let d = NSMutableData(bytes: bytes, length: bytes.count)
        var n: UInt = 0
        do {
            try pipeOut.__sendIORequest(with: d, bytesTransferred: &n, completionTimeout: 5)
        } catch {
            throw TILinkError.io(error.localizedDescription)
        }
    }

    private func read() throws -> (type: UInt8, data: [UInt8]) {
        let d = NSMutableData(length: 1024)!
        var n: UInt = 0
        do {
            try pipeIn.__sendIORequest(with: d, bytesTransferred: &n, completionTimeout: 10)
        } catch {
            throw TILinkError.io(error.localizedDescription)
        }
        let b = [UInt8](Data(bytes: d.bytes, count: Int(n)))
        guard b.count >= 5 else { throw TILinkError.protocolError("short packet") }
        return (b[4], Array(b[5...]))
    }

    private func raw(_ type: UInt8, _ data: [UInt8]) -> [UInt8] {
        be32(data.count) + [type] + data
    }

    private func negotiate() throws {
        try write(raw(1, be32(0x400)))               // BUF_SIZE_REQ
        let r = try read()
        guard r.type == 2, r.data.count >= 4 else { throw TILinkError.protocolError("buffer size") }
        bufSize = Int(r.data[0]) << 24 | Int(r.data[1]) << 16 | Int(r.data[2]) << 8 | Int(r.data[3])
    }

    // MARK: virtual packets

    private func send(_ vtype: UInt16, _ data: [UInt8] = []) throws {
        let v = be32(data.count) + [UInt8(vtype >> 8), UInt8(vtype & 0xFF)] + data
        let chunk = max(16, bufSize - 5)
        var i = 0
        repeat {
            let part = Array(v[i..<min(v.count, i + chunk)])
            i += part.count
            try write(raw(i >= v.count ? 4 : 3, part))      // VIRT_DATA(_LAST)
            let ack = try read()
            guard ack.type == 5 else { throw TILinkError.protocolError("no ack (raw \(ack.type))") }
        } while i < v.count
    }

    private func receive() throws -> (type: UInt16, data: [UInt8]) {
        var buf: [UInt8] = []
        while true {
            let r = try read()
            buf += r.data
            try write(raw(5, [0xE0, 0x00]))                 // ack
            if r.type == 4 { break }
            guard r.type == 3 else { throw TILinkError.protocolError("raw \(r.type)") }
        }
        guard buf.count >= 6 else { throw TILinkError.protocolError("short virtual packet") }
        return (UInt16(buf[4]) << 8 | UInt16(buf[5]), Array(buf[6...]))
    }

    private func expect(_ vtype: UInt16) throws -> [UInt8] {
        while true {
            let p = try receive()
            if p.type == 0xBB00 { continue }                 // DELAY_ACK: keep waiting
            if p.type == vtype { return p.data }
            if p.type == 0xEE00 {
                throw TILinkError.protocolError("error \(p.data.map { String(format: "%02x", $0) }.joined())")
            }
            throw TILinkError.protocolError(String(format: "packet %04x", p.type))
        }
    }

    // MARK: public

    /// Checks the calculator is on its home screen and ready.
    public func ping() throws {
        try send(0x0001, [0, 3, 0, 1, 0, 0, 0, 0, 0x07, 0xD0])   // PING, normal mode
        _ = try expect(0x0012)                                    // MODE_SET
    }

    /// Free RAM and archive, in bytes.
    public func freeMemory() throws -> (ram: Int, archive: Int) {
        try send(0x0007, [0, 2, 0, 0x0E, 0, 0x11])               // PARM_REQ free RAM, free flash
        let d = try expect(0x0008)
        var ram = 0, flash = 0, i = 2
        for _ in 0..<(Int(d[0]) << 8 | Int(d[1])) {
            let id = Int(d[i]) << 8 | Int(d[i + 1])
            let ok = d[i + 2] == 0
            let size = Int(d[i + 3]) << 8 | Int(d[i + 4])
            let v = d[(i + 5)..<(i + 5 + size)].reduce(0) { $0 << 8 | Int($1) }
            if ok && id == 0x0E { ram = v }
            if ok && id == 0x11 { flash = v }
            i += 5 + size
        }
        return (ram, flash)
    }

    /// Sends one variable (replacing one with the same name).
    public func send(_ v: TIVariable) throws {
        var d: [UInt8] = []
        d += [UInt8(v.name.count >> 8), UInt8(v.name.count & 0xFF)] + v.name + [0]
        d += be32(v.data.count)
        d += [1]                                              // silent transfer
        d += [0, 3]                                           // 3 attributes
        d += [0, 2, 0, 4] + be32(0xF007_0000 + Int(v.type))   // VAR_TYPE
        d += [0, 3, 0, 1, v.archived ? 1 : 0]                 // ARCHIVED
        d += [0, 8, 0, 4] + be32(Int(v.version))              // VAR_VERSION
        try send(0x000B, d)                                   // RTS
        _ = try expect(0xAA00)
        try send(0x000D, [UInt8](v.data))                     // VAR_CNTS
        _ = try expect(0xAA00)
        try send(0xDD00)                                      // EOT
    }

    /// Sends every variable in a .8xp/.8xv file.
    public func send(file: Data, progress: ((Int, Int) -> Void)? = nil) throws {
        let vars = try TIVariable.parse(file)
        try ping()
        for (n, v) in vars.enumerated() {
            progress?(n, vars.count)
            try send(v)
        }
        progress?(vars.count, vars.count)
    }
}

private func be32(_ v: Int) -> [UInt8] {
    [UInt8(truncatingIfNeeded: v >> 24), UInt8(truncatingIfNeeded: v >> 16),
     UInt8(truncatingIfNeeded: v >> 8), UInt8(truncatingIfNeeded: v)]
}
