import Foundation
import CoreGraphics
import Network

// Формат кадра от Windows (little-endian):
//   [4 байта]  magic = 0x4A415246 ('J','A','R','F')
//   [8 байт]   timestampUs - метка времени захвата на ПК, микросекунды с 1970-01-01 (UTC)
//   [4 байта]  width
//   [4 байта]  height
//   [4 байта]  byteLength - длина пиксельных данных, идущих сразу после заголовка
//   [byteLength байт] сырые пиксели BGRA (по 4 байта на пиксель)
final class FrameReceiver: ObservableObject {
    static let magic: UInt32 = 0x4A415246
    static let port: UInt16 = 5555
    private static let headerSize = 24

    @Published var image: CGImage?
    @Published var fps: Double = 0
    @Published var latencyMs: Double = 0
    @Published var isConnected = false

    private var listener: NWListener?
    private var connection: NWConnection?

    private var buffer = Data()
    private var pendingHeader: FrameHeader?

    private var frameCount = 0
    private var fpsWindowStart = Date()

    // offset такой, что: время_на_айфоне ≈ timestampUs_от_pc + clockOffsetUs
    private var clockOffsetUs: Int64 = 0
    private var offsetMeasured = false

    private struct FrameHeader {
        let timestampUs: UInt64
        let width: Int
        let height: Int
        let byteLength: Int
    }

    func start() {
        stop()
        guard let port = NWEndpoint.Port(rawValue: Self.port) else { return }
        let params = NWParameters.tcp
        guard let listener = try? NWListener(using: params, on: port) else { return }
        listener.newConnectionHandler = { [weak self] conn in
            self?.accept(conn)
        }
        listener.start(queue: .main)
        self.listener = listener
    }

    func stop() {
        connection?.cancel()
        connection = nil
        listener?.cancel()
        listener = nil
        buffer.removeAll()
        pendingHeader = nil
        offsetMeasured = false
        isConnected = false
        frameCount = 0
        fpsWindowStart = Date()
    }

    private func accept(_ conn: NWConnection) {
        connection?.cancel()
        connection = conn
        buffer.removeAll()
        pendingHeader = nil
        offsetMeasured = false

        conn.stateUpdateHandler = { [weak self] state in
            guard let self = self else { return }
            switch state {
            case .ready:
                self.isConnected = true
            case .failed, .cancelled:
                self.isConnected = false
            default:
                break
            }
        }
        conn.start(queue: .main)
        receiveLoop(conn)
    }

    private func receiveLoop(_ conn: NWConnection) {
        conn.receive(minimumIncompleteLength: 1, maximumLength: 1 << 20) { [weak self] data, _, isComplete, error in
            guard let self = self, self.connection === conn else { return }
            if let data = data, !data.isEmpty {
                self.buffer.append(data)
                self.processBuffer()
            }
            if error == nil && !isComplete {
                self.receiveLoop(conn)
            } else {
                self.isConnected = false
            }
        }
    }

    private func processBuffer() {
        while true {
            if pendingHeader == nil {
                guard buffer.count >= Self.headerSize else { return }
                guard let header = Self.parseHeader(buffer.prefix(Self.headerSize)) else {
                    // рассинхрон потока - сдвигаемся на 1 байт и ищем magic заново
                    buffer.removeFirst()
                    continue
                }
                buffer.removeFirst(Self.headerSize)
                pendingHeader = header
            }
            guard let header = pendingHeader else { return }
            guard buffer.count >= header.byteLength else { return }
            let pixels = buffer.prefix(header.byteLength)
            buffer.removeFirst(header.byteLength)
            pendingHeader = nil
            handleFrame(header: header, pixels: Data(pixels))
        }
    }

    private static func parseHeader(_ data: Subsequence) -> FrameHeader? {
        let bytes = [UInt8](data)
        let magic = readU32(bytes, 0)
        guard magic == Self.magic else { return nil }
        let timestampUs = readU64(bytes, 4)
        let width = Int(readU32(bytes, 12))
        let height = Int(readU32(bytes, 16))
        let byteLength = Int(readU32(bytes, 20))
        return FrameHeader(timestampUs: timestampUs, width: width, height: height, byteLength: byteLength)
    }

    private typealias Subsequence = Data.SubSequence

    private static func readU32(_ b: [UInt8], _ o: Int) -> UInt32 {
        var v: UInt32 = 0
        for i in 0..<4 { v |= UInt32(b[o + i]) << (8 * i) }
        return v
    }

    private static func readU64(_ b: [UInt8], _ o: Int) -> UInt64 {
        var v: UInt64 = 0
        for i in 0..<8 { v |= UInt64(b[o + i]) << (8 * i) }
        return v
    }

    private func handleFrame(header: FrameHeader, pixels: Data) {
        let nowUs = UInt64(Date().timeIntervalSince1970 * 1_000_000)

        if !offsetMeasured {
            // Простая одноразовая калибровка часов по первому кадру: считаем,
            // что задержка передачи первого кадра минимальна. Для более точного
            // измерения позже можно заменить на handshake с обменом временем туда-обратно.
            clockOffsetUs = Int64(nowUs) - Int64(header.timestampUs)
            offsetMeasured = true
        }

        let correctedCaptureUs = Int64(header.timestampUs) + clockOffsetUs
        let latency = Double(Int64(nowUs) - correctedCaptureUs) / 1000.0

        guard let cgImage = Self.makeImage(pixels: pixels, width: header.width, height: header.height) else { return }

        frameCount += 1
        let elapsed = Date().timeIntervalSince(fpsWindowStart)
        var newFps: Double?
        if elapsed >= 1.0 {
            newFps = Double(frameCount) / elapsed
            frameCount = 0
            fpsWindowStart = Date()
        }

        image = cgImage
        latencyMs = latency
        if let newFps = newFps { fps = newFps }
    }

    private static func makeImage(pixels: Data, width: Int, height: Int) -> CGImage? {
        guard width > 0, height > 0, pixels.count == width * height * 4 else { return nil }
        let colorSpace = CGColorSpaceCreateDeviceRGB()
        // BGRA в памяти = little-endian 32-bit слово с alpha, пропущенным первым в "большом" порядке.
        let bitmapInfo = CGBitmapInfo(rawValue: CGImageAlphaInfo.noneSkipFirst.rawValue | CGBitmapInfo.byteOrder32Little.rawValue)
        guard let provider = CGDataProvider(data: pixels as CFData) else { return nil }
        return CGImage(width: width, height: height,
                        bitsPerComponent: 8, bitsPerPixel: 32, bytesPerRow: width * 4,
                        space: colorSpace, bitmapInfo: bitmapInfo, provider: provider,
                        decode: nil, shouldInterpolate: false, intent: .defaultIntent)
    }
}
