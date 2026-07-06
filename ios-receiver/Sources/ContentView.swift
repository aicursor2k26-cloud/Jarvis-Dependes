import SwiftUI

struct ContentView: View {
    @StateObject private var receiver = FrameReceiver()
    @State private var running = false

    var body: some View {
        VStack(spacing: 16) {
            ZStack(alignment: .topLeading) {
                Group {
                    if let cgImage = receiver.image {
                        Image(decorative: cgImage, scale: 1.0)
                            .resizable()
                            .interpolation(.none)
                    } else {
                        Color.black
                            .overlay(
                                Text(running ? "Ожидание ПК..." : "Нажми Старт")
                                    .foregroundColor(.gray)
                            )
                    }
                }
                .frame(width: 256, height: 256)
                .clipped()

                if running {
                    Text(String(format: "FPS: %.1f | Latency: %.1f ms", receiver.fps, receiver.latencyMs))
                        .font(.system(size: 12, design: .monospaced))
                        .foregroundColor(.green)
                        .padding(4)
                        .background(Color.black.opacity(0.6))
                }
            }
            .border(Color.gray)

            Text(receiver.isConnected ? "Подключено" : "Нет подключения")
                .foregroundColor(receiver.isConnected ? .green : .red)

            Button(running ? "Стоп" : "Старт") {
                running.toggle()
                if running {
                    receiver.start()
                } else {
                    receiver.stop()
                }
            }
            .buttonStyle(.borderedProminent)
        }
        .padding()
    }
}
