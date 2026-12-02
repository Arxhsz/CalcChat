// App state. All serial I/O runs on one background queue, one request at a
// time, exactly like the calculator drives the link.
import CalcChatProtocol
import Foundation
import SwiftUI

@MainActor
final class BridgeModel: ObservableObject {
    @Published var ports: [String] = []
    @Published var selectedPort: String = ""
    @Published var connected = false
    @Published var busy = false
    @Published var hello: Hello?
    @Published var status = "Not connected"
    @Published var lastError: String?

    @Published var info: [(String, String)] = []
    @Published var net: NetStatus?
    @Published var scanResults: [ScanResult] = []
    @Published var savedNets: [SavedNet] = []
    @Published var pair: PairStatus?
    @Published var fw: FwStatus?
    @Published var uploadProgress: Double?
    @Published var models: [String] = []
    @Published var model = ""
    @Published var streaming = true
    @Published var sleepMinutes = "5"
    @Published var chats: [ChatSummary] = []
    @Published var transcript: [(Bool, String)] = []
    @Published var chatId: UInt16 = 0
    @Published var replying = false
    @Published var console = ""

    private let queue = DispatchQueue(label: "calcchat.serial")
    private var link: CalcChatProtocol.Link?
    // Read by the serial queue to stop a reply or upload.
    nonisolated(unsafe) private var cancelFlag = false
    private var pollTimer: Timer?

    init() { refreshPorts() }

    func refreshPorts() {
        ports = SerialPort.list()
        if !ports.contains(selectedPort) { selectedPort = ports.last ?? "" }
    }

    // Runs `work` on the serial queue; delivers the result on the main actor.
    private func run<T>(_ label: String, _ work: @escaping (CalcChatProtocol.Link) throws -> T,
                        done: @escaping (T) -> Void = { _ in }) {
        guard let link else { lastError = "Not connected."; return }
        busy = true
        queue.async {
            let result = Result { try work(link) }
            DispatchQueue.main.async {
                self.busy = false
                switch result {
                case .success(let v):
                    self.lastError = nil
                    done(v)
                case .failure(let e):
                    self.replying = false
                    self.lastError = "\(label): \(e.localizedDescription)"
                    self.log("! \(label): \(e.localizedDescription)")
                }
            }
        }
    }

    func log(_ s: String) {
        console += s.hasSuffix("\n") ? s : s + "\n"
        if console.count > 60_000 { console = String(console.suffix(40_000)) }
    }

    // MARK: connection

    func connect() {
        guard !selectedPort.isEmpty else { return }
        disconnect()
        let port = SerialPort(path: selectedPort)
        do {
            try port.open()
        } catch {
            lastError = error.localizedDescription
            return
        }
        let l = CalcChatProtocol.Link(port: port)
        l.onText = { [weak self] t in DispatchQueue.main.async { self?.log(t) } }
        link = l
        status = "Connecting..."
        log("> open \(selectedPort)")
        run("Connect", { try $0.hello() }) { h in
            self.hello = h
            self.connected = true
            self.status = "ESP32 firmware \(h.firmware)" + (h.caps & Proto.Cap.demo != 0 ? " (demo)" : "")
            self.log("< HELLO firmware \(h.firmware), caps 0x\(String(h.caps, radix: 16)), Wi-Fi \(Proto.wifiText(h.wifi))")
            self.refreshAll()
        }
    }

    func disconnect() {
        pollTimer?.invalidate()
        if let l = link { queue.async { l.port.close() } }
        link = nil
        connected = false
        hello = nil
        status = "Not connected"
    }

    func refreshAll() {
        loadInfo()
        loadNetwork()
        loadSettings()
        loadChats()
        run("Pairing", { try $0.pair(0) }) { self.pair = $0 }
        run("Firmware", { try $0.fw(0) }) { self.fw = $0 }
    }

    // MARK: status

    func loadInfo() { run("System info", { try $0.sysinfo() }) { self.info = $0 } }

    func loadNetwork() {
        run("Wi-Fi", { (try $0.netStatus(), try $0.saved()) }) { st, saved in
            self.net = st
            self.savedNets = saved
        }
    }

    func scan() {
        run("Scan", { try $0.scan() }) { self.scanResults = $0 }
    }

    func join(_ ssid: String, password: String) {
        run("Join", { try $0.connect(ssid: ssid, password: password) }) {
            self.log("> joining \(ssid)")
            self.poll(every: 1, times: 15) { self.loadNetwork() }
        }
    }

    func forget(_ n: SavedNet) {
        run("Forget", { try $0.forget(n.index) }) { self.loadNetwork() }
    }

    // MARK: setup status (setup itself happens on the calculator)


    // MARK: firmware

    func checkFirmware() {
        run("Update", { try $0.fw(1) }) { f in
            self.fw = f
            self.pollFirmware()
        }
    }

    func installFirmware() {
        run("Update", { try $0.fw(2) }) { f in
            self.fw = f
            self.pollFirmware()
        }
    }

    private func pollFirmware() {
        poll(every: 0.8, times: 600) {
            self.run("Update", { try $0.fw(0) }) { f in
                self.fw = f
                let s = FwState(rawValue: f.state)
                if s != .checking && s != .downloading {
                    self.pollTimer?.invalidate()
                    if s == .ready { self.reconnectAfterReboot() }
                }
            }
        }
    }

    func upload(_ url: URL) {
        guard let data = try? Data(contentsOf: url) else { lastError = "Could not read \(url.lastPathComponent)"; return }
        cancelFlag = false
        uploadProgress = 0
        log("> uploading \(url.lastPathComponent) (\(data.count / 1024) KB)")
        let t0 = Date()
        run("Upload", { link in
            try link.uploadFirmware([UInt8](data), progress: { p in
                DispatchQueue.main.async { self.uploadProgress = p }
            }, cancelled: { self.cancelFlag })
        }) {
            self.uploadProgress = nil
            self.log("< verified on the ESP32 in \(Int(Date().timeIntervalSince(t0))) s; it is restarting")
            self.reconnectAfterReboot()
        }
    }

    func cancelUpload() { cancelFlag = true }

    /// "CE 0.2.1" from the ESP32's System Info (the calculator app it last saw).
    var calcApp: String? { info.first { $0.0 == "Calc app" }?.1 }
    var calcAppVersion: String? { calcApp?.split(separator: " ").last.map(String.init) }
    var calcIsSE: Bool { calcApp?.hasPrefix("SE") ?? false }

    /// Tell the ESP32 to stop offering its available update (Skip).
    func skipFirmwareOnDevice() {
        guard connected else { return }
        run("Skip update", { try $0.fw(3) }) { self.fw = $0 }
    }

    /// Download the release firmware for this board and send it over the link.
    func installFirmwareFromGitHub(_ updater: Updater) {
        let variant = calcIsSE ? "se" : "calc"
        let name = "calcchat-\(variant)-\(updater.latest).bin"
        updater.working = "Downloading \(name)…"
        Task {
            do {
                let data = try await updater.download(name)
                let url = FileManager.default.temporaryDirectory.appendingPathComponent(name)
                try data.write(to: url)
                updater.working = nil
                self.upload(url)
            } catch {
                updater.working = nil
                self.lastError = "Download failed: \(error.localizedDescription)"
            }
        }
    }

    /// Download CALCHAT and send it to the calculator over its USB port
    /// (TI link). The calculator must be on its home screen.
    func installCalcApp(_ updater: Updater) {
        if calcIsSE {
            lastError = "Send CALCHAT-SE.8xk with TI Connect CE: Flash apps can't be sent from this app yet."
            return
        }
        disconnect()                       // the calculator's USB is needed for the TI link
        updater.working = "Downloading CALCHAT-CE.8xp…"
        Task {
            do {
                let data = try await updater.download("CALCHAT-CE.8xp")
                updater.working = "Sending CALCHAT to the calculator…"
                try await Task.detached {
                    let link = try TILink()
                    try link.send(file: data)
                }.value
                updater.working = nil
                self.log("< CALCHAT \(updater.latest) installed on the calculator")
                self.status = "CalcChat \(updater.latest) installed. Run it on the calculator."
            } catch {
                updater.working = nil
                self.lastError = (error as? LocalizedError)?.errorDescription ?? error.localizedDescription
            }
        }
    }

    private func reconnectAfterReboot() {
        status = "ESP32 restarting..."
        DispatchQueue.main.asyncAfter(deadline: .now() + 6) { self.connect() }
    }

    // MARK: settings

    func loadSettings() {
        run("Settings", { l in
            (try l.setting(.modelOptions), try l.setting(.model),
             try l.setting(.streaming), try l.setting(.sleepMinutes))
        }) { opts, m, s, sl in
            self.models = opts.split(separator: "\n").map(String.init)
            self.model = m
            self.streaming = s == "1"
            self.sleepMinutes = sl
        }
    }

    func setModel(_ m: String) { run("Model", { try $0.setting(.model, set: m) }) { self.model = $0 } }
    func setStreaming(_ on: Bool) { run("Streaming", { try $0.setting(.streaming, set: on ? "1" : "0") }) { self.streaming = $0 == "1" } }
    func setSleep(_ m: String) { run("Sleep", { try $0.setting(.sleepMinutes, set: m) }) { self.sleepMinutes = $0 } }

    func factoryReset() {
        run("Factory reset", { try $0.factoryReset() }) {
            self.log("< erased; the ESP32 is restarting")
            self.reconnectAfterReboot()
        }
    }

    // MARK: chat

    func loadChats() { run("Chats", { try $0.chats() }) { self.chats = $0 } }

    func open(_ c: ChatSummary) {
        run("Open chat", { try $0.readChat(c.id) }) { t in
            self.chatId = c.id
            self.transcript = t
        }
    }

    func newChat() {
        chatId = 0
        transcript = []
    }

    func send(_ prompt: String) {
        let text = prompt.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !text.isEmpty, !replying else { return }
        transcript.append((true, text))
        transcript.append((false, ""))
        replying = true
        cancelFlag = false
        let chat = chatId
        run("Chat", { link in
            try link.ask(text, chat: chat, onText: { t in
                DispatchQueue.main.async { self.transcript[self.transcript.count - 1].1 += t }
            }, cancelled: { self.cancelFlag })
        }) { id in
            self.chatId = id
            self.replying = false
            self.loadChats()
        }
    }

    func stopReply() { cancelFlag = true }

    // MARK: helpers

    private func poll(every s: TimeInterval, times: Int, _ f: @escaping () -> Void) {
        pollTimer?.invalidate()
        var n = 0
        pollTimer = Timer.scheduledTimer(withTimeInterval: s, repeats: true) { t in
            n += 1
            if n > times { t.invalidate(); return }
            Task { @MainActor in if !self.busy { f() } }
        }
    }
}
