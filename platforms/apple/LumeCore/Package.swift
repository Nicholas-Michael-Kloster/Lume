// swift-tools-version: 6.0
import PackageDescription

let package = Package(
    name: "LumeCore",
    platforms: [
        .iOS(.v17),
        .macOS(.v14)
    ],
    products: [
        .library(name: "LumeCore", targets: ["LumeCore"])
    ],
    targets: [
        .target(name: "LumeCore"),
        .testTarget(name: "LumeCoreTests", dependencies: ["LumeCore"])
    ]
)
