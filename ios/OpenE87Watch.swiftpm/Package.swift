// swift-tools-version: 5.9
// Swift Playgrounds / Xcode app package. Core/ has no UI or Bluetooth code and is also
// compiled and tested on macOS by ../tests/run.sh.
import PackageDescription
import AppleProductTypes

let package = Package(
    name: "OpenE87Watch",
    platforms: [.iOS(.v17)],
    products: [
        .iOSApplication(
            name: "OpenE87",
            targets: ["App"],
            bundleIdentifier: "local.opene87.watch",
            teamIdentifier: "",
            displayVersion: "0.3",
            bundleVersion: "3",
            appIcon: .placeholder(icon: .clock),
            accentColor: .presetColor(.orange),
            supportedDeviceFamilies: [.phone],
            supportedInterfaceOrientations: [.portrait],
            additionalInfoPlistContentFilePath: "Info.plist"
        )
    ],
    targets: [
        .executableTarget(name: "App", path: ".", exclude: ["Info.plist"])
    ]
)
