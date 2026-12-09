// NetAudioVS control app (SwiftUI). Layout mirrors a virtual soundcard panel:
// interface picker, channel counts, latency, Start/Stop and live status.
// It drives the `netaudiovs` daemon binary; AES67/RTP lives in the daemon.
import SwiftUI
import AppKit

struct NetworkInterface: Identifiable, Hashable {
    let name: String
    let address: String
    let up: Bool
    var id: String { address }
}

struct DiscoveredStream: Identifiable, Hashable {
    let id: String
    let sessionName: String
    let originIp: String
    let multicastIp: String
    let rtpPort: Int
    let channels: Int
    let sampleRate: Int
    let bitDepth: Int
    let isLocal: Bool
    let labels: [String]
}

struct MatrixPatch: Codable, Hashable {
    var localRxCh: Int // 0-based
    var multicastIp: String
    var rtpPort: Int
    var streamChannels: Int
    var srcCh: Int // 0-based
    var srcDevice: String
    var sampleRate: Int
    var bitDepth: Int
}

struct TxColItem: Identifiable, Hashable {
    let id: String
    let groupTitle: String
    let multicastIp: String
    let rtpPort: Int
    let streamChannels: Int
    let ch: Int
    let label: String
    let sampleRate: Int
    let bitDepth: Int
    let isPhantom: Bool
}

struct TxGroupSpan: Identifiable, Hashable {
    let id: String
    let title: String
    let multicastIp: String
    let rtpPort: Int
    let streamChannels: Int
    let sampleRate: Int
    let bitDepth: Int
    let cols: [TxColItem]
    let isPhantom: Bool
}

final class MeterModel: ObservableObject {
    // 0 = silent, 1...254 = -60...0 dBFS, 255 = clip (from daemon @MTR lines at ~10 Hz).
    @Published var tx: [UInt8] = []
    @Published var rx: [UInt8] = []

    func update(tx newTx: [UInt8], rx newRx: [UInt8]) {
        tx = MeterModel.blend(tx, newTx)
        rx = MeterModel.blend(rx, newRx)
    }

    func reset() {
        tx = []
        rx = []
    }

    static func blend(_ old: [UInt8], _ new: [UInt8]) -> [UInt8] {
        guard old.count == new.count else { return new }
        return zip(old, new).map { o, n in max(n, o > 14 ? o - 14 : 0) }
    }

    static func decode(_ hex: String, _ count: Int) -> [UInt8] {
        let n = min(max(count, 0), 64)
        let bytes = Array(hex.utf8)
        var out = [UInt8](repeating: 0, count: n)
        func nibble(_ c: UInt8) -> UInt8 {
            switch c {
            case 48...57: return c - 48
            case 65...70: return c - 55
            case 97...102: return c - 87
            default: return 0
            }
        }
        for i in 0..<n where i * 2 + 1 < bytes.count {
            out[i] = (nibble(bytes[i * 2]) << 4) | nibble(bytes[i * 2 + 1])
        }
        return out
    }
}

// Segmented peak meter: green below -18 dBFS, yellow to -6 dBFS, red above (solid red on clip).
func drawMeterBar(_ ctx: GraphicsContext, _ rect: CGRect, _ code: UInt8, vertical: Bool = true) {
    ctx.fill(Path(rect), with: .color(Color(white: 0.07)))
    guard code > 0, rect.height > 0, rect.width > 0 else { return }
    let len = vertical ? rect.height : rect.width
    let fill = max(1, len * CGFloat(code) / 255.0)
    let zones: [(CGFloat, CGFloat, Color)] = [
        (0, 0.698, .green), (0.698, 0.897, .yellow), (0.897, 1.0, .red)
    ]
    for (a, b, color) in zones {
        let lo = len * a
        let hi = min(len * b, fill)
        guard hi > lo else { continue }
        let r = vertical
            ? CGRect(x: rect.minX, y: rect.maxY - hi, width: rect.width, height: hi - lo)
            : CGRect(x: rect.minX + lo, y: rect.minY, width: hi - lo, height: rect.height)
        ctx.fill(Path(r), with: .color(code >= 255 ? .red : color))
    }
}

struct LevelMetersPanel: View {
    @ObservedObject var meters: MeterModel
    let count: Int

    private let raised = Color(red: 0.18, green: 0.19, blue: 0.20)
    private let accent = Color(red: 0.18, green: 0.55, blue: 0.82)

    var body: some View {
        VStack(alignment: .leading, spacing: 8) {
            HStack(spacing: 7) {
                Image(systemName: "chart.bar.fill").foregroundColor(accent)
                Text("LEVEL METERS").font(.system(size: 11, weight: .bold)).tracking(1.1).foregroundColor(.secondary)
            }
            .padding(.top, 4)

            Canvas { ctx, size in
                let n = max(count, 1)
                let cols = n > 32 ? 2 : 1
                let rowsPerCol = (n + cols - 1) / cols
                let colGap: CGFloat = 10
                let colW = (size.width - CGFloat(cols - 1) * colGap) / CGFloat(cols)
                let headerH: CGFloat = 18
                let rowH = min(max((size.height - headerH) / CGFloat(max(rowsPerCol, 1)), 9), 22)
                let barH = min(max(rowH - 4, 5), 13)

                for col in 0..<cols {
                    let cx0 = CGFloat(col) * (colW + colGap)
                    let numW: CGFloat = 20
                    let barGap: CGFloat = 6
                    let barW = max(16, (colW - numW - barGap) / 2)
                    let txX = cx0 + numW
                    let rxX = txX + barW + barGap

                    ctx.draw(Text("CH").font(.system(size: 9, weight: .semibold, design: .monospaced)).foregroundColor(.secondary),
                             at: CGPoint(x: cx0 + 8, y: headerH / 2))
                    ctx.draw(Text("TX").font(.system(size: 9, weight: .semibold, design: .monospaced)).foregroundColor(.secondary),
                             at: CGPoint(x: txX + barW / 2, y: headerH / 2))
                    ctx.draw(Text("RX").font(.system(size: 9, weight: .semibold, design: .monospaced)).foregroundColor(.secondary),
                             at: CGPoint(x: rxX + barW / 2, y: headerH / 2))

                    for r in 0..<rowsPerCol {
                        let ch = col * rowsPerCol + r
                        if ch >= n { break }
                        let ry = headerH + CGFloat(r) * rowH
                        let by = ry + (rowH - barH) / 2
                        ctx.draw(Text("\(ch + 1)").font(.system(size: 9, design: .monospaced)).foregroundColor(.secondary),
                                 at: CGPoint(x: cx0 + 9, y: ry + rowH / 2))
                        let txCode: UInt8 = ch < meters.tx.count ? meters.tx[ch] : 0
                        let rxCode: UInt8 = ch < meters.rx.count ? meters.rx[ch] : 0
                        drawMeterBar(ctx, CGRect(x: txX, y: by, width: barW, height: barH), txCode, vertical: false)
                        drawMeterBar(ctx, CGRect(x: rxX, y: by, width: barW, height: barH), rxCode, vertical: false)
                    }
                }
            }
            .padding(10)
            .frame(maxWidth: .infinity, maxHeight: .infinity)
            .background(raised, in: RoundedRectangle(cornerRadius: 7))
        }
        .padding(14)
    }
}

struct MiniMeter: View {
    @ObservedObject var meters: MeterModel
    let index: Int

    var body: some View {
        Canvas { ctx, size in
            drawMeterBar(ctx, CGRect(origin: .zero, size: size), index < meters.rx.count ? meters.rx[index] : 0)
        }
        .frame(width: 7, height: 16)
    }
}

final class Daemon: ObservableObject {
    private enum Key {
        static let iface = "netaudiovs.iface"
        static let tx = "netaudiovs.txChannels"
        static let rx = "netaudiovs.rxChannels"
        static let latency = "netaudiovs.latency"
        static let tone = "netaudiovs.tone"
        static let toneChannel = "netaudiovs.toneChannel"
        static let rxFollow = "netaudiovs.rxFollow"
        static let ptpLeader = "netaudiovs.ptpLeader"
        static let deviceName = "netaudiovs.deviceName"
        static let rxPatches = "netaudiovs.rxPatches"
    }

    private let defaults = UserDefaults.standard
    private var loading = true

    @Published var interfaces: [NetworkInterface] = []
    @Published var selected: String = "" { didSet { save(selected, Key.iface) } }
    @Published var channelCount = 16 {
        didSet {
            txChannels = channelCount
            rxChannels = channelCount
        }
    }
    @Published var txChannels = 16 { didSet { save(txChannels, Key.tx) } }
    @Published var rxChannels = 16 { didSet { save(rxChannels, Key.rx) } }
    @Published var latency = 4 { didSet { save(latency, Key.latency) } }
    @Published var tone = false { didSet { save(tone, Key.tone) } }
    @Published var toneChannel = 1 { didSet { save(toneChannel, Key.toneChannel) } }
    @Published var rxFollow = true {
        didSet {
            save(rxFollow, Key.rxFollow)
            if !loading && running { sendCommand(rxFollow ? "RX_FOLLOW\t1" : "RX_FOLLOW\t0") }
        }
    }
    @Published var ptpLeader = false { didSet { save(ptpLeader, Key.ptpLeader) } }
    @Published var deviceName = "NetAudioVS" { didSet { save(deviceName, Key.deviceName) } }

    @Published var running = false
    @Published var status = "Idle"
    @Published var ptp = "free"
    @Published var ptpGrandmaster = ""

    @Published var routes: [String] = []
    @Published var skipNotes: [String] = []
    @Published var discoveredStreams: [DiscoveredStream] = []
    @Published var rxPatches: [MatrixPatch] = []
    @Published var txSigMask: UInt64 = 0
    @Published var rxSigMask: UInt64 = 0
    @Published var lateTicks: UInt64 = 0
    let meters = MeterModel()

    private var process: Process?
    private var inputPipe: Pipe?
    private var pendingOut = ""
    private var stagingStreams: [DiscoveredStream] = []
    private var stagingPatches: [MatrixPatch] = []
    let binary: String
    static let appVersion: String =
        (Bundle.main.infoDictionary?["CFBundleShortVersionString"] as? String)
        .flatMap { $0.isEmpty ? nil : $0 } ?? "0.4.2"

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
        let presets = [2, 4, 8, 16, 32, 48, 64]
        let savedMax = max(txChannels, rxChannels)
        let snapped = presets.first(where: { savedMax <= $0 }) ?? 64
        channelCount = snapped
        if defaults.object(forKey: Key.latency) != nil {
            let l = defaults.integer(forKey: Key.latency)
            if [4, 6, 10].contains(l) { latency = l }
        }
        if defaults.object(forKey: Key.tone) != nil { tone = defaults.bool(forKey: Key.tone) }
        if defaults.object(forKey: Key.toneChannel) != nil { toneChannel = max(1, defaults.integer(forKey: Key.toneChannel)) }
        if defaults.object(forKey: Key.rxFollow) != nil { rxFollow = defaults.bool(forKey: Key.rxFollow) }
        if defaults.object(forKey: Key.ptpLeader) != nil { ptpLeader = defaults.bool(forKey: Key.ptpLeader) }
        if let name = defaults.string(forKey: Key.deviceName), !name.isEmpty {
            deviceName = (name == "NetAudioVS-Church") ? "NetAudioVS" : name
        }
        if let data = defaults.data(forKey: Key.rxPatches),
           let decoded = try? JSONDecoder().decode([MatrixPatch].self, from: data) {
            rxPatches = decoded
        }
    }

    private func savePatches() {
        guard !loading else { return }
        if let data = try? JSONEncoder().encode(rxPatches) {
            defaults.set(data, forKey: Key.rxPatches)
        }
    }

    private func save(_ value: Any, _ key: String) {
        guard !loading else { return }
        defaults.set(value, forKey: key)
    }

    static func locateBinary() -> String {
        var candidates: [String] = []
        if let bundled = Bundle.main.path(forResource: "netaudiovs", ofType: nil) { candidates.append(bundled) }
        candidates += ["/usr/local/bin/netaudiovs", "/opt/homebrew/bin/netaudiovs", "./build/netaudiovs"]
        return candidates.first { FileManager.default.isExecutableFile(atPath: $0) } ?? "netaudiovs"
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
        pendingOut = ""
        let name = deviceName.trimmingCharacters(in: .whitespacesAndNewlines)
        var args = ["run", "--control", "--iface", selected, "--tx", "\(txChannels)", "--rx", "\(rxChannels)",
                    "--latency", "\(latency)"]
        if !name.isEmpty { args += ["--name", name] }
        if tone {
            args.append("--tone")
            let clampedCh = min(max(toneChannel, 1), max(txChannels, 1))
            args += ["--tone-ch", "\(clampedCh)"]
        }
        if rxFollow {
            args.append("--rx-follow")
        } else {
            for p in rxPatches where p.localRxCh >= 0 && p.localRxCh < rxChannels {
                args += ["--rx-patch", "\(p.multicastIp):\(p.rtpPort):\(p.streamChannels):\(p.srcCh + 1):\(p.localRxCh + 1):\(p.sampleRate):\(p.bitDepth)"]
            }
        }
        if ptpLeader { args.append("--ptp-leader") }
        let p = Process()
        p.executableURL = URL(fileURLWithPath: binary)
        p.arguments = args
        let pipe = Pipe()
        let inPipe = Pipe()
        p.standardOutput = pipe
        p.standardError = pipe
        p.standardInput = inPipe
        pipe.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let data = handle.availableData
            guard let text = String(data: data, encoding: .utf8), !text.isEmpty else { return }
            DispatchQueue.main.async { self?.consume(text) }
        }
        do {
            try p.run()
            process = p
            inputPipe = inPipe
            running = true
            status = "Starting..."
        } catch {
            status = "Cannot start: \(error.localizedDescription)"
        }
    }

    private func sendCommand(_ cmd: String) {
        guard running, let fh = inputPipe?.fileHandleForWriting,
              let data = (cmd + "\n").data(using: .utf8) else { return }
        try? fh.write(contentsOf: data)
    }

    private func cleanTab(_ s: String) -> String {
        s.replacingOccurrences(of: "\t", with: " ")
         .replacingOccurrences(of: "\r", with: " ")
         .replacingOccurrences(of: "\n", with: " ")
    }

    func setPatch(localRxCh: Int, col: TxColItem) {
        rxPatches.removeAll { $0.localRxCh == localRxCh }
        let p = MatrixPatch(localRxCh: localRxCh, multicastIp: col.multicastIp, rtpPort: col.rtpPort,
                            streamChannels: col.streamChannels, srcCh: col.ch, srcDevice: col.groupTitle,
                            sampleRate: col.sampleRate, bitDepth: col.bitDepth)
        rxPatches.append(p)
        savePatches()
        if running {
            sendCommand("PATCH\t\(localRxCh + 1)\t\(p.multicastIp)\t\(p.rtpPort)\t\(p.streamChannels)\t\(p.srcCh + 1)\t\(p.sampleRate)\t\(p.bitDepth)\t\(cleanTab(p.srcDevice))")
        }
    }

    func clearPatch(localRxCh: Int) {
        rxPatches.removeAll { $0.localRxCh == localRxCh }
        savePatches()
        if running { sendCommand("UNPATCH\t\(localRxCh + 1)") }
    }

    func clearAllPatches() {
        rxPatches.removeAll()
        savePatches()
        if running { sendCommand("CLEAR_PATCHES") }
    }

    func patchGroup1to1(_ group: TxGroupSpan, baseRx: Int = 0) {
        for (idx, col) in group.cols.enumerated() where baseRx + idx < rxChannels {
            setPatch(localRxCh: baseRx + idx, col: col)
        }
    }

    func patchAll1to1() {
        var nextRx = 0
        for g in matrixGroups() where !g.isPhantom {
            for col in g.cols where nextRx < rxChannels {
                setPatch(localRxCh: nextRx, col: col)
                nextRx += 1
            }
        }
    }

    func matrixGroups() -> [TxGroupSpan] {
        var groups: [TxGroupSpan] = []
        for s in discoveredStreams where !s.isLocal {
            let key = "\(s.multicastIp):\(s.rtpPort)"
            let title = s.sessionName.isEmpty ? s.multicastIp : s.sessionName
            let cols = (0..<max(s.channels, 1)).map { ch in
                TxColItem(id: "\(key)#\(ch)", groupTitle: title, multicastIp: s.multicastIp,
                          rtpPort: s.rtpPort, streamChannels: s.channels, ch: ch,
                          label: ch < s.labels.count ? s.labels[ch] : "",
                          sampleRate: s.sampleRate, bitDepth: s.bitDepth, isPhantom: false)
            }
            groups.append(TxGroupSpan(id: key, title: title, multicastIp: s.multicastIp,
                                      rtpPort: s.rtpPort, streamChannels: s.channels,
                                      sampleRate: s.sampleRate, bitDepth: s.bitDepth,
                                      cols: cols, isPhantom: false))
        }
        for p in rxPatches {
            let key = "\(p.multicastIp):\(p.rtpPort)"
            if !groups.contains(where: { $0.id == key }) {
                let title = p.srcDevice.isEmpty ? "\(p.multicastIp) (offline)" : "\(p.srcDevice) (offline)"
                let cols = (0..<max(p.streamChannels, 1)).map { ch in
                    TxColItem(id: "\(key)#\(ch)", groupTitle: title, multicastIp: p.multicastIp,
                              rtpPort: p.rtpPort, streamChannels: p.streamChannels, ch: ch,
                              label: "",
                              sampleRate: p.sampleRate, bitDepth: p.bitDepth, isPhantom: true)
                }
                groups.append(TxGroupSpan(id: key, title: title, multicastIp: p.multicastIp,
                                          rtpPort: p.rtpPort, streamChannels: p.streamChannels,
                                          sampleRate: p.sampleRate, bitDepth: p.bitDepth,
                                          cols: cols, isPhantom: true))
            }
        }
        return groups
    }

    func isStreamOnline(mcast: String, port: Int) -> Bool {
        discoveredStreams.contains { !$0.isLocal && $0.multicastIp == mcast && $0.rtpPort == port }
    }

    private func consume(_ text: String) {
        pendingOut += text
        while let nl = pendingOut.firstIndex(of: "\n") {
            let s = String(pendingOut[..<nl]).trimmingCharacters(in: .newlines)
            pendingOut.removeSubrange(...nl)
            if s.hasPrefix("@") {
                handleProto(s)
                continue
            }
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

    private func handleProto(_ line: String) {
        if line == "@STREAMS_BEGIN" {
            stagingStreams.removeAll()
        } else if line.hasPrefix("@STREAM\t") {
            let f = line.components(separatedBy: "\t")
            if f.count >= 10 {
                let labels = f.count >= 11 && !f[10].isEmpty ? f[10].components(separatedBy: ",") : []
                stagingStreams.append(DiscoveredStream(
                    id: f[1], sessionName: f[2], originIp: f[3], multicastIp: f[4],
                    rtpPort: Int(f[5]) ?? 5004, channels: Int(f[6]) ?? 8,
                    sampleRate: Int(f[7]) ?? 48000, bitDepth: Int(f[8]) ?? 24,
                    isLocal: (Int(f[9]) ?? 0) != 0, labels: labels))
            }
        } else if line == "@STREAMS_END" {
            discoveredStreams = stagingStreams
        } else if line == "@PATCH_BEGIN" {
            stagingPatches.removeAll()
        } else if line.hasPrefix("@PATCH\t") {
            let f = line.components(separatedBy: "\t")
            if f.count >= 6, let local = Int(f[1]), let port = Int(f[3]),
               let src = Int(f[4]), let sch = Int(f[5]), local > 0, src > 0, sch > 0 {
                let dev = f.count >= 7 ? f[6] : ""
                stagingPatches.append(MatrixPatch(
                    localRxCh: local - 1, multicastIp: f[2], rtpPort: port,
                    streamChannels: sch, srcCh: src - 1, srcDevice: dev,
                    sampleRate: 48000, bitDepth: 24))
            }
        } else if line == "@PATCH_END" {
            rxPatches = stagingPatches
            if !rxFollow { savePatches() }
        } else if line.hasPrefix("@SIG\t") {
            let f = line.components(separatedBy: "\t")
            if f.count >= 4 {
                txSigMask = UInt64(f[1], radix: 16) ?? 0
                rxSigMask = UInt64(f[2], radix: 16) ?? 0
                lateTicks = UInt64(f[3]) ?? 0
                if f.count >= 5 { ptpGrandmaster = f[4] }
            }
        } else if line.hasPrefix("@MTR\t") {
            let f = line.components(separatedBy: "\t")
            if f.count >= 5 {
                meters.update(tx: MeterModel.decode(f[3], Int(f[1]) ?? 0),
                              rx: MeterModel.decode(f[4], Int(f[2]) ?? 0))
            }
        }
    }

    func stop() {
        if running { sendCommand("QUIT") }
        try? inputPipe?.fileHandleForWriting.close()
        inputPipe = nil
        process?.terminate()
        process = nil
        running = false
        ptp = "free"
        ptpGrandmaster = ""
        txSigMask = 0
        rxSigMask = 0
        lateTicks = 0
        meters.reset()
        routes.removeAll()
        skipNotes.removeAll()
        if rxFollow,
           let data = defaults.data(forKey: Key.rxPatches),
           let decoded = try? JSONDecoder().decode([MatrixPatch].self, from: data) {
            rxPatches = decoded
        }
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
struct NetAudioVSApp: App {
    @StateObject private var daemon = Daemon()

    var body: some Scene {
        WindowGroup {
            PanelView(daemon: daemon)
                .frame(minWidth: 1040, idealWidth: 1240, minHeight: 650, idealHeight: 720)
                .background(WindowFrameAutosave(name: "NetAudioVSControlPanelV37"))
                .navigationTitle("NetAudioVS v\(Daemon.appVersion) - AES67 Control Panel")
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
        return VStack(spacing: 0) {
            header
            Divider().overlay(Color.white.opacity(0.08))
            HStack(spacing: 0) {
                RoutingMatrixView(daemon: daemon)
                    .frame(minWidth: 380, maxWidth: .infinity, maxHeight: .infinity)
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
                    .padding(18)
                }
                .frame(width: 440)
                .background(canvas)
                Divider().overlay(Color.white.opacity(0.08))
                LevelMetersPanel(meters: daemon.meters, count: daemon.channelCount)
                    .frame(width: daemon.channelCount > 32 ? 300 : 250)
                    .background(canvas)
            }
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
            Text("NetAudioVS").font(.system(size: 19, weight: .semibold))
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
                TextField("NetAudioVS", text: $daemon.deviceName)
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
                VStack(alignment: .leading, spacing: 6) {
                    Text("Channels (TX \u{00D7} RX)").font(.caption).foregroundColor(.secondary)
                    Picker("Channels (TX \u{00D7} RX)", selection: $daemon.channelCount) {
                        ForEach([2, 4, 8, 16, 32, 48, 64], id: \.self) { n in Text("\(n)x\(n)").tag(n) }
                    }
                    .labelsHidden()
                    .frame(maxWidth: .infinity)
                }
                .frame(maxWidth: .infinity)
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
                Text(daemon.ptpGrandmaster.isEmpty || daemon.ptp.uppercased() == "FREE"
                     ? daemon.ptp.uppercased()
                     : "\(daemon.ptp.uppercased()) \u{00B7} \(daemon.ptpGrandmaster)")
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
                .lineLimit(3)
                .fixedSize(horizontal: false, vertical: true)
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

struct RoutingMatrixView: View {
    @ObservedObject var daemon: Daemon
    @State private var hoverCol: String?
    @State private var hoverRow: Int?

    private let panel = Color(red: 0.12, green: 0.13, blue: 0.14)
    private let raised = Color(red: 0.18, green: 0.19, blue: 0.20)
    private let canvas = Color(red: 0.10, green: 0.11, blue: 0.12)
    private let accent = Color(red: 0.18, green: 0.55, blue: 0.82)
    private let border = Color.white.opacity(0.08)
    private let leftW: CGFloat = 228
    private let cellH: CGFloat = 26

    private func colWidth(for count: Int) -> CGFloat {
        max(30, ceil(216.0 / CGFloat(max(count, 1))))
    }

    var body: some View {
        let groups = daemon.matrixGroups()
        let cols = groups.flatMap { $0.cols }
        let rxCount = max(daemon.rxChannels, 1)

        return VStack(spacing: 0) {
            toolbar(groupsCount: groups.count, colsCount: cols.count, rxCount: rxCount)
            Divider().overlay(border)
            ScrollView([.horizontal, .vertical]) {
                VStack(alignment: .leading, spacing: 0) {
                    columnHeaders(groups: groups)
                    if cols.isEmpty {
                        emptyBanner
                    }
                    ForEach(0..<rxCount, id: \.self) { row in
                        matrixRow(row: row, groups: groups)
                    }
                }
            }
            .background(canvas)
            Divider().overlay(border)
            statusBar(cols: cols)
        }
        .preferredColorScheme(.dark)
    }

    private func toolbar(groupsCount: Int, colsCount: Int, rxCount: Int) -> some View {
        HStack(spacing: 12) {
            Text("Matrix  \u{00B7}  \(groupsCount) \(groupsCount == 1 ? "flow" : "flows") (\(colsCount) TX)  \u{00B7}  \(rxCount) RX  \u{00B7}  \(daemon.rxPatches.count) patched")
                .font(.system(size: 12, weight: .semibold))
                .lineLimit(1)
            Spacer()
            Toggle("Auto-follow", isOn: $daemon.rxFollow).toggleStyle(.switch)
            Button("1:1 All") { daemon.patchAll1to1() }.buttonStyle(.borderedProminent).tint(accent)
            Button("Clear All") { daemon.clearAllPatches() }.buttonStyle(.bordered)
        }
        .padding(.horizontal, 16).padding(.vertical, 10)
        .background(panel)
    }

    private func statusBar(cols: [TxColItem]) -> some View {
        HStack {
            if let cid = hoverCol, let hc = cols.first(where: { $0.id == cid }) {
                let rowInfo = hoverRow.map { "  ->  RX \($0 + 1)" } ?? ""
                let lblInfo = hc.label.isEmpty ? "" : " (\(hc.label))"
                Text("\(hc.groupTitle)  \u{00B7}  TX Ch \(hc.ch + 1)\(lblInfo) (\(hc.multicastIp):\(hc.rtpPort))\(rowInfo)")
                    .font(.system(size: 11))
                    .foregroundColor(.secondary)
                    .lineLimit(1)
            } else {
                Text("Hover a cell to inspect stream details  \u{00B7}  Click to patch / unpatch")
                    .font(.system(size: 11))
                    .foregroundColor(.secondary)
            }
            Spacer()
        }
        .padding(.horizontal, 12).padding(.vertical, 5)
        .background(panel)
    }

    private var emptyBanner: some View {
        Text(daemon.running
             ? "Listening for AES67 transmitters via SAP (239.255.255.255:9875)... Start NetAudioVS on another Mac/Windows PC or enable AES67 on Dante."
             : "Press Start to discover AES67 transmitters on the LAN, then click TX \u{00D7} RX intersections to patch.")
            .font(.caption)
            .foregroundColor(.secondary)
            .padding(20)
    }

    private func columnHeaders(groups: [TxGroupSpan]) -> some View {
        HStack(spacing: 0) {
            VStack(alignment: .leading, spacing: 2) {
                Text("LOCAL RX  \\  REMOTE TX")
                    .font(.system(size: 10, weight: .bold))
                    .foregroundColor(accent)
                Text(daemon.deviceName)
                    .font(.caption)
                    .lineLimit(1)
            }
            .padding(.horizontal, 10)
            .frame(width: leftW, height: 66, alignment: .leading)
            .background(raised)
            .overlay(Rectangle().stroke(border, lineWidth: 1))

            ForEach(groups) { grp in
                groupHeader(grp: grp)
            }
        }
    }

    private func groupHeader(grp: TxGroupSpan) -> some View {
        let cw = colWidth(for: grp.cols.count)
        return VStack(spacing: 0) {
            HStack(spacing: 4) {
                Text(grp.title)
                    .font(.system(size: 11, weight: .semibold))
                    .foregroundColor(grp.isPhantom ? .orange : accent)
                    .lineLimit(2)
                    .fixedSize(horizontal: false, vertical: true)
                Spacer(minLength: 2)
                if !grp.isPhantom && grp.cols.count >= 2 {
                    Button("1:1") { daemon.patchGroup1to1(grp) }
                        .font(.system(size: 10, weight: .bold))
                        .buttonStyle(.bordered)
                        .controlSize(.mini)
                }
            }
            .padding(.horizontal, 8)
            .frame(width: cw * CGFloat(grp.cols.count), height: 40)
            .background(grp.isPhantom ? Color.orange.opacity(0.12) : raised)

            HStack(spacing: 0) {
                ForEach(grp.cols) { col in
                    let colText = (cw >= 54 && !col.label.isEmpty) ? col.label : "\(col.ch + 1)"
                    Text(colText)
                        .font(.system(size: 10, design: .monospaced))
                        .lineLimit(1)
                        .foregroundColor(hoverCol == col.id ? .white : .secondary)
                        .frame(width: cw, height: 26)
                        .background(hoverCol == col.id ? Color.white.opacity(0.08) : panel)
                        .overlay(Rectangle().stroke(border, lineWidth: 0.5))
                }
            }
        }
        .overlay(Rectangle().stroke(Color.white.opacity(0.16), lineWidth: 1))
    }

    private func matrixRow(row: Int, groups: [TxGroupSpan]) -> some View {
        let activePatch = daemon.rxPatches.first { $0.localRxCh == row }
        let hasSig = row < 64 && ((daemon.rxSigMask & (1 << row)) != 0)
        return HStack(spacing: 0) {
            rowLabel(row: row, activePatch: activePatch, hasSig: hasSig)
            ForEach(groups) { grp in
                groupCells(row: row, grp: grp, activePatch: activePatch)
            }
        }
    }

    private func groupCells(row: Int, grp: TxGroupSpan, activePatch: MatrixPatch?) -> some View {
        let cw = colWidth(for: grp.cols.count)
        return ForEach(grp.cols) { col in
            matrixCell(row: row, col: col, width: cw, activePatch: activePatch)
        }
    }

    private func rowLabel(row: Int, activePatch: MatrixPatch?, hasSig: Bool) -> some View {
        HStack(spacing: 6) {
            MiniMeter(meters: daemon.meters, index: row)
            Text("RX \(row + 1)")
                .font(.system(size: 11, design: .monospaced))
                .foregroundColor(hoverRow == row ? .white : .secondary)
            Spacer(minLength: 4)
            if let p = activePatch {
                let shortDev = p.srcDevice.components(separatedBy: " : ").first ?? p.multicastIp
                Text("\(shortDev):\(p.srcCh + 1)")
                    .font(.system(size: 10, design: .monospaced))
                    .foregroundColor(daemon.isStreamOnline(mcast: p.multicastIp, port: p.rtpPort) ? .green : .orange)
                    .lineLimit(1)
            }
        }
        .padding(.horizontal, 10)
        .frame(width: leftW, height: cellH)
        .background(hoverRow == row ? Color.white.opacity(0.07) : panel)
        .overlay(Rectangle().stroke(border, lineWidth: 0.5))
    }

    private func matrixCell(row: Int, col: TxColItem, width: CGFloat, activePatch: MatrixPatch?) -> some View {
        let checked = activePatch?.multicastIp == col.multicastIp &&
            activePatch?.rtpPort == col.rtpPort &&
            activePatch?.srcCh == col.ch
        let online = daemon.isStreamOnline(mcast: col.multicastIp, port: col.rtpPort)
        let hi = (hoverRow == row || hoverCol == col.id)
        let bg = hi ? Color.white.opacity(0.06) : (row % 2 == 0 ? canvas : Color.white.opacity(0.02))
        return ZStack {
            Rectangle().fill(bg)
            if checked {
                Image(systemName: "checkmark.circle.fill")
                    .font(.system(size: 15))
                    .foregroundColor(online ? .green : .orange)
            }
        }
        .frame(width: width, height: cellH)
        .overlay(Rectangle().stroke(border, lineWidth: 0.5))
        .contentShape(Rectangle())
        .onHover { inside in
            if inside { hoverCol = col.id; hoverRow = row }
        }
        .onTapGesture {
            if checked {
                daemon.clearPatch(localRxCh: row)
            } else {
                daemon.setPatch(localRxCh: row, col: col)
            }
        }
    }
}
