// calcsend: send .8xp/.8xv files to a TI-84 Plus CE over USB (DUSB).
//   swift run calcsend FILE.8xp [FILE.8xv ...]
//   swift run calcsend --mem
import CalcChatProtocol
import Foundation

let args = Array(CommandLine.arguments.dropFirst())
do {
    let link = try TILink()
    try link.ping()
    if args.isEmpty || args == ["--mem"] {
        let m = try link.freeMemory()
        print("free RAM \(m.ram) bytes, free archive \(m.archive) bytes")
        exit(0)
    }
    for path in args {
        let data = try Data(contentsOf: URL(fileURLWithPath: path))
        let vars = try TIVariable.parse(data)
        for v in vars {
            try link.send(v)
            print("sent \(v.displayName) (\(v.data.count) bytes, \(v.archived ? "archive" : "RAM"))")
        }
    }
    let m = try link.freeMemory()
    print("free archive now \(m.archive) bytes")
} catch {
    FileHandle.standardError.write(((error as? LocalizedError)?.errorDescription ?? "\(error)").data(using: .utf8)! + Data("\n".utf8))
    exit(1)
}
