// swift-tools-version: 6.4
// Reads the same chat as version 2 did (JSON) and as the engine hands it over now (rows).
import PackageDescription

let package = Package(
    name: "RowsBench",
    platforms: [.macOS(.v27)],
    targets: [.target(name: "AzaStoreRows"), .executableTarget(name: "Bench", dependencies: ["AzaStoreRows"])]
)
