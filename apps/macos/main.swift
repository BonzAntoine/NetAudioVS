// OpenDVS control app (SwiftUI). Layout mirrors a virtual soundcard panel:
// interface picker, channel counts, latency, Start/Stop and live status.
// It drives the `opendvs` daemon binary; AES67/RTP lives in the daemon.
import SwiftUI
import AppKit

struct NetworkInterface: Identifiable, Hashable {
    let name: String
    let address: String
    let up: Bool
    var id: String { address }
}

final class Daemon: ObservableObject {
    private enum Key {
        static let iface = "opendvs.iface"
        static let tx = "opendvs.txChannels"
        static let rx = "opendvs.rxChannels"
        static let latency = "opendvs.latency"
        static let tone = "opendvs.tone"
        static let toneChannel = "opendvs.toneChannel"
        static let rxFollow = "opendvs.rxFollow"
        static let ptpLeader = "opendvs.ptpLeader"
        static let deviceName = "opendvs.deviceName"
    }

    private let defaults = UserDefaults.standard
    private var loading = true

    @Published var interfaces: [NetworkInterface] = []
    @Published var selected: String = "" { didSet { save(selected, Key.iface) } }
    @Published var txChannels = 16 { didSet { save(txChannels, Key.tx) } }
    @Published var rxChannels = 16 { didSet { save(rxChannels, Key.rx) } }
    @Published var latency = 4 { didSet { save(latency, Key.latency) } }
    @Published var tone = false { didSet { save(tone, Key.tone) } }
    @Published var toneChannel = 1 { didSet { save(toneChannel, Key.toneChannel) } }
    @Published var rxFollow = true { didSet { save(rxFollow, Key.rxFollow) } }
    @Published var ptpLeader = false { didSet { save(ptpLeader, Key.ptpLeader) } }
    @Published var deviceName = "OpenDVS-Church" { didSet { save(deviceName, Key.deviceName) } }

    @Published var running = false
    @Published var status = "Idle"
    @Published var ptp = "free"

    @Published var routes: [String] = []
    @Published var skipNotes: [String] = []
    private var process: Process?
    let binary: String
    static let appVersion: String =
        (Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String)
        .flatMap { $0.isEmpty ? nil : $0 } ?? "0.2.4"

    init() {
        binary = Daemon.locateBinary()
        loadSavedConfig()
        loading = false
        refreshInterfaces()
    }

    private func loadSavedConfig() {
        if let v = defaults.string(forKey: Key.iface) { selected = v }
        if defaults.object(forKey: Key.tx) != nil { txChannels = max(1, defaults.integer(forKey: Key.tx)) }
        if defaults.object(forKey: Key.rx) != nil { rxChannels = max(1, defaults.integer(forKey: Key.rx)) }
        if defaults.object(forKey: Key.latency) != nil {
            let l = defaults.integer(forKey: Key.latency)
            if [4, 6, 10].contains(l) { latency = l }
        }
        if defaults.object(forKey: Key.tone) != nil { tone = defaults.bool(forKey: Key.tone) }
        if defaults.object(forKey: Key.toneChannel) != nil { toneChannel = max(1, defaults.integer(forKey: Key.toneChannel)) }
        if defaults.object(forKey: Key.rxFollow) != nil { rxFollow = defaults.bool(forKey: Key.rxFollow) }
        if defaults.object(forKey: Key.ptpLeader) != nil { ptpLeader = defaults.bool(forKey: Key.ptpLeader) }
        if let name = defaults.string(forKey: Key.deviceName), !name.isEmpty { deviceName = name }
    }

    private func save(_ value: Any, _ key: String) {
        guard !loading else { return }
        defaults.set(value, forKey: key)
    }

    static func locateBinary() -> String {
        var candidates: [String] = []
        if let bundled = Bundle.main.path(forResource: "opendvs", ofType: nil) { candidates.append(bundled) }
        candidates += ["/usr/local/bin/opendvs", "/opt/homebrew/bin/opendvs", "./build/opendvs"]
        return candidates.first { FileManager.default.isExecutableFile(atPath: $0) } ?? "opendvs"
    }

    func refreshInterfaces() {
        let out = Daemon.capture(binary, ["interfaces"])
        var found: [NetworkInterface] = []
        for line in out.split(separator: "\n") {
            let parts = line.split(separator: " ", omittingEmptySubsequences: true).map(String.init)
            if parts.count >= 3 {
                found.append(NetworkInterface(name: parts[0], address: parts[1], up: parts[2] == "up"))
            }
        }
        interfaces = found
        let savedIface = defaults.string(forKey: Key.iface) ?? ""
        if !selected.isEmpty && found.contains(where: { $0.address == selected }) {
            return
        }
        if !savedIface.isEmpty && found.contains(where: { $0.address == savedIface }) {
            selected = savedIface
        } else {
            selected = found.first(where: { $0.up })?.address ?? found.first?.address ?? ""
        }
    }

    static func capture(_ path: String, _ args: [String]) -> String {
        let p = Process()
        p.executableURL = URL(fileURLWithPath: path)
        p.arguments = args
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = pipe
        do { try p.run() } catch { return "" }
        let data = pipe.fileHandleForReading.readDataToEndOfFile()
        p.waitUntilExit()
        return String(data: data, encoding: .utf8) ?? ""
    }

    func start() {
        guard !running, !selected.isEmpty else { return }
        routes.removeAll()
        skipNotes.removeAll()
        let name = deviceName.trimmingCharacters(in: .whitespacesAndNewlines)
        var args = ["run", "--iface", selected, "--tx", "\(txChannels)", "--rx", "\(rxChannels)",
                    "--latency", "\(latency)"]
        if !name.isEmpty { args += ["--name", name] }
        if tone {
            args.append("--tone")
            let clampedCh = min(max(toneChannel, 1), max(txChannels, 1))
            args += ["--tone-ch", "\(clampedCh)"]
        }
        if rxFollow { args.append("--rx-follow") }
        if ptpLeader { args.append("--ptp-leader") }
        let p = Process()
        p.executableURL = URL(fileURLWithPath: binary)
        p.arguments = args
        let pipe = Pipe()
        p.standardOutput = pipe
        p.standardError = pipe
        pipe.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let data = handle.availableData
            guard let text = String(data: data, encoding: .utf8), !text.isEmpty else { return }
            DispatchQueue.main.async { self?.consume(text) }
        }
        do {
            try p.run()
            process = p
            running = true
            status = "Starting..."
        } catch {
            status = "Cannot start: \(error.localizedDescription)"
        }
    }

    private func consume(_ text: String) {
        for line in text.split(separator: "\n") {
            let s = String(line)
            if s.contains("tx=") || s.contains("ptp=") { status = s }
            if s.contains("RX <-") {
                let entry = s.trimmingCharacters(in: .whitespaces)
                if !entry.isEmpty && !routes.contains(entry) { routes.append(entry) }
            }
            if s.contains("RX skip:") {
                let entry = s.trimmingCharacters(in: .whitespaces)
                if !entry.isEmpty && !skipNotes.contains(entry) { skipNotes.append(entry) }
            }
            if let range = s.range(of: "ptp=") {
                let tail = String(s[range.upperBound...])
                ptp = String(tail.split(separator: " ").first ?? "free")
            }
        }
    }

    func stop() {
        process?.terminate()
        process = nil
        running = false
        ptp = "free"
        routes.removeAll()
        skipNotes.removeAll()
        status = "Stopped"
    }
}

private struct WindowFrameAutosave: NSViewRepresentable {
    let name: String
    func makeNSView(context: Context) -> NSView {
        let view = NSView()
        DispatchQueue.main.async {
            if let window = view.window, window.frameAutosaveName != name {
                window.setFrameUsingName(name)
                window.setFrameAutosaveName(name)
            }
        }
        return view
    }
    func updateNSView(_ nsView: NSView, context: Context) {}
}

@main
struct OpenDVSApp: App {
    @StateObject private var daemon = Daemon()

    var body: some Scene {
        WindowGroup {
            PanelView(daemon: daemon)
                .frame(minWidth: 640, minHeight: 590)
                .background(WindowFrameAutosave(name: "OpenDVSControlPanel"))
                .navigationTitle("OpenDVS v\(Daemon.appVersion) - AES67 Control Panel")
        }
    }
}

struct PanelView: View {
    @ObservedObject var daemon: Daemon

    private let panel = Color(red: 0.12, green: 0.13, blue: 0.14)
    private let raised = Color(red: 0.18, green: 0.19, blue: 0.20)
    private let canvas = Color(red: 0.10, green: 0.11, blue: 0.12)
    private let accent = Color(red: 0.18, green: 0.55, blue: 0.82)

    var body: some View {
        VStack(spacing: 0) {
            header
            Divider().overlay(Color.white.opacity(0.08))
            ScrollView {
                VStack(alignment: .leading, spacing: 14) {
                    deviceSection
                    networkSection
                    audioSection
                    toneSection
                    flowsSection
                    clockSection
                }
                .padding(22)
            }
            .background(canvas)
            Divider().overlay(Color.white.opacity(0.08))
            footer
        }
        .preferredColorScheme(.dark)
    }

    private var header: some View {
        HStack(spacing: 10) {
            if let icon = NSApplication.shared.applicationIconImage, icon.size.width > 0 {
                Image(nsImage: icon)
                    .resizable()
                    .interpolation(.high)
                    .frame(width: 28, height: 28)
            } else {
                Image(systemName: "waveform.path")
                    .font(.system(size: 20, weight: .semibold))
                    .foregroundColor(accent)
            }
            Text("OpenDVS").font(.system(size: 19, weight: .semibold))
            Text("v\(Daemon.appVersion)")
                .font(.system(size: 11, weight: .medium, design: .monospaced))
                .foregroundColor(.secondary)
                .padding(.top, 3)
            Spacer()
            Circle().fill(daemon.running ? Color.green : Color.gray).frame(width: 9, height: 9)
            Text(daemon.running ? "RUNNING" : "STOPPED")
                .font(.system(size: 11, weight: .bold, design: .monospaced))
                .foregroundColor(daemon.running ? .green : .secondary)
        }
        .padding(.horizontal, 22).padding(.vertical, 16).background(panel)
    }

    private func label(_ text: String, icon: String) -> some View {
        HStack(spacing: 7) {
            Image(systemName: icon).foregroundColor(accent)
            Text(text).font(.system(size: 11, weight: .bold)).tracking(1.1).foregroundColor(.secondary)
        }
        .padding(.top, 4)
    }

    private func box<Content: View>(@ViewBuilder _ content: () -> Content) -> some View {
        HStack { content() }
            .padding(12)
            .background(raised, in: RoundedRectangle(cornerRadius: 7))
    }

    private var deviceSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            label("DEVICE", icon: "desktopcomputer")
            HStack {
                Text("Device name").foregroundColor(.secondary)
                Spacer()
                TextField("OpenDVS-Church", text: $daemon.deviceName)
                    .multilineTextAlignment(.trailing)
                    .frame(maxWidth: 260)
                    .disabled(daemon.running)
            }
            .padding(12)
            .background(raised, in: RoundedRectangle(cornerRadius: 7))
            Text("Shown as sender name in Dante Controller. Changes apply after Stop/Start.")
                .font(.caption).foregroundColor(.secondary)
        }
    }

    private var networkSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            label("NETWORK", icon: "network")
            HStack(spacing: 10) {
                Picker("Interface", selection: $daemon.selected) {
                    ForEach(daemon.interfaces) { iface in
                        Text("\(iface.name)  ·  \(iface.address)").tag(iface.address)
                    }
                }
                .labelsHidden()
                .disabled(daemon.running)
                Button { daemon.refreshInterfaces() } label: { Image(systemName: "arrow.clockwise") }
                    .help("Refresh interfaces")
            }
            .padding(10)
            .background(raised, in: RoundedRectangle(cornerRadius: 7))
            Text("Use wired Ethernet on the same subnet as the AES67 devices; Wi-Fi breaks PTP.")
                .font(.caption).foregroundColor(.secondary)
        }
    }

    private var audioSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            label("AUDIO", icon: "slider.horizontal.3")
            HStack(spacing: 16) {
                picker("TX channels", $daemon.txChannels, [2, 8, 16, 32, 64], "")
                picker("RX channels", $daemon.rxChannels, [2, 8, 16, 32, 64], "")
                picker("Latency", $daemon.latency, [4, 6, 10], " ms")
            }
            .disabled(daemon.running)
            box {
                Text("Sample rate").foregroundColor(.secondary)
                Spacer()
                Text("48,000 Hz").font(.system(.body, design: .monospaced))
            }
        }
    }

    private var toneSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            label("TEST SIGNAL", icon: "waveform")
            Toggle(isOn: $daemon.tone) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("Send 1 kHz test tone")
                    Text("Replaces virtual device output while running.")
                        .font(.caption).foregroundColor(.secondary)
                }
            }
            .toggleStyle(.switch)
            .disabled(daemon.running)
            if daemon.tone {
                HStack {
                    Text("Tone channel").foregroundColor(.secondary)
                    Spacer()
                    Stepper("Ch \(daemon.toneChannel)", value: $daemon.toneChannel, in: 1...max(daemon.txChannels, 1))
                        .fixedSize()
                }
                .padding(10)
                .background(raised, in: RoundedRectangle(cornerRadius: 7))
                .disabled(daemon.running)
            }
        }
    }

    private var flowsSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            label("FLOWS", icon: "arrow.left.arrow.right")
            box {
                Text("TX flow (8 ch each)").foregroundColor(.secondary)
                Spacer()
                Text("\((max(daemon.txChannels, 1) + 7) / 8) x 8 ch").font(.system(.body, design: .monospaced))
            }
            Toggle("Auto-follow discovered AES67 RX flows", isOn: $daemon.rxFollow)
                .toggleStyle(.switch)
                .disabled(daemon.running)
            if !daemon.routes.isEmpty {
                VStack(alignment: .leading, spacing: 4) {
                    ForEach(daemon.routes, id: \.self) { route in
                        Text(route).font(.system(size: 10, design: .monospaced))
                            .foregroundColor(.secondary)
                    }
                }
                .padding(.leading, 12)
            }
            if !daemon.skipNotes.isEmpty {
                VStack(alignment: .leading, spacing: 4) {
                    ForEach(daemon.skipNotes, id: \.self) { note in
                        Text(note).font(.system(size: 10, design: .monospaced))
                            .foregroundColor(.orange)
                    }
                }
                .padding(.leading, 12)
            }
        }
    }

    private var clockSection: some View {
        VStack(alignment: .leading, spacing: 8) {
            label("CLOCK & STATUS", icon: "clock")
            box {
                Text("PTPv2 (IEEE 1588-2008)")
                Spacer()
                Text(daemon.ptp.uppercased())
                    .font(.system(size: 11, weight: .bold, design: .monospaced))
                    .foregroundColor(ptpColor(daemon.ptp))
            }
            Toggle(isOn: $daemon.ptpLeader) {
                VStack(alignment: .leading, spacing: 2) {
                    Text("PTP Leader fallback")
                    Text("Act as PTPv2 Grandmaster when no external Dante clock is on the LAN.")
                        .font(.caption).foregroundColor(.secondary)
                }
            }
            .toggleStyle(.switch)
            .disabled(daemon.running)
            Text(daemon.status)
                .font(.system(size: 11, design: .monospaced))
                .foregroundColor(.secondary)
                .lineLimit(2)
                .frame(maxWidth: .infinity, alignment: .leading)
        }
    }

    private func ptpColor(_ state: String) -> Color {
        switch state.uppercased() {
        case "LOCKED": return .green
        case "LEADER": return .blue
        default: return .orange
        }
    }

    private var footer: some View {
        HStack {
            Text("AES67  ·  RTP  ·  SAP/SDP  ·  PTPv2")
                .font(.system(size: 10, design: .monospaced)).foregroundColor(.secondary)
            Spacer()
            Button { daemon.running ? daemon.stop() : daemon.start() } label: {
                Label(daemon.running ? "Stop" : "Start",
                      systemImage: daemon.running ? "stop.fill" : "play.fill")
                    .frame(width: 110)
            }
            .buttonStyle(.borderedProminent)
            .tint(daemon.running ? .red : accent)
            .disabled(daemon.selected.isEmpty)
        }
        .padding(.horizontal, 22).padding(.vertical, 14).background(panel)
    }

    private func picker(_ title: String, _ value: Binding<Int>, _ options: [Int],
                        _ suffix: String) -> some View {
        VStack(alignment: .leading, spacing: 6) {
            Text(title).font(.caption).foregroundColor(.secondary)
            Picker(title, selection: value) {
                ForEach(options, id: \.self) { n in Text("\(n)\(suffix)").tag(n) }
            }
            .labelsHidden()
            .frame(maxWidth: .infinity)
        }
        .frame(maxWidth: .infinity)
    }
}
