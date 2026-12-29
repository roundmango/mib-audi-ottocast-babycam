import AppKit
import AVFoundation
import Network

/// Reads raw Annex-B H.264 over TCP and hands decodable frames to every attached display layer.
final class CameraFeed {
    static let shared = CameraFeed()
    private let q = DispatchQueue(label: "feed")
    private var conn: NWConnection?
    private var buf = Data(), sps: Data?, pps: Data?, format: CMVideoFormatDescription?
    private var picture = Data()   // length-prefixed slices of the picture being assembled
    private var layers: [AVSampleBufferDisplayLayer] = []
    private(set) var frames = 0
    var host = ProcessInfo.processInfo.environment["FEED_HOST"] ?? "127.0.0.1"
    var port = UInt16(ProcessInfo.processInfo.environment["FEED_PORT"] ?? "") ?? 18554

    func attach(_ l: AVSampleBufferDisplayLayer) { q.async { self.layers.append(l) } }
    func detach(_ l: AVSampleBufferDisplayLayer) { q.async { self.layers.removeAll { $0 === l } } }
    func start() { q.async { if self.conn == nil { self.connect() } } }

    private func connect() {
        buf.removeAll(); picture.removeAll()
        let c = NWConnection(host: .init(host), port: .init(rawValue: port)!, using: .tcp)
        conn = c
        c.stateUpdateHandler = { [weak self] s in
            switch s {
            case .ready: NSLog("feed: connected"); self?.read(c)
            case .failed(let e), .waiting(let e): NSLog("feed: \(e)"); self?.retry(c)
            default: break
            }
        }
        c.start(queue: q)
    }
    private func retry(_ c: NWConnection) {
        guard c === conn else { return }
        c.cancel(); conn = nil
        q.asyncAfter(deadline: .now() + 1) { if self.conn == nil { self.connect() } }
    }
    private func read(_ c: NWConnection) {
        c.receive(minimumIncompleteLength: 1, maximumLength: 1 << 16) { [weak self] d, _, done, err in
            guard let self else { return }
            if let d { self.buf.append(d); self.parse() }
            if done || err != nil { self.retry(c) } else { self.read(c) }
        }
    }
    /// Splits on start codes; the last (possibly partial) NAL stays in the buffer.
    private func parse() {
        let b = [UInt8](buf); var starts: [Int] = []; var i = 0
        while i + 2 < b.count {
            if b[i] == 0, b[i+1] == 0, b[i+2] == 1 { starts.append(i); i += 3 } else { i += 1 }
        }
        guard starts.count > 1 else { return }
        for (s, e) in zip(starts, starts.dropFirst()) {
            var end = e
            while end > s + 3, b[end-1] == 0 { end -= 1 }
            if end > s + 3 { nal(Data(b[(s+3)..<end])) }
        }
        buf = Data(b[starts.last!...])
    }
    private func nal(_ n: Data) {
        switch n[n.startIndex] & 0x1f {
        case 7: flush(); if sps != n { sps = n; format = nil }
        case 8: flush(); if pps != n { pps = n; format = nil }
        case 1, 5:
            // first_mb_in_slice == 0 (leading bit set) starts a new picture
            if n.count > 1, n[n.startIndex + 1] & 0x80 != 0 { flush() }
            var len = UInt32(n.count).bigEndian
            picture.append(Data(bytes: &len, count: 4)); picture.append(n)
        case 9: flush()
        default: break
        }
    }
    private func flush() {
        guard !picture.isEmpty else { return }
        let d = picture; picture = Data(); show(d)
    }
    private func show(_ d: Data) {
        if format == nil, let sps, let pps {
            sps.withUnsafeBytes { s in pps.withUnsafeBytes { p in
                let ptrs = [s.bindMemory(to: UInt8.self).baseAddress!, p.bindMemory(to: UInt8.self).baseAddress!]
                _ = CMVideoFormatDescriptionCreateFromH264ParameterSets(allocator: nil, parameterSetCount: 2,
                    parameterSetPointers: ptrs, parameterSetSizes: [sps.count, pps.count],
                    nalUnitHeaderLength: 4, formatDescriptionOut: &format)
            } }
        }
        guard let format else { return }
        var bb: CMBlockBuffer?
        CMBlockBufferCreateWithMemoryBlock(allocator: nil, memoryBlock: nil, blockLength: d.count, blockAllocator: nil,
            customBlockSource: nil, offsetToData: 0, dataLength: d.count, flags: kCMBlockBufferAssureMemoryNowFlag, blockBufferOut: &bb)
        guard let bb else { return }
        d.withUnsafeBytes { _ = CMBlockBufferReplaceDataBytes(with: $0.baseAddress!, blockBuffer: bb, offsetIntoDestination: 0, dataLength: d.count) }
        var sb: CMSampleBuffer?; var size = d.count
        CMSampleBufferCreateReady(allocator: nil, dataBuffer: bb, formatDescription: format, sampleCount: 1,
            sampleTimingEntryCount: 0, sampleTimingArray: nil, sampleSizeEntryCount: 1, sampleSizeArray: &size, sampleBufferOut: &sb)
        guard let sb else { return }
        if let a = CMSampleBufferGetSampleAttachmentsArray(sb, createIfNecessary: true) as? [NSMutableDictionary] {
            a.first?[kCMSampleAttachmentKey_DisplayImmediately as String] = true
        }
        frames += 1
        if frames == 1 || frames % 100 == 0 { NSLog("feed: frame \(frames), layers \(layers.count)") }
        for l in layers {
            if l.sampleBufferRenderer.status == .failed { l.sampleBufferRenderer.flush() }
            l.sampleBufferRenderer.enqueue(sb)
        }
    }
}

final class VideoView: NSView {
    let video = AVSampleBufferDisplayLayer()
    override init(frame: NSRect) {
        super.init(frame: frame)
        layer = video; wantsLayer = true
        video.backgroundColor = NSColor.black.cgColor; video.videoGravity = .resizeAspect
    }
    required init?(coder: NSCoder) { fatalError() }
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    var window: NSWindow!, timer: Timer?, last = 0
    let status = NSTextField(labelWithString: "Waiting for the camera…")
    func applicationDidFinishLaunching(_ n: Notification) {
        let v = VideoView(frame: NSRect(x: 0, y: 0, width: 960, height: 540))
        window = NSWindow(contentRect: v.frame, styleMask: [.titled, .closable, .resizable, .miniaturizable], backing: .buffered, defer: false)
        window.title = "Baby Cam"; window.contentAspectRatio = NSSize(width: 16, height: 9); window.contentView = v
        status.font = .systemFont(ofSize: 22, weight: .medium); status.textColor = .white
        status.translatesAutoresizingMaskIntoConstraints = false; v.addSubview(status)
        NSLayoutConstraint.activate([status.centerXAnchor.constraint(equalTo: v.centerXAnchor), status.centerYAnchor.constraint(equalTo: v.centerYAnchor)])
        window.center(); window.makeKeyAndOrderFront(nil); NSApp.activate(ignoringOtherApps: true)
        CameraFeed.shared.attach(v.video); CameraFeed.shared.start()
        timer = Timer.scheduledTimer(withTimeInterval: 2, repeats: true) { [weak self] _ in
            guard let self else { return }
            let now = CameraFeed.shared.frames, live = now > self.last
            self.window.title = live ? "Baby Cam (live, \((now - self.last) / 2) fps)" : "Baby Cam"
            self.status.stringValue = now == 0 ? "Waiting for the camera…" : "Picture stopped, reconnecting…"
            self.status.isHidden = live; self.last = now
        }
    }
    func applicationShouldTerminateAfterLastWindowClosed(_ s: NSApplication) -> Bool { true }
}
let app = NSApplication.shared, delegate = AppDelegate()
app.setActivationPolicy(.regular); app.delegate = delegate; app.run()
