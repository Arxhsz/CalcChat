// CalcChat Bridge for Mac.
// Copyright (c) 2026 Arxhsz. MIT License.
import AppKit
import CalcChatProtocol
import SwiftUI
import UniformTypeIdentifiers

@main
struct CalcChatBridgeApp: App {
    @StateObject private var model = BridgeModel()
    @StateObject private var updater = Updater()

    init() {
        // Started from Terminal (swift run) there is no bundle: still show a
        // normal window and Dock icon.
        NSApplication.shared.setActivationPolicy(.regular)
    }

    var body: some Scene {
        WindowGroup("CalcChat Bridge") {
            ContentView()
                .environmentObject(model)
                .environmentObject(updater)
                .onAppear { updater.start() }
                .frame(minWidth: 820, minHeight: 560)
                .onAppear { NSApplication.shared.activate(ignoringOtherApps: true) }
        }
        .windowResizability(.contentMinSize)
    }
}

enum Pane: String, CaseIterable, Identifiable {
    case overview = "Overview", wifi = "Wi-Fi", pairing = "Setup", chat = "Chat",
         firmware = "Firmware", updates = "Updates", settings = "Settings", console = "Console"
    var id: String { rawValue }
    var icon: String {
        switch self {
        case .overview: return "info.circle"
        case .wifi: return "wifi"
        case .pairing: return "link"
        case .chat: return "bubble.left.and.bubble.right"
        case .firmware: return "arrow.down.circle"
        case .updates: return "sparkles"
        case .settings: return "gearshape"
        case .console: return "terminal"
        }
    }
}

struct ContentView: View {
    @EnvironmentObject var m: BridgeModel
    @State private var section: Pane? = .overview

    var body: some View {
        NavigationSplitView {
            List(Pane.allCases, selection: $section) { s in
                Label(s.rawValue, systemImage: s.icon).tag(s)
            }
            .navigationSplitViewColumnWidth(min: 170, ideal: 190)
            .safeAreaInset(edge: .bottom) { ConnectionBox().padding(10) }
        } detail: {
            VStack(spacing: 0) {
                UpdateBanner(section: $section)
                if let e = m.lastError {
                    HStack {
                        Image(systemName: "exclamationmark.triangle.fill").foregroundStyle(.orange)
                        Text(e).lineLimit(2)
                        Spacer()
                        Button("Dismiss") { m.lastError = nil }.buttonStyle(.borderless)
                    }
                    .padding(10)
                    .background(.orange.opacity(0.12))
                }
                Group {
                    if section == .updates {
                        UpdatesView()
                    } else if !m.connected && section != .console {
                        NotConnectedView()
                    } else {
                        switch section ?? .overview {
                        case .overview: OverviewView()
                        case .wifi: WifiView()
                        case .pairing: PairingView()
                        case .chat: ChatView()
                        case .firmware: FirmwareView()
                        case .settings: SettingsView()
                        case .console: ConsoleView()
                        case .updates: UpdatesView()
                        }
                    }
                }
                .frame(maxWidth: .infinity, maxHeight: .infinity, alignment: .topLeading)
            }
            .navigationTitle(section?.rawValue ?? "CalcChat Bridge")
            .toolbar {
                ToolbarItem {
                    if m.busy { ProgressView().controlSize(.small) }
                }
            }
        }
    }
}

struct ConnectionBox: View {
    @EnvironmentObject var m: BridgeModel

    var body: some View {
        VStack(alignment: .leading, spacing: 6) {
            HStack(spacing: 6) {
                Circle().fill(m.connected ? .green : .secondary).frame(width: 8, height: 8)
                Text(m.status).font(.caption).lineLimit(2)
            }
            Picker("Port", selection: $m.selectedPort) {
                if m.ports.isEmpty { Text("No device found").tag("") }
                ForEach(m.ports, id: \.self) { Text($0.replacingOccurrences(of: "/dev/cu.", with: "")).tag($0) }
            }
            .labelsHidden()
            HStack {
                Button { m.refreshPorts() } label: { Image(systemName: "arrow.clockwise") }
                    .help("Look for devices again")
                if m.connected {
                    Button("Disconnect") { m.disconnect() }.frame(maxWidth: .infinity)
                } else {
                    Button("Connect") { m.connect() }
                        .buttonStyle(.borderedProminent)
                        .frame(maxWidth: .infinity)
                        .disabled(m.selectedPort.isEmpty || m.busy)
                }
            }
        }
        .padding(10)
        .background(RoundedRectangle(cornerRadius: 10).fill(.background.secondary))
    }
}

struct NotConnectedView: View {
    var body: some View {
        VStack(alignment: .leading, spacing: 14) {
            Text("Connect to a CalcChat ESP32").font(.title2.weight(.semibold))
            Label("Through the calculator: on the TI-84 Plus CE open Settings › USB bridge, then plug the calculator's USB port into this Mac.", systemImage: "1.circle")
            Label("Or directly: plug the ESP32-S3's own USB-C port into this Mac.", systemImage: "2.circle")
            Label("Pick the port at the bottom left (it is called usbmodem…) and press Connect.", systemImage: "3.circle")
            Text("The Mac only talks to the ESP32. Your AI provider keys stay on the gateway.")
                .font(.callout).foregroundStyle(.secondary)
        }
        .padding(28)
        .frame(maxWidth: 560, alignment: .leading)
    }
}

// MARK: - Sections

struct Card<Content: View>: View {
    let title: String
    @ViewBuilder var content: Content
    var body: some View {
        VStack(alignment: .leading, spacing: 10) {
            Text(title).font(.headline)
            content
        }
        .padding(16)
        .frame(maxWidth: .infinity, alignment: .leading)
        .background(RoundedRectangle(cornerRadius: 12).fill(.background.secondary))
    }
}

struct OverviewView: View {
    @EnvironmentObject var m: BridgeModel
    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                Card(title: "ESP32") {
                    Grid(alignment: .leading, horizontalSpacing: 24, verticalSpacing: 6) {
                        ForEach(Array(m.info.enumerated()), id: \.offset) { _, row in
                            GridRow {
                                Text(row.0).foregroundStyle(.secondary)
                                Text(row.1).textSelection(.enabled)
                            }
                        }
                    }
                    Button("Refresh") { m.loadInfo() }
                }
            }
            .padding(20)
        }
    }
}

struct WifiView: View {
    @EnvironmentObject var m: BridgeModel
    @State private var joining: ScanResult?
    @State private var password = ""

    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                Card(title: "Status") {
                    if let n = m.net {
                        Text("\(Proto.wifiText(n.state))\(n.ssid.isEmpty ? "" : " to \(n.ssid)")")
                        if n.state == 3 { Text("\(n.rssi) dBm · \(n.ip)").foregroundStyle(.secondary) }
                    }
                    Button("Refresh") { m.loadNetwork() }
                }
                Card(title: "Saved networks") {
                    if m.savedNets.isEmpty { Text("None").foregroundStyle(.secondary) }
                    ForEach(m.savedNets) { n in
                        HStack {
                            Text(n.ssid)
                            Spacer()
                            Button("Forget", role: .destructive) { m.forget(n) }
                        }
                    }
                }
                Card(title: "Nearby (2.4 GHz)") {
                    Button(m.scanResults.isEmpty ? "Scan" : "Scan again") { m.scan() }.disabled(m.busy)
                    ForEach(m.scanResults) { r in
                        HStack {
                            Image(systemName: r.secure ? "lock.fill" : "lock.open").foregroundStyle(.secondary)
                            Text(r.ssid)
                            Spacer()
                            Text("\(r.rssi) dBm").foregroundStyle(.secondary).monospacedDigit()
                            Button("Join") { joining = r; password = "" }
                        }
                    }
                }
            }
            .padding(20)
        }
        .sheet(item: $joining) { r in
            VStack(alignment: .leading, spacing: 12) {
                Text("Join \(r.ssid)").font(.headline)
                if r.secure { SecureField("Password", text: $password).frame(width: 280) }
                HStack {
                    Spacer()
                    Button("Cancel") { joining = nil }
                    Button("Join") { m.join(r.ssid, password: password); joining = nil; password = "" }
                        .buttonStyle(.borderedProminent)
                        .keyboardShortcut(.defaultAction)
                }
            }
            .padding(20)
        }
    }
}

struct PairingView: View {
    @EnvironmentObject var m: BridgeModel

    var body: some View {
        ScrollView {
            Card(title: "Server setup") {
                let s = PairState(rawValue: m.pair?.state ?? 0) ?? .none
                if s == .paired {
                    Label("Set up\(m.pair?.name.isEmpty == false ? " as \"\(m.pair!.name)\"" : "").", systemImage: "checkmark.seal.fill")
                        .foregroundStyle(.green)
                } else {
                    Label("Not set up yet.", systemImage: "exclamationmark.circle")
                        .foregroundStyle(.orange)
                }
                // Setup never leaves the calculator: Wi-Fi, then a name, in
                // the CalcChat app. This pane only shows the result.
                Text("Setup happens on the calculator: open CalcChat, pick Wi-Fi, give it a name. To set it up again, use Settings > Set up again on the calculator.")
                    .foregroundStyle(.secondary)
            }
            .padding(20)
        }
    }
}

struct ChatView: View {
    @EnvironmentObject var m: BridgeModel
    @State private var prompt = ""

    var body: some View {
        HSplitView {
            List {
                Button { m.newChat() } label: { Label("New chat", systemImage: "square.and.pencil") }
                ForEach(m.chats) { c in
                    Button(c.title.isEmpty ? "Chat \(c.id)" : c.title) { m.open(c) }
                        .buttonStyle(.plain)
                        .fontWeight(c.id == m.chatId ? .semibold : .regular)
                }
            }
            .frame(minWidth: 170, idealWidth: 200, maxWidth: 260)

            VStack(spacing: 0) {
                ScrollViewReader { proxy in
                    ScrollView {
                        LazyVStack(alignment: .leading, spacing: 10) {
                            ForEach(Array(m.transcript.enumerated()), id: \.offset) { i, msg in
                                HStack {
                                    if msg.0 { Spacer(minLength: 60) }
                                    Text(msg.1.isEmpty && !msg.0 ? "…" : msg.1)
                                        .textSelection(.enabled)
                                        .padding(10)
                                        .background(RoundedRectangle(cornerRadius: 10)
                                            .fill(msg.0 ? Color.accentColor.opacity(0.18) : Color.secondary.opacity(0.10)))
                                    if !msg.0 { Spacer(minLength: 60) }
                                }
                                .id(i)
                            }
                        }
                        .padding(16)
                    }
                    .onChange(of: m.transcript.last?.1) { proxy.scrollTo(m.transcript.count - 1, anchor: .bottom) }
                }
                Divider()
                HStack {
                    TextField("Ask anything (sent through the ESP32 and gateway)", text: $prompt, axis: .vertical)
                        .lineLimit(1...4)
                        .textFieldStyle(.roundedBorder)
                        .onSubmit(send)
                    if m.replying {
                        Button("Stop") { m.stopReply() }
                    } else {
                        Button("Send", action: send).buttonStyle(.borderedProminent).disabled(prompt.isEmpty)
                    }
                }
                .padding(12)
            }
        }
    }

    private func send() {
        m.send(prompt)
        prompt = ""
    }
}

struct FirmwareView: View {
    @EnvironmentObject var m: BridgeModel
    @State private var picking = false

    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                Card(title: "Update from the gateway") {
                    let f = m.fw
                    let s = FwState(rawValue: f?.state ?? 0) ?? .idle
                    Text("Installed: \(f?.current ?? m.hello?.firmware ?? "-")   Latest: \(f?.available.isEmpty == false ? f!.available : "-")")
                    if let msg = f?.message, !msg.isEmpty {
                        Text(msg).foregroundStyle(s == .failed ? .red : .secondary)
                    }
                    if s == .downloading { ProgressView(value: Double(f?.percent ?? 0), total: 100) }
                    HStack {
                        Button("Check for update") { m.checkFirmware() }.disabled(s == .checking || s == .downloading)
                        if s == .available || s == .staged {
                            Button(s == .staged ? "Install (downloaded)" : "Install") { m.installFirmware() }
                                .buttonStyle(.borderedProminent)
                        }
                    }
                }
                Card(title: "Upload a firmware file") {
                    Text("Sends firmware.bin (from firmware/.pio/build/<board>/) over this connection. The ESP32 checks its SHA-256 before switching, and rolls back if the new firmware does not start.")
                        .foregroundStyle(.secondary)
                    if let p = m.uploadProgress {
                        ProgressView(value: p)
                        Button("Cancel") { m.cancelUpload() }
                    } else {
                        Button("Choose firmware.bin…") { picking = true }
                    }
                }
            }
            .padding(20)
        }
        .fileImporter(isPresented: $picking, allowedContentTypes: [UTType(filenameExtension: "bin") ?? .data]) { r in
            if case .success(let url) = r {
                let ok = url.startAccessingSecurityScopedResource()
                m.upload(url)
                if ok { url.stopAccessingSecurityScopedResource() }
            }
        }
    }
}

struct SettingsView: View {
    @EnvironmentObject var m: BridgeModel
    @State private var confirmReset = false

    var body: some View {
        ScrollView {
            VStack(spacing: 16) {
                Card(title: "AI") {
                    Picker("Model", selection: Binding(get: { m.model }, set: { m.setModel($0) })) {
                        ForEach(m.models, id: \.self) { Text($0).tag($0) }
                        if !m.models.contains(m.model) { Text(m.model).tag(m.model) }
                    }
                    .frame(maxWidth: 320)
                    Toggle("Stream replies as they arrive", isOn: Binding(get: { m.streaming }, set: { m.setStreaming($0) }))
                }
                Card(title: "Power") {
                    Picker("ESP32 sleeps after", selection: Binding(get: { m.sleepMinutes }, set: { m.setSleep($0) })) {
                        ForEach(["1", "2", "5", "10", "30"], id: \.self) { Text("\($0) min").tag($0) }
                        if !["1", "2", "5", "10", "30"].contains(m.sleepMinutes) { Text("\(m.sleepMinutes) min").tag(m.sleepMinutes) }
                    }
                    .frame(maxWidth: 320)
                }
                Card(title: "Factory reset") {
                    Text("Erases Wi-Fi networks, pairing and every saved chat on the ESP32.").foregroundStyle(.secondary)
                    Button("Factory reset…", role: .destructive) { confirmReset = true }
                }
            }
            .padding(20)
        }
        .confirmationDialog("Erase everything on the ESP32?", isPresented: $confirmReset) {
            Button("Erase", role: .destructive) { m.factoryReset() }
        } message: {
            Text("This cannot be undone. The calculator will need Wi-Fi and pairing again.")
        }
    }
}

struct ConsoleView: View {
    @EnvironmentObject var m: BridgeModel
    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            ScrollView {
                Text(m.console.isEmpty ? "Protocol events and any ESP32 console text appear here." : m.console)
                    .font(.system(.callout, design: .monospaced))
                    .textSelection(.enabled)
                    .frame(maxWidth: .infinity, alignment: .leading)
                    .padding(12)
            }
            Divider()
            HStack {
                Button("Clear") { m.console = "" }
                Spacer()
            }
            .padding(8)
        }
    }
}

// MARK: updates

/// One line per new version (ESP32, calculator app, this app), above every
/// pane. Install / Remind me later / Skip this version.
struct UpdateBanner: View {
    @EnvironmentObject var m: BridgeModel
    @EnvironmentObject var u: Updater
    @Binding var section: Pane?

    var body: some View {
        let _ = u.snoozeChanged
        let offers = u.offers(esp32: m.hello?.firmware, calcApp: m.calcAppVersion)
        VStack(spacing: 0) {
            if let w = u.working {
                HStack { ProgressView().controlSize(.small); Text(w); Spacer() }
                    .padding(10).background(.blue.opacity(0.10))
            }
            ForEach(offers) { o in
                HStack(spacing: 10) {
                    Image(systemName: "sparkles").foregroundStyle(.blue)
                    Text("\(o.part.rawValue) \(o.latest) is available").bold()
                    Text("(you have \(o.current))").foregroundStyle(.secondary)
                    Spacer()
                    Button("Install") { UpdateActions.install(o, m, u) }.buttonStyle(.borderedProminent)
                    Button("Remind me later") { u.remindLater(o) }
                    Button("Skip this version") {
                        u.skip(o)
                        if o.part == .esp32 { m.skipFirmwareOnDevice() }
                    }
                }
                .padding(.horizontal, 12).padding(.vertical, 8)
                .background(.blue.opacity(0.08))
            }
        }
    }
}

enum UpdateActions {
    @MainActor static func install(_ o: UpdateOffer, _ m: BridgeModel, _ u: Updater) {
        switch o.part {
        case .esp32: m.installFirmwareFromGitHub(u)
        case .calcApp:
            let a = NSAlert()
            a.messageText = "Install CalcChat \(o.latest) on the calculator"
            a.informativeText = "On the calculator: stop the USB Bridge and quit CalcChat, so it shows its home screen. Keep the USB cable plugged in, then click Send."
            a.addButton(withTitle: "Send")
            a.addButton(withTitle: "Cancel")
            if a.runModal() == .alertFirstButtonReturn { m.installCalcApp(u) }
        case .mac:
            Task {
                u.working = "Downloading CalcChat Bridge \(o.latest)…"
                do { try await u.installMac() } catch {
                    u.working = nil
                    m.lastError = "Update failed: \(error.localizedDescription)"
                }
            }
        }
    }
}

struct UpdatesView: View {
    @EnvironmentObject var m: BridgeModel
    @EnvironmentObject var u: Updater

    var body: some View {
        let _ = u.snoozeChanged
        ScrollView {
            VStack(spacing: 16) {
                Card(title: "Latest release on GitHub") {
                    Text(u.latestTag.isEmpty ? "Not checked yet." : "\(u.latestTag) · github.com/\(Updater.repo)")
                    if let e = u.error { Text(e).foregroundStyle(.red) }
                    HStack {
                        Button("Check now") { u.check() }
                        if let t = u.lastCheck { Text("Last checked \(t.formatted(date: .omitted, time: .shortened)); every 10 minutes.").foregroundStyle(.secondary) }
                    }
                }
                Card(title: "Installed") {
                    row("ESP32 firmware", m.hello?.firmware ?? "connect to see")
                    row("Calculator app", m.calcApp ?? "connect to see")
                    row("CalcChat Bridge", Updater.macVersion.isEmpty ? "development build" : Updater.macVersion)
                }
                let all = u.offers(esp32: m.hello?.firmware, calcApp: m.calcAppVersion, visibleOnly: false)
                Card(title: "Updates") {
                    if all.isEmpty { Text("Everything is up to date.").foregroundStyle(.secondary) }
                    ForEach(all) { o in
                        HStack {
                            Text("\(o.part.rawValue): \(o.current) → \(o.latest)")
                            if u.isSkipped(o) { Text("skipped").foregroundStyle(.secondary) }
                            else if u.isSnoozed(o) { Text("reminding tomorrow").foregroundStyle(.secondary) }
                            Spacer()
                            Button("Install") { UpdateActions.install(o, m, u) }
                            if u.isSkipped(o) || u.isSnoozed(o) { Button("Show again") { u.unskip(o) } }
                        }
                    }
                }
                Card(title: "Install CALCHAT on the calculator now") {
                    Text("Sends the latest CALCHAT to a TI-84 Plus CE on USB (it must be on its home screen, not in CalcChat). Same as TI Connect CE, without leaving this app.")
                        .foregroundStyle(.secondary)
                    Button("Send CALCHAT \(u.latest.isEmpty ? "" : u.latest)") { m.installCalcApp(u) }
                        .disabled(u.latest.isEmpty)
                }
            }
            .padding(20)
        }
    }

    private func row(_ k: String, _ v: String) -> some View {
        HStack { Text(k).foregroundStyle(.secondary).frame(width: 140, alignment: .leading); Text(v); Spacer() }
    }
}
