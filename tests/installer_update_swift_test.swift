// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-side real-source Swift unit tests for ESP-resident installer.img updates:
//   1. Manifest without installer section is a no-op
//   2. Matching installer-release.json version is skipped
//   3. Newer version atomically replaces installer.img and updates installer-release.json
//   4. SHA-256 mismatch keeps the old image and leaves no installer.img.new

import CryptoKit
import Foundation

private func expect(_ cond: @autoclosure () -> Bool, _ msg: String) {
    if !cond() {
        fputs("FAIL: \(msg)\n", stderr)
        exit(1)
    }
}

private func sha256Hex(_ data: Data) -> String {
    SHA256.hash(data: data).map { String(format: "%02x", $0) }.joined()
}

private func sandbox() throws -> (root: URL, esp: URL) {
    let root = FileManager.default.temporaryDirectory
        .appendingPathComponent("opd_installer_upd_\(UUID().uuidString)", isDirectory: true)
    let esp = root.appendingPathComponent("esp", isDirectory: true)
    try FileManager.default.createDirectory(at: esp, withIntermediateDirectories: true)
    return (root, esp)
}

private func baseManifest(installer: OPDOtaInstaller?) -> OPDOtaManifest {
    OPDOtaManifest(
        schemaVersion: 1,
        release: "v0.6.0",
        channel: "stable",
        gitSha: "abc",
        abiEpoch: 1,
        installer: installer
    )
}

private func testNoInstallerSectionDoesNothing() throws {
    let fm = FileManager.default
    let box = try sandbox()
    defer { try? fm.removeItem(at: box.root) }

    let dummy = box.root.appendingPathComponent("dummy.img")
    try Data("should-not-copy".utf8).write(to: dummy)

    let outcome = try OPDInstallerResident.apply(
        manifest: baseManifest(installer: nil),
        espRoot: box.esp,
        sourceImage: dummy
    )
    expect(outcome == .skippedNoSection, "no installer section must skip, got \(outcome)")
    expect(
        !fm.fileExists(atPath: OPDInstallerResident.imageURL(espRoot: box.esp).path),
        "no-op must not create installer.img"
    )
    expect(
        !fm.fileExists(atPath: OPDInstallerResident.releaseURL(espRoot: box.esp).path),
        "no-op must not create installer-release.json"
    )
    expect(
        !fm.fileExists(atPath: OPDInstallerResident.stagingURL(espRoot: box.esp).path),
        "no-op must not leave .new"
    )
}

private func testSameVersionIsSkipped() throws {
    let fm = FileManager.default
    let box = try sandbox()
    defer { try? fm.removeItem(at: box.root) }

    let dir = box.esp.appendingPathComponent("installer", isDirectory: true)
    try fm.createDirectory(at: dir, withIntermediateDirectories: true)
    try Data("OLD-IMAGE".utf8).write(to: OPDInstallerResident.imageURL(espRoot: box.esp))
    let rec = OPDOtaInstaller(
        version: "1.0.0",
        sha256: sha256Hex(Data("OLD-IMAGE".utf8)),
        sizeBytes: UInt64(Data("OLD-IMAGE".utf8).count),
        minProto: 1
    )
    let enc = JSONEncoder()
    enc.outputFormatting = [.sortedKeys]
    try enc.encode(rec).write(to: OPDInstallerResident.releaseURL(espRoot: box.esp))

    let newBytes = Data("NEW-IMAGE-SHOULD-NOT-APPLY".utf8)
    let src = box.root.appendingPathComponent("new.img")
    try newBytes.write(to: src)
    let spec = OPDOtaInstaller(
        version: "1.0.0",
        sha256: sha256Hex(newBytes),
        sizeBytes: UInt64(newBytes.count),
        minProto: 1
    )
    let outcome = try OPDInstallerResident.apply(
        manifest: baseManifest(installer: spec),
        espRoot: box.esp,
        sourceImage: src
    )
    expect(outcome == .skippedSameVersion("1.0.0"), "same version must skip, got \(outcome)")
    let keptSame = try Data(contentsOf: OPDInstallerResident.imageURL(espRoot: box.esp))
    expect(keptSame == Data("OLD-IMAGE".utf8), "skip must not replace installer.img")
    expect(
        !fm.fileExists(atPath: OPDInstallerResident.stagingURL(espRoot: box.esp).path),
        "skip must not leave .new"
    )
}

private func testNormalUpdateAtomicReplaceAndReleaseJSON() throws {
    let fm = FileManager.default
    let box = try sandbox()
    defer { try? fm.removeItem(at: box.root) }

    let payload = Data("installer-img-v2-payload".utf8)
    let spec = OPDOtaInstaller(
        version: "2.0.0",
        sha256: sha256Hex(payload),
        sizeBytes: UInt64(payload.count),
        minProto: 1
    )
    let src = box.root.appendingPathComponent("installer.img")
    try payload.write(to: src)

    let outcome = try OPDInstallerResident.apply(
        manifest: baseManifest(installer: spec),
        espRoot: box.esp,
        sourceImage: src
    )
    expect(outcome == .updated(from: nil, to: "2.0.0"), "fresh install should update from nil, got \(outcome)")

    let img = try Data(contentsOf: OPDInstallerResident.imageURL(espRoot: box.esp))
    expect(img == payload, "installed installer.img bytes")
    expect(
        !fm.fileExists(atPath: OPDInstallerResident.stagingURL(espRoot: box.esp).path),
        "successful update must not leave .new"
    )

    let rec = try JSONDecoder().decode(
        OPDOtaInstaller.self,
        from: Data(contentsOf: OPDInstallerResident.releaseURL(espRoot: box.esp))
    )
    expect(rec.version == "2.0.0", "release.json version")
    expect(rec.sha256.lowercased() == spec.sha256.lowercased(), "release.json sha256")
    expect(rec.sizeBytes == spec.sizeBytes, "release.json size_bytes")
    expect(rec.minProto == 1, "release.json min_proto")
    expect(OPDInstallerResident.installedVersion(at: box.esp) == "2.0.0", "installedVersion helper")
}

private func testHashMismatchKeepsOldAndRemovesNew() throws {
    let fm = FileManager.default
    let box = try sandbox()
    defer { try? fm.removeItem(at: box.root) }

    let dir = box.esp.appendingPathComponent("installer", isDirectory: true)
    try fm.createDirectory(at: dir, withIntermediateDirectories: true)
    let old = Data("KEEP-ME".utf8)
    try old.write(to: OPDInstallerResident.imageURL(espRoot: box.esp))
    let oldRec = OPDOtaInstaller(
        version: "1.0.0",
        sha256: sha256Hex(old),
        sizeBytes: UInt64(old.count),
        minProto: 1
    )
    try JSONEncoder().encode(oldRec).write(to: OPDInstallerResident.releaseURL(espRoot: box.esp))

    let bad = Data("TAMPERED".utf8)
    let src = box.root.appendingPathComponent("bad.img")
    try bad.write(to: src)
    let spec = OPDOtaInstaller(
        version: "2.0.0",
        sha256: String(repeating: "a", count: 64),
        sizeBytes: UInt64(bad.count),
        minProto: 1
    )

    var threw = false
    do {
        _ = try OPDInstallerResident.apply(
            manifest: baseManifest(installer: spec),
            espRoot: box.esp,
            sourceImage: src
        )
    } catch let err as OPDInstallerResidentError {
        threw = true
        if case .hashMismatch = err {
            // expected
        } else {
            expect(false, "expected hashMismatch, got \(err)")
        }
    } catch {
        expect(false, "unexpected error \(error)")
    }
    expect(threw, "mismatch must throw")
    let keptMismatch = try Data(contentsOf: OPDInstallerResident.imageURL(espRoot: box.esp))
    expect(keptMismatch == old, "old installer.img must be preserved")
    expect(
        !fm.fileExists(atPath: OPDInstallerResident.stagingURL(espRoot: box.esp).path),
        "failed update must not leave installer.img.new"
    )
    let still = try JSONDecoder().decode(
        OPDOtaInstaller.self,
        from: Data(contentsOf: OPDInstallerResident.releaseURL(espRoot: box.esp))
    )
    expect(still.version == "1.0.0", "release.json must stay at old version")
}

@main
struct InstallerUpdateSwiftTestMain {
    static func main() {
        do {
            try testNoInstallerSectionDoesNothing()
            try testSameVersionIsSkipped()
            try testNormalUpdateAtomicReplaceAndReleaseJSON()
            try testHashMismatchKeepsOldAndRemovesNew()
        } catch {
            fputs("FAIL: unexpected throw \(error)\n", stderr)
            exit(1)
        }
        print("PASS: installer_update_swift_test (4/4 suites: no-section no-op, same-version skip, atomic replace + release.json, hash-mismatch keeps old / no .new 100% GREEN)")
    }
}
