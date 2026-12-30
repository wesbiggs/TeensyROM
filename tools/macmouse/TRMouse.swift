// SPDX-License-Identifier: MIT
// TRMouse: a Mac app that captures the Mac's mouse inside a C64-shaped window and sends it to a
// TeensyROM as MouseInput commands (docs/ControlComms.md, Mouse Input), over USB serial or TCP.
//
//   Mouse mode: click in the window to capture the mouse; movement, buttons and the wheel go to the
//   TR's USB mouse registers. Esc (or switching to another app) lets it go.
//   Touch mode: the window stands for the C64's visible frame, borders included; holding the left
//   button on it is a finger on a touch screen.
//
// Build: tools/macmouse/build.sh, then ./TRMouse [--port /dev/cu.usbmodemNNNN | --tcp HOST[:PORT]]
//        [--divider N] [--touch]

import AppKit
import Darwin

// MARK: - The link to the board

struct LinkError: Error { let message: String }

// A serial port or TCP socket, blocking, read with a time-out
final class FDLink {
    let fd: Int32
    init(fd: Int32) { self.fd = fd }

    func write(_ bytes: [UInt8]) -> Bool {
        var off = 0
        while off < bytes.count {
            let left = bytes.count - off
            let n = bytes.withUnsafeBufferPointer { Darwin.write(fd, $0.baseAddress! + off, left) }
            if n < 0 {
                if errno == EINTR { continue }
                return false
            }
            off += n
        }
        return true
    }

    func read(_ count: Int, timeout: Double) -> [UInt8] {
        var out = [UInt8]()
        var buf = [UInt8](repeating: 0, count: count)
        let end = Date().addingTimeInterval(timeout)
        while out.count < count {
            let left = end.timeIntervalSinceNow
            if left <= 0 { break }
            var pfd = pollfd(fd: fd, events: Int16(POLLIN), revents: 0)
            let r = poll(&pfd, 1, Int32(left * 1000) + 1)
            if r < 0 {
                if errno == EINTR { continue }
                break
            }
            if r == 0 { break }
            let want = count - out.count
            let n = buf.withUnsafeMutableBufferPointer { Darwin.read(fd, $0.baseAddress!, want) }
            if n < 0 && errno == EINTR { continue }
            if n <= 0 { break }
            out += buf[0..<n]
        }
        return out
    }

    func drain(_ seconds: Double) {
        let end = Date().addingTimeInterval(seconds)
        while end.timeIntervalSinceNow > 0 { _ = read(256, timeout: 0.05) }
    }

    func close() { Darwin.close(fd) }
}

func openSerial(_ path: String) throws -> FDLink {
    let fd = Darwin.open(path, O_RDWR | O_NOCTTY | O_NONBLOCK)
    guard fd >= 0 else { throw LinkError(message: "Can't open \(path): \(String(cString: strerror(errno)))") }
    var t = termios()
    tcgetattr(fd, &t)
    cfmakeraw(&t)
    cfsetspeed(&t, speed_t(B115200))   // the TR's USB serial runs at USB speed whatever this says
    t.c_cflag |= tcflag_t(CLOCAL | CREAD)
    tcsetattr(fd, TCSANOW, &t)
    let flags = fcntl(fd, F_GETFL)
    _ = fcntl(fd, F_SETFL, flags & ~O_NONBLOCK)
    return FDLink(fd: fd)
}

func openTCP(_ host: String, _ port: String) throws -> FDLink {
    var hints = addrinfo()
    hints.ai_family = AF_UNSPEC
    hints.ai_socktype = SOCK_STREAM
    var res: UnsafeMutablePointer<addrinfo>?
    let rc = getaddrinfo(host, port, &hints, &res)
    guard rc == 0, let first = res else {
        throw LinkError(message: "Can't find \(host): \(String(cString: gai_strerror(rc)))")
    }
    defer { freeaddrinfo(first) }
    var p: UnsafeMutablePointer<addrinfo>? = first
    while let ai = p {
        let fd = socket(ai.pointee.ai_family, ai.pointee.ai_socktype, ai.pointee.ai_protocol)
        if fd >= 0 {
            if connect(fd, ai.pointee.ai_addr, ai.pointee.ai_addrlen) == 0 {
                var one: Int32 = 1
                setsockopt(fd, Int32(IPPROTO_TCP), TCP_NODELAY, &one, socklen_t(MemoryLayout<Int32>.size))
                setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, socklen_t(MemoryLayout<Int32>.size))
                return FDLink(fd: fd)
            }
            Darwin.close(fd)
        }
        p = ai.pointee.ai_next
    }
    throw LinkError(message: "Can't connect to \(host):\(port)")
}

func firstTeensyPort() -> String? {
    let names = (try? FileManager.default.contentsOfDirectory(atPath: "/dev")) ?? []
    return names.filter { $0.hasPrefix("cu.usbmodem") }.sorted().first.map { "/dev/" + $0 }
}

// MARK: - MouseInput

let ackToken: UInt16 = 0x64CC
let failToken: UInt16 = 0x9B7F
let flagAbsolute: UInt8 = 0x01
let flagContact: UInt8 = 0x02

enum SendResult {
    case ok
    case refused(String)
    case noReply
    case unknownCommand
}

final class MouseInputClient {
    let link: FDLink
    init(link: FDLink) { self.link = link }

    // The board also prints lines of its own over the same link (a handler starting, a file loading), so
    //  a reply is the first AckToken or FailToken in what arrives, past any text: neither token's bytes
    //  are printable. Without one, the text that came instead.
    private func reply() -> (UInt16?, String) {
        var prev: UInt8?
        var text = [UInt8]()
        let end = Date().addingTimeInterval(2)
        while end.timeIntervalSinceNow > 0 {
            guard let byte = link.read(1, timeout: end.timeIntervalSinceNow).first else { break }
            if let p = prev {
                let value = UInt16(p) | (UInt16(byte) << 8)
                if value == ackToken { return (value, "") }
                if value == failToken { return (value, line()) }
            }
            prev = byte
            text.append(byte)
            if byte == 0x0A && String(decoding: text, as: UTF8.self).contains("Unk cmd") { break }
        }
        return (nil, String(decoding: text, as: UTF8.self))
    }

    private func line() -> String {
        var text = [UInt8]()
        while text.last != 0x0A {
            let b = link.read(1, timeout: 1)
            if b.isEmpty { break }
            text += b
        }
        return String(decoding: text, as: UTF8.self).trimmingCharacters(in: .whitespacesAndNewlines)
    }

    // Two round trips: nothing past the token goes until the board's first AckToken, so firmware without
    //  the command never reads the input as commands of its own
    func send(flags: UInt8, buttons: UInt8, x: UInt16, y: UInt16, wheel: Int8) -> SendResult {
        guard link.write([0x64, 0xF7]) else { return .noReply }
        let (first, firstText) = reply()
        guard let v1 = first else { return firstText.contains("Unk cmd") ? .unknownCommand : .noReply }
        if v1 == failToken { return .refused(firstText) }
        let payload: [UInt8] = [flags, buttons, UInt8(x >> 8), UInt8(x & 0xff), UInt8(y >> 8), UInt8(y & 0xff),
                                UInt8(bitPattern: wheel)]
        guard link.write(payload) else { return .noReply }
        let (second, secondText) = reply()
        guard let v2 = second else { return .noReply }
        return v2 == ackToken ? .ok : .refused(secondText)
    }
}

// MARK: - What waits to be sent

// The window adds to this; the sender takes from it. Movement and the wheel add up while a command is
//  on its way; a change of buttons or of touch contact is kept in order, so a quick click or tap
//  still reaches the C64 as a press and a release.
final class Pending {
    let cond = NSCondition()
    var dx = 0, dy = 0, wheel = 0           // USB counts, wheel notches
    var buttonStates: [UInt8] = []          // button states not yet sent, oldest first
    var touches: [(contact: Bool, x: UInt16, y: UInt16)] = []
    var stopped = false

    func move(_ x: Int, _ y: Int) { cond.lock(); dx += x; dy += y; cond.signal(); cond.unlock() }
    func scroll(_ notches: Int) { cond.lock(); wheel += notches; cond.signal(); cond.unlock() }
    func buttons(_ state: UInt8) { cond.lock(); buttonStates.append(state); cond.signal(); cond.unlock() }
    func touch(_ contact: Bool, _ x: UInt16, _ y: UInt16) {
        cond.lock()
        if let last = touches.last, last.contact == contact { touches[touches.count - 1] = (contact, x, y) }
        else { touches.append((contact, x, y)) }
        cond.signal()
        cond.unlock()
    }
    func stop() { cond.lock(); stopped = true; cond.signal(); cond.unlock() }
}

// A driver reads the buttons once a frame or so, and the light pen needs a frame to strike, so a press
//  or a contact is held at least this long before its release goes
let minimumHold = 0.06

final class Sender {
    let pending: Pending
    let open: () throws -> FDLink
    let report: (String) -> Void
    init(pending: Pending, open: @escaping () throws -> FDLink, report: @escaping (String) -> Void) {
        self.pending = pending
        self.open = open
        self.report = report
    }

    func start() { Thread { self.run() }.start() }

    private func run() {
        let link: FDLink
        do { link = try open() } catch let e as LinkError { report(e.message); return } catch { report("\(error)"); return }
        link.drain(0.3)   // whatever the board printed before
        report("Connected")
        let client = MouseInputClient(link: link)
        var sentButtons: UInt8 = 0
        var sentContact = false
        var pressedAt = Date.distantPast

        while true {
            let p = pending
            p.cond.lock()
            while !p.stopped && p.dx == 0 && p.dy == 0 && p.wheel == 0 && p.buttonStates.isEmpty && p.touches.isEmpty {
                p.cond.wait()
            }
            if p.stopped { p.cond.unlock(); link.close(); return }
            var flags: UInt8 = 0, buttons = sentButtons, x: UInt16 = 0, y: UInt16 = 0
            var releases = false
            if !p.touches.isEmpty {
                let t = p.touches.removeFirst()
                flags = flagAbsolute | (t.contact ? flagContact : 0)
                x = t.x
                y = t.y
                releases = sentContact && !t.contact
            } else {
                let sx = max(-32767, min(32767, p.dx)), sy = max(-32767, min(32767, p.dy))
                p.dx -= sx
                p.dy -= sy
                x = UInt16(bitPattern: Int16(sx))
                y = UInt16(bitPattern: Int16(sy))
                if !p.buttonStates.isEmpty {
                    buttons = p.buttonStates.removeFirst()
                    releases = sentButtons & ~buttons != 0
                }
            }
            let w = max(-127, min(127, p.wheel))
            p.wheel -= w
            p.cond.unlock()

            if releases {
                let held = Date().timeIntervalSince(pressedAt)
                if held < minimumHold { Thread.sleep(forTimeInterval: minimumHold - held) }
            }
            switch client.send(flags: flags, buttons: buttons, x: x, y: y, wheel: Int8(w)) {
            case .ok:
                report("OK")
            case .refused(let why):
                report(why)
                Thread.sleep(forTimeInterval: 0.25)   // the board said no: don't press it again at once
            case .noReply:
                report("No reply from the board")
                link.drain(1)   // and a late reply with it, so the next command's reply is its own
            case .unknownCommand:
                report("This firmware has no MouseInput command")
                link.close()
                return
            }
            if flags & flagAbsolute != 0 {
                let contact = flags & flagContact != 0
                if contact && !sentContact { pressedAt = Date() }
                sentContact = contact
            } else {
                if buttons & ~sentButtons != 0 { pressedAt = Date() }
                sentButtons = buttons
            }
        }
    }
}

// MARK: - The window

enum Mode { case mouse, touch }

// The C64's visible frame, borders included, and the screen inside it
let frameSize = NSSize(width: 384, height: 272)
let screenRect = NSRect(x: 32, y: 36, width: 320, height: 200)

final class CaptureView: NSView {
    var pending: Pending?
    var mode: Mode = .mouse { didSet { needsDisplay = true } }
    var status = "Connecting…" { didSet { needsDisplay = true } }
    var link = ""
    var divider = 4.0
    private var captured = false
    private var buttons: UInt8 = 0
    private var fracX = 0.0, fracY = 0.0, fracWheel = 0.0

    override var isFlipped: Bool { true }
    override var acceptsFirstResponder: Bool { true }
    override func acceptsFirstMouse(for event: NSEvent?) -> Bool { true }

    override func draw(_ dirtyRect: NSRect) {
        let border = NSColor(srgbRed: 0x7C / 255.0, green: 0x70 / 255.0, blue: 0xDA / 255.0, alpha: 1)
        let background = NSColor(srgbRed: 0x3E / 255.0, green: 0x31 / 255.0, blue: 0xA2 / 255.0, alpha: 1)
        border.setFill()
        bounds.fill()
        let sx = bounds.width / frameSize.width, sy = bounds.height / frameSize.height
        let inner = NSRect(x: screenRect.minX * sx, y: screenRect.minY * sy, width: screenRect.width * sx,
                           height: screenRect.height * sy)
        background.setFill()
        inner.fill()

        let style = NSMutableParagraphStyle()
        style.alignment = .center
        let attrs: [NSAttributedString.Key: Any] = [
            .font: NSFont.monospacedSystemFont(ofSize: max(11, 7 * sy), weight: .bold),
            .foregroundColor: border,
            .paragraphStyle: style,
        ]
        let help: String
        switch mode {
        case .mouse:
            help = captured ? "Mouse captured\nEsc lets it go" : "Mouse mode\nClick to capture the mouse"
        case .touch:
            help = "Touch mode\nHold the button to touch"
        }
        let text = "\(help)\n\nM mouse   T touch\n\n\(link)\n\(status)"
        let size = (text as NSString).boundingRect(with: inner.size, options: [.usesLineFragmentOrigin],
                                                   attributes: attrs).size
        let box = NSRect(x: inner.minX, y: inner.midY - size.height / 2, width: inner.width, height: size.height)
        (text as NSString).draw(with: box, options: [.usesLineFragmentOrigin], attributes: attrs)
    }

    // MARK: capture

    private func capture() {
        guard let window = window else { return }
        captured = true
        buttons = 0
        fracX = 0; fracY = 0; fracWheel = 0
        let r = window.convertToScreen(convert(bounds, to: nil))
        let screenHeight = NSScreen.screens.first?.frame.height ?? r.maxY
        _ = CGWarpMouseCursorPosition(CGPoint(x: r.midX, y: screenHeight - r.midY))   // Quartz counts from the top
        _ = CGAssociateMouseAndMouseCursorPosition(0)
        NSCursor.hide()
        needsDisplay = true
    }

    func release() {
        guard captured else { return }
        captured = false
        _ = CGAssociateMouseAndMouseCursorPosition(1)
        NSCursor.unhide()
        if buttons != 0 {
            buttons = 0
            pending?.buttons(0)
        }
        needsDisplay = true
    }

    // movement in points, as the C64 pointer would move across this window, in USB counts for the divider
    private func moved(_ event: NSEvent) {
        guard captured else { return }
        let steps = frameSize.width / max(bounds.width, 1)
        fracX += Double(event.deltaX) * steps * divider
        fracY += Double(event.deltaY) * steps * divider
        let cx = Int(fracX.rounded(.towardZero)), cy = Int(fracY.rounded(.towardZero))
        fracX -= Double(cx)
        fracY -= Double(cy)
        if cx != 0 || cy != 0 { pending?.move(cx, cy) }
    }

    private func button(_ bit: UInt8, _ down: Bool) {
        guard captured else { return }
        let new = down ? buttons | bit : buttons & ~bit
        if new != buttons {
            buttons = new
            pending?.buttons(new)
        }
    }

    private func touched(_ event: NSEvent, _ contact: Bool) {
        let p = convert(event.locationInWindow, from: nil)
        let fx = max(0, min(1, p.x / max(bounds.width, 1))), fy = max(0, min(1, p.y / max(bounds.height, 1)))
        pending?.touch(contact, UInt16((fx * 65535).rounded()), UInt16((fy * 65535).rounded()))
    }

    // MARK: events

    override func mouseDown(with event: NSEvent) {
        switch mode {
        case .mouse:
            if captured { button(0x01, true) } else { capture() }
        case .touch:
            touched(event, true)
        }
    }
    override func mouseUp(with event: NSEvent) {
        switch mode {
        case .mouse: button(0x01, false)
        case .touch: touched(event, false)
        }
    }
    override func mouseDragged(with event: NSEvent) {
        switch mode {
        case .mouse: moved(event)
        case .touch: touched(event, true)
        }
    }
    override func mouseMoved(with event: NSEvent) { if mode == .mouse { moved(event) } }
    override func rightMouseDown(with event: NSEvent) { button(0x02, true) }
    override func rightMouseUp(with event: NSEvent) { button(0x02, false) }
    override func rightMouseDragged(with event: NSEvent) { moved(event) }
    override func otherMouseDown(with event: NSEvent) { if event.buttonNumber == 2 { button(0x04, true) } }
    override func otherMouseUp(with event: NSEvent) { if event.buttonNumber == 2 { button(0x04, false) } }
    override func otherMouseDragged(with event: NSEvent) { moved(event) }

    override func scrollWheel(with event: NSEvent) {
        guard captured else { return }
        // away from the user positive, whatever the scrolling direction setting says
        var dy = Double(event.scrollingDeltaY)
        if event.isDirectionInvertedFromDevice { dy = -dy }
        fracWheel += event.hasPreciseScrollingDeltas ? dy / 10 : dy
        let notches = Int(fracWheel.rounded(.towardZero))
        fracWheel -= Double(notches)
        if notches != 0 { pending?.scroll(notches) }
    }

    override func keyDown(with event: NSEvent) {
        if event.keyCode == 53 { release(); return }   // Esc
        switch event.charactersIgnoringModifiers?.lowercased() ?? "" {
        case "m":
            mode = .mouse
        case "t":
            release()
            mode = .touch
        default:
            super.keyDown(with: event)
        }
    }
}

// MARK: - The app

struct Options {
    var port: String?
    var tcpHost: String?
    var tcpPort = "2112"
    var divider = 4.0
    var touch = false
}

func parseOptions() -> Options {
    var o = Options()
    var args = CommandLine.arguments.dropFirst().makeIterator()
    while let a = args.next() {
        switch a {
        case "--port": o.port = args.next()
        case "--tcp":
            let parts = (args.next() ?? "").split(separator: ":", maxSplits: 1).map(String.init)
            if let host = parts.first { o.tcpHost = host }
            if parts.count > 1 { o.tcpPort = parts[1] }
        case "--divider": o.divider = Double(args.next() ?? "") ?? 4
        case "--touch": o.touch = true
        default:
            FileHandle.standardError.write("usage: TRMouse [--port /dev/cu.usbmodemNNNN | --tcp HOST[:PORT]] [--divider N] [--touch]\n".data(using: .utf8)!)
            exit(2)
        }
    }
    return o
}

final class AppDelegate: NSObject, NSApplicationDelegate {
    let options: Options
    let pending = Pending()
    var window: NSWindow!
    var view: CaptureView!
    init(options: Options) { self.options = options }

    func applicationDidFinishLaunching(_ notification: Notification) {
        let menu = NSMenu()
        let appItem = NSMenuItem()
        menu.addItem(appItem)
        let appMenu = NSMenu()
        appMenu.addItem(withTitle: "Quit TRMouse", action: #selector(NSApplication.terminate(_:)), keyEquivalent: "q")
        appItem.submenu = appMenu
        NSApp.mainMenu = menu

        view = CaptureView(frame: NSRect(origin: .zero, size: NSSize(width: frameSize.width * 2, height: frameSize.height * 2)))
        view.pending = pending
        view.divider = options.divider
        view.mode = options.touch ? .touch : .mouse
        window = NSWindow(contentRect: view.frame, styleMask: [.titled, .closable, .miniaturizable, .resizable],
                          backing: .buffered, defer: false)
        window.title = "TRMouse"
        window.contentView = view
        window.contentAspectRatio = frameSize
        window.acceptsMouseMovedEvents = true
        window.center()
        window.makeKeyAndOrderFront(nil)
        window.makeFirstResponder(view)
        NSApp.activate(ignoringOtherApps: true)

        let o = options
        let open: () throws -> FDLink
        if let host = o.tcpHost {
            view.link = "TCP \(host):\(o.tcpPort)"
            open = { try openTCP(host, o.tcpPort) }
        } else if let path = o.port ?? firstTeensyPort() {
            view.link = path
            open = { try openSerial(path) }
        } else {
            view.status = "No TeensyROM USB port found"
            return
        }
        let sender = Sender(pending: pending, open: open) { [weak self] text in
            DispatchQueue.main.async { self?.view.status = text }
        }
        sender.start()
    }

    func applicationDidResignActive(_ notification: Notification) { view?.release() }
    func applicationShouldTerminateAfterLastWindowClosed(_ sender: NSApplication) -> Bool { true }
    func applicationWillTerminate(_ notification: Notification) {
        view?.release()
        pending.stop()
    }
}

signal(SIGPIPE, SIG_IGN)
let launchOptions = parseOptions()
let app = NSApplication.shared
app.setActivationPolicy(.regular)
let delegate = AppDelegate(options: launchOptions)
app.delegate = delegate
app.run()
