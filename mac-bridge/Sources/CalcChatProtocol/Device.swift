// Typed requests on top of Link.
import CryptoKit
import Foundation

public struct NetStatus { public var state: UInt8; public var rssi: Int8; public var ssid: String; public var ip: String }
public struct ScanResult: Identifiable, Hashable { public var id: String { ssid }; public var ssid: String; public var rssi: Int8; public var secure: Bool }
public struct SavedNet: Identifiable, Hashable { public var id: UInt8 { index }; public var index: UInt8; public var ssid: String }
public struct PairStatus { public var state: UInt8; public var code: String; public var name: String; public var message: String }
public struct FwStatus { public var state: UInt8; public var percent: UInt8; public var current: String; public var available: String; public var message: String }
public struct ChatSummary: Identifiable, Hashable { public var id: UInt16; public var title: String }

public enum PairState: UInt8 { case none = 0, request, waiting, paired, failed }
public enum FwState: UInt8 { case idle = 0, checking, current, available, downloading, ready, failed, staged }

public extension Link {
    func sysinfo() throws -> [(String, String)] {
        let text = String(decoding: try request(.sysinfo), as: UTF8.self)
        return text.split(separator: "\n").map {
            let p = $0.split(separator: "\t", maxSplits: 1)
            return (String(p.first ?? ""), p.count > 1 ? String(p[1]) : "")
        }
    }

    func netStatus() throws -> NetStatus {
        var r = PayloadReader(try request(.netStatus))
        return NetStatus(state: r.u8(), rssi: r.i8(), ssid: r.str(), ip: r.str())
    }

    func scan() throws -> [ScanResult] {
        var pl = try request(.netScan, [1])
        let end = Date().addingTimeInterval(15)
        while pl.first == 1, Date() < end {
            Thread.sleep(forTimeInterval: 0.4)
            pl = try request(.netScan, [0])
        }
        var r = PayloadReader(pl)
        guard r.u8() == 0 else { return [] }
        return (0..<Int(r.u8())).map { _ in
            let rssi = r.i8(), sec = r.u8() != 0
            return ScanResult(ssid: r.lstr(), rssi: rssi, secure: sec)
        }
    }

    func saved() throws -> [SavedNet] {
        var r = PayloadReader(try request(.netSaved))
        return (0..<Int(r.u8())).map { _ in
            let idx = r.u8(); _ = r.u8()
            return SavedNet(index: idx, ssid: r.lstr())
        }
    }

    func connect(ssid: String, password: String) throws {
        var w = PayloadWriter()
        w.lstr(ssid)
        w.lstr(password)
        _ = try request(.netConnect, w.bytes)
    }

    func forget(_ index: UInt8) throws { _ = try request(.netForget, [index]) }

    func pair(_ action: UInt8) throws -> PairStatus {
        var r = PayloadReader(try request(.pair, [action]))
        return PairStatus(state: r.u8(), code: r.str(), name: r.str(), message: r.str())
    }

    // Protocol-level REGISTER (used by tests; the app itself never sets up a
    // calculator). Empty pin = use the ESP32's enrollment key.
    func register(name: String, pin: String) throws -> PairStatus {
        var w = PayloadWriter()
        w.u8(4)
        w.lstr(name)
        w.lstr(pin)
        var r = PayloadReader(try request(.pair, w.bytes))
        return PairStatus(state: r.u8(), code: r.str(), name: r.str(), message: r.str())
    }

    func fw(_ action: UInt8) throws -> FwStatus {
        var r = PayloadReader(try request(.fwStatus, [action]))
        return FwStatus(state: r.u8(), percent: r.u8(), current: r.str(), available: r.str(), message: r.str())
    }

    func setting(_ key: Proto.Setting, set value: String? = nil) throws -> String {
        var w = PayloadWriter()
        w.u8(key.rawValue)
        if let value { w.text(value) }
        var r = PayloadReader(try request(value == nil ? .settingGet : .settingSet, w.bytes))
        _ = r.u8()
        return String(decoding: r.rest(), as: UTF8.self)
    }

    func chats() throws -> [ChatSummary] {
        var out: [ChatSummary] = []
        for page in UInt8(0)..<3 {
            var r = PayloadReader(try request(.chatList, [page]))
            let total = Int(r.u8()); _ = r.u8()
            for _ in 0..<Int(r.u8()) {
                let id = r.u16()
                out.append(ChatSummary(id: id, title: r.lstr()))
            }
            if out.count >= total { break }
        }
        return out
    }

    // Transcript as (isUser, text) messages.
    func readChat(_ id: UInt16) throws -> [(Bool, String)] {
        var data: [UInt8] = []
        var off: UInt16 = 0
        while true {
            var w = PayloadWriter()
            w.u16(id)
            w.u16(off)
            var r = PayloadReader(try request(.chatRead, w.bytes))
            let total = r.u16(); _ = r.u16()
            let chunk = r.rest()
            data += chunk
            off &+= UInt16(chunk.count)
            if chunk.isEmpty || off >= total { break }
        }
        var msgs: [(Bool, String)] = []
        for b in data {
            if b == 1 || b == 2 { msgs.append((b == 1, "")) }
            else if !msgs.isEmpty { msgs[msgs.count - 1].1.append(Character(UnicodeScalar(b))) }
        }
        return msgs
    }

    // Sends a prompt and streams the reply through `onText`. Returns the chat id.
    func ask(_ prompt: String, chat: UInt16, onText: (String) -> Void,
             cancelled: () -> Bool = { false }) throws -> UInt16 {
        var w = PayloadWriter()
        w.u16(chat)
        w.text(String(prompt.prefix(512)))
        var r = PayloadReader(try request(.prompt, w.bytes))
        let id = r.u16()
        var off: UInt16 = 0
        while true {
            if cancelled() { _ = try? request(.cancel); return id }
            var s = PayloadWriter()
            s.u16(off)
            var rr = PayloadReader(try request(.stream, s.bytes))
            let flags = rr.u8(), at = rr.u16()
            let data = rr.rest()
            if at == off, !data.isEmpty {
                let text = String(decoding: data, as: UTF8.self)
                onText(flags & Proto.Stream.error != 0 ? "\n[error] " + text : text)
                off &+= UInt16(data.count)
            }
            if flags & (Proto.Stream.done | Proto.Stream.idle) != 0 && data.count < 128 { return id }
            if data.count < 128 { Thread.sleep(forTimeInterval: 0.15) }
        }
    }

    // Uploads an ESP32 app image over this link (SHA-256 checked on the ESP32).
    func uploadFirmware(_ image: [UInt8], progress: (Double) -> Void,
                        cancelled: () -> Bool = { false }) throws {
        guard image.count > 64 * 1024, image.first == 0xE9 else {
            throw RemoteError(code: 0, message: "That file is not an ESP32 app image (firmware.bin).")
        }
        var w = PayloadWriter()
        w.u32(UInt32(image.count))
        w.raw(Array(SHA256.hash(data: Data(image))))
        _ = try request(.fwBegin, w.bytes, timeout: 4)
        var off = 0
        do {
            while off < image.count {
                if cancelled() { throw CancellationError() }
                var d = PayloadWriter()
                d.u32(UInt32(off))
                d.raw(Array(image[off..<min(off + Proto.fwBlock, image.count)]))
                var r = PayloadReader(try request(.fwData, d.bytes, timeout: 1.5, retries: 5))
                off = Int(r.u32())
                progress(Double(off) / Double(image.count))
            }
            _ = try request(.fwEnd, timeout: 8)
        } catch {
            _ = try? request(.fwAbort)
            throw error
        }
    }

    func factoryReset() throws { _ = try request(.factoryReset, Array("ERASE".utf8)) }
}
