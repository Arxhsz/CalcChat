// Updates from GitHub Releases (Arxhsz/CalcChat): the ESP32 firmware, the
// calculator app and this Mac app. Checks on launch and every 10 minutes.
// Each offer has Install, Remind me later (24 h) and Skip this version.
import AppKit
import CalcChatProtocol
import Foundation

enum UpdatePart: String, CaseIterable, Identifiable {
    case esp32 = "ESP32 firmware", calcApp = "Calculator app", mac = "CalcChat Bridge (this app)"
    var id: String { rawValue }
}

struct UpdateOffer: Identifiable, Equatable {
    let part: UpdatePart
    let current: String
    let latest: String
    var id: String { part.rawValue }
}

@MainActor
final class Updater: ObservableObject {
    static let repo = "Arxhsz/CalcChat"

    @Published var latestTag = ""
    @Published var assets: [String: URL] = [:]
    @Published var lastCheck: Date?
    @Published var error: String?
    @Published var working: String?            // progress text while installing
    @Published private(set) var snoozeChanged = 0

    private var timer: Timer?
    private let defaults = UserDefaults.standard

    var latest: String { latestTag.hasPrefix("v") ? String(latestTag.dropFirst()) : latestTag }

    static var macVersion: String {
        Bundle.main.object(forInfoDictionaryKey: "CFBundleShortVersionString") as? String ?? ""
    }

    func start() {
        check()
        timer?.invalidate()
        timer = Timer.scheduledTimer(withTimeInterval: 600, repeats: true) { _ in
            Task { @MainActor in self.check() }
        }
    }

    func check() {
        var req = URLRequest(url: URL(string: "https://api.github.com/repos/\(Self.repo)/releases/latest")!)
        req.setValue("CalcChat-Bridge", forHTTPHeaderField: "User-Agent")
        req.setValue("application/vnd.github+json", forHTTPHeaderField: "Accept")
        req.timeoutInterval = 20
        URLSession.shared.dataTask(with: req) { data, resp, err in
            let status = (resp as? HTTPURLResponse)?.statusCode ?? 0
            var tag = "", found: [String: URL] = [:], problem: String?
            if let data, status == 200,
               let j = try? JSONSerialization.jsonObject(with: data) as? [String: Any] {
                tag = j["tag_name"] as? String ?? ""
                for a in j["assets"] as? [[String: Any]] ?? [] {
                    if let n = a["name"] as? String, let u = (a["browser_download_url"] as? String).flatMap(URL.init) {
                        found[n] = u
                    }
                }
            } else {
                problem = err?.localizedDescription ?? "GitHub answered HTTP \(status)"
            }
            DispatchQueue.main.async {
                self.lastCheck = Date()
                self.error = problem
                if problem == nil {
                    self.latestTag = tag
                    self.assets = found
                }
            }
        }.resume()
    }

    // MARK: offers

    /// Newer releases for each part, given what is installed. Skipped and
    /// snoozed offers are left out (the Updates pane still lists them).
    func offers(esp32: String?, calcApp: String?, visibleOnly: Bool = true) -> [UpdateOffer] {
        guard !latest.isEmpty else { return [] }
        var out: [UpdateOffer] = []
        let parts: [(UpdatePart, String?)] = [(.esp32, esp32), (.calcApp, calcApp), (.mac, Self.macVersion)]
        for (part, cur) in parts {
            guard let cur, !cur.isEmpty, Self.newer(latest, than: cur) else { continue }
            let o = UpdateOffer(part: part, current: cur, latest: latest)
            if !visibleOnly || (!isSkipped(o) && !isSnoozed(o)) { out.append(o) }
        }
        return out
    }

    func isSkipped(_ o: UpdateOffer) -> Bool { defaults.string(forKey: "skip.\(o.part)") == o.latest }
    func isSnoozed(_ o: UpdateOffer) -> Bool {
        (defaults.object(forKey: "snooze.\(o.part)") as? Date).map { $0 > Date() } ?? false
    }

    func remindLater(_ o: UpdateOffer) {
        defaults.set(Date().addingTimeInterval(24 * 3600), forKey: "snooze.\(o.part)")
        snoozeChanged += 1
    }

    func skip(_ o: UpdateOffer) {
        defaults.set(o.latest, forKey: "skip.\(o.part)")
        snoozeChanged += 1
    }

    func unskip(_ o: UpdateOffer) {
        defaults.removeObject(forKey: "skip.\(o.part)")
        defaults.removeObject(forKey: "snooze.\(o.part)")
        snoozeChanged += 1
    }

    static func newer(_ a: String, than b: String) -> Bool {
        let p = { (s: String) in s.split(separator: ".").map { Int($0.filter(\.isNumber)) ?? 0 } }
        let x = p(a), y = p(b)
        for i in 0..<max(x.count, y.count) {
            let l = i < x.count ? x[i] : 0, r = i < y.count ? y[i] : 0
            if l != r { return l > r }
        }
        return false
    }

    // MARK: downloads

    func download(_ name: String) async throws -> Data {
        guard let u = assets[name] else { throw URLError(.fileDoesNotExist) }
        var req = URLRequest(url: u)
        req.setValue("CalcChat-Bridge", forHTTPHeaderField: "User-Agent")
        let (data, resp) = try await URLSession.shared.data(for: req)
        guard (resp as? HTTPURLResponse)?.statusCode == 200 else { throw URLError(.badServerResponse) }
        return data
    }

    /// Replaces this app with the release's zip and relaunches it.
    func installMac() async throws {
        let bundle = Bundle.main.bundleURL
        guard bundle.pathExtension == "app" else {
            NSWorkspace.shared.open(URL(string: "https://github.com/\(Self.repo)/releases/latest")!)
            return
        }
        let zip = try await download("CalcChat-Bridge-macOS.zip")
        let tmp = FileManager.default.temporaryDirectory.appendingPathComponent("calcchat-update-\(UUID().uuidString)")
        try FileManager.default.createDirectory(at: tmp, withIntermediateDirectories: true)
        let zipURL = tmp.appendingPathComponent("app.zip")
        try zip.write(to: zipURL)
        let unzip = Process()
        unzip.executableURL = URL(fileURLWithPath: "/usr/bin/ditto")
        unzip.arguments = ["-x", "-k", zipURL.path, tmp.path]
        try unzip.run()
        unzip.waitUntilExit()
        let fresh = tmp.appendingPathComponent("CalcChat Bridge.app")
        guard unzip.terminationStatus == 0, FileManager.default.fileExists(atPath: fresh.path) else {
            throw URLError(.cannotDecodeContentData)
        }
        _ = try FileManager.default.replaceItemAt(bundle, withItemAt: fresh)
        let relaunch = Process()
        relaunch.executableURL = URL(fileURLWithPath: "/bin/sh")
        relaunch.arguments = ["-c", "sleep 1; open \"$0\"", bundle.path]
        try relaunch.run()
        NSApp.terminate(nil)
    }
}
