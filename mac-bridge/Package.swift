// swift-tools-version:5.10
// CalcChat Bridge for Mac: talks protocol v1 to the CalcChat ESP32, either
// through the TI-84 Plus CE's USB port (Settings > USB bridge on the
// calculator) or straight to the ESP32's own USB-C port.
import PackageDescription

let package = Package(
    name: "CalcChatBridge",
    platforms: [.macOS(.v14)],
    products: [
        .executable(name: "CalcChatBridge", targets: ["CalcChatBridge"]),
    ],
    targets: [
        // Frames, payload codec, serial port and the request engine.
        .target(name: "CalcChatProtocol"),
        .executableTarget(name: "CalcChatBridge", dependencies: ["CalcChatProtocol"]),
        .testTarget(name: "CalcChatProtocolTests", dependencies: ["CalcChatProtocol"]),
    ]
)
