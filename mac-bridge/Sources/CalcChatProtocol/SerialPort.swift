// Raw serial port (POSIX termios). The CE's bridge and the ESP32-S3 both
// show up as /dev/cu.usbmodem*; the CDC link ignores the baud rate, but it
// is set to 115200 for USB-UART adapters too.
import Darwin
import Foundation

public enum SerialError: LocalizedError {
    case open(String, Int32)
    case io(Int32)

    public var errorDescription: String? {
        switch self {
        case .open(let p, let e): return "Could not open \(p): \(String(cString: strerror(e)))"
        case .io(let e): return "Serial error: \(String(cString: strerror(e)))"
        }
    }
}

// Used only from the app's single serial queue.
public final class SerialPort: @unchecked Sendable {
    public let path: String
    private var fd: Int32 = -1

    public init(path: String) { self.path = path }

    deinit { close() }

    // Candidate ports, newest-looking first.
    public static func list() -> [String] {
        let names = (try? FileManager.default.contentsOfDirectory(atPath: "/dev")) ?? []
        var out = names
            .filter { $0.hasPrefix("cu.usbmodem") || $0.hasPrefix("cu.usbserial") || $0.hasPrefix("cu.wchusbserial") }
            .sorted()
            .map { "/dev/" + $0 }
        // firmware/tools/vesp32.py: the virtual ESP32 for testing without hardware.
        if FileManager.default.fileExists(atPath: "/tmp/calcchat-vesp32") { out.append("/tmp/calcchat-vesp32") }
        return out
    }

    public func open(baud: speed_t = 115200) throws {
        fd = Darwin.open(path, O_RDWR | O_NOCTTY | O_NONBLOCK)
        if fd < 0 { throw SerialError.open(path, errno) }
        var t = termios()
        tcgetattr(fd, &t)
        cfmakeraw(&t)
        t.c_cflag |= tcflag_t(CLOCAL | CREAD)
        t.c_cflag &= ~tcflag_t(CRTSCTS)
        cfsetspeed(&t, baud)
        if tcsetattr(fd, TCSANOW, &t) != 0 {
            let e = errno
            close()
            throw SerialError.open(path, e)
        }
        tcflush(fd, TCIOFLUSH)
    }

    public var isOpen: Bool { fd >= 0 }

    public func close() {
        if fd >= 0 { Darwin.close(fd) }
        fd = -1
    }

    public func write(_ bytes: [UInt8]) throws {
        var off = 0
        while off < bytes.count {
            let n = bytes[off...].withUnsafeBytes { Darwin.write(fd, $0.baseAddress, $0.count) }
            if n < 0 {
                if errno == EAGAIN { usleep(500); continue }
                throw SerialError.io(errno)
            }
            off += n
        }
    }

    // Waits up to `timeout` for data; returns what is available (maybe empty).
    public func read(timeout: TimeInterval) throws -> [UInt8] {
        var p = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
        let r = poll(&p, 1, Int32(max(0, timeout * 1000)))
        if r < 0 { throw SerialError.io(errno) }
        if r == 0 { return [] }
        if p.revents & Int16(POLLHUP | POLLERR | POLLNVAL) != 0 { throw SerialError.io(ENXIO) }
        var buf = [UInt8](repeating: 0, count: 1024)
        let n = buf.withUnsafeMutableBytes { Darwin.read(fd, $0.baseAddress, $0.count) }
        if n < 0 {
            if errno == EAGAIN { return [] }
            throw SerialError.io(errno)
        }
        return Array(buf.prefix(n))
    }

    public func discardInput() {
        if fd >= 0 { tcflush(fd, TCIFLUSH) }
    }
}
