// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-side real-source Swift unit tests for OPDOnboardingFirmwareImport.swift:
//   1. Normal import copies files, tightens dest permissions, writes ESP .imported marker
//   2. Existing .imported marker is a silent skip (dest left untouched)
//   3. SHA-256 mismatch does not write the marker and a later retry succeeds
//   4. Missing source directory is a silent skip

import Foundation

private var failures = 0

private func check(_ cond: Bool, _ msg: String, file: StaticString = #file, line: UInt = #line) {
    if !cond {
        fputs("FAIL [\(file):\(line)]: \(msg)\n", stderr)
        failures += 1
    }
}

@main
struct OnboardingFirmwareImportSwiftTest {
    static func main() {
        testNormalImportWritesMarker()
        testExistingMarkerIsSkipped()
        testHashMismatchKeepsMarkerOffAndRetries()
        testMissingDirectoryIsSilentSkip()

        if failures > 0 {
            fputs("FAILED: onboarding_fw_import_swift_test (\(failures) failures)\n", stderr)
            exit(1)
        }
        print("PASS: onboarding_fw_import_swift_test (4/4 suites: import+marker + skip-marked + hash-mismatch-retry + missing-dir 100% GREEN)")
    }

    private static func makeSandbox() throws -> (root: URL, espFw: URL, dest: URL) {
        let root = FileManager.default.temporaryDirectory
            .appendingPathComponent("opd_fw_import_\(UUID().uuidString)", isDirectory: true)
        let espFw = root
            .appendingPathComponent("esp", isDirectory: true)
            .appendingPathComponent("installer", isDirectory: true)
            .appendingPathComponent("firmware", isDirectory: true)
        let dest = root.appendingPathComponent("Library/Firmware", isDirectory: true)
        try FileManager.default.createDirectory(at: espFw, withIntermediateDirectories: true)
        return (root, espFw, dest)
    }

    private static func writeFirmware(_ dir: URL, name: String, contents: Data) throws {
        try contents.write(to: dir.appendingPathComponent(name), options: .atomic)
    }

    private static func posixMode(_ path: String) throws -> UInt16 {
        let attrs = try FileManager.default.attributesOfItem(atPath: path)
        let perms = attrs[.posixPermissions] as? NSNumber
        return perms?.uint16Value ?? 0
    }

    private static func testNormalImportWritesMarker() {
        let fm = FileManager.default
        guard let box = try? makeSandbox() else {
            check(false, "sandbox create failed")
            return
        }
        defer { try? fm.removeItem(at: box.root) }

        let blobs: [(String, Data)] = [
            ("vpu40_1v.mbn", Data("vpu-firmware-bytes".utf8)),
            ("sensors_registry.bin", Data("imu-registry".utf8)),
            ("gen80900_gmu.bin", Data("gmu".utf8)),
            ("gen80900_sqe.fw", Data("sqe".utf8)),
            ("gen80900_zap.mbn", Data("zap".utf8)),
            ("bdwlan.elf", Data("bdf".utf8)),
            ("regdb.bin", Data("regdb".utf8)),
        ]
        for (name, data) in blobs {
            do { try writeFirmware(box.espFw, name: name, contents: data) } catch {
                check(false, "write source \(name): \(error)")
                return
            }
        }

        let now = Date(timeIntervalSince1970: 1_800_000_000)
        let status = OPDOnboardingFirmwareImport.run(
            sourceDirectory: box.espFw,
            destinationDirectory: box.dest,
            now: now
        )
        switch status {
        case .imported(let files):
            check(files.count == 7, "expected 7 imported files, got \(files)")
            check(files == blobs.map(\.0).sorted { $0.localizedStandardCompare($1) == .orderedAscending },
                  "imported names should be sorted: \(files)")
        default:
            check(false, "expected .imported, got \(status)")
        }

        for (name, data) in blobs {
            let destFile = box.dest.appendingPathComponent(name)
            check(fm.fileExists(atPath: destFile.path), "missing dest \(name)")
            check((try? Data(contentsOf: destFile)) == data, "dest bytes mismatch for \(name)")
            if let mode = try? posixMode(destFile.path) {
                check(mode & 0o777 == 0o600, "\(name) mode \(String(mode, radix: 8)) want 600")
            }
        }
        if let dirMode = try? posixMode(box.dest.path) {
            check(dirMode & 0o777 == 0o700, "dest dir mode \(String(dirMode, radix: 8)) want 700")
        }

        let marker = box.espFw.appendingPathComponent(".imported")
        check(fm.fileExists(atPath: marker.path), ".imported marker must be written")
        let markerText = (try? String(contentsOf: marker, encoding: .utf8)) ?? ""
        check(markerText.hasPrefix("2027-01-15T08:00:00Z") || markerText.contains("2027-01-15T08:00:00Z"),
              "marker should start with ISO8601 timestamp, got \(markerText)")
        for (name, _) in blobs {
            check(markerText.contains(name), "marker missing \(name)")
        }

        check(OPDOnboardingBackgroundTasks.registeredIDs == ["firmware-import"],
              "Core registry must list firmware-import")
        check(OPDOnboardingBackgroundTasks.runners[OPDOnboardingBackgroundTasks.firmwareImportStepID] != nil,
              "install() should register the firmware-import runner")
    }

    private static func testExistingMarkerIsSkipped() {
        let fm = FileManager.default
        guard let box = try? makeSandbox() else {
            check(false, "sandbox create failed")
            return
        }
        defer { try? fm.removeItem(at: box.root) }

        do {
            try writeFirmware(box.espFw, name: "vpu40_1v.mbn", contents: Data("new".utf8))
            try "already\n".write(to: box.espFw.appendingPathComponent(".imported"), atomically: true, encoding: .utf8)
            try fm.createDirectory(at: box.dest, withIntermediateDirectories: true)
            try Data("old".utf8).write(to: box.dest.appendingPathComponent("vpu40_1v.mbn"))
        } catch {
            check(false, "setup skip-marked: \(error)")
            return
        }

        let status = OPDOnboardingFirmwareImport.run(
            sourceDirectory: box.espFw,
            destinationDirectory: box.dest
        )
        check(status == .skippedAlreadyImported, "expected skip on existing marker, got \(status)")
        let destBytes = try? Data(contentsOf: box.dest.appendingPathComponent("vpu40_1v.mbn"))
        check(destBytes == Data("old".utf8), "skip must not overwrite dest")
    }

    private static func testHashMismatchKeepsMarkerOffAndRetries() {
        let fm = FileManager.default
        guard let box = try? makeSandbox() else {
            check(false, "sandbox create failed")
            return
        }
        defer { try? fm.removeItem(at: box.root) }

        do {
            try writeFirmware(box.espFw, name: "vpu40_1v.mbn", contents: Data("good-bytes".utf8))
            try writeFirmware(box.espFw, name: "regdb.bin", contents: Data("regdb".utf8))
        } catch {
            check(false, "setup mismatch: \(error)")
            return
        }

        let realSha = { (url: URL) throws -> String in
            try OPDOnboardingFirmwareImport.sha256HexOfFile(url)
        }
        let lyingSha: (URL) throws -> String = { url in
            if url.pathExtension == "opd-partial" && url.lastPathComponent.hasPrefix("vpu40_1v.mbn") {
                return String(repeating: "0", count: 64)
            }
            return try realSha(url)
        }

        let failed = OPDOnboardingFirmwareImport.run(
            sourceDirectory: box.espFw,
            destinationDirectory: box.dest,
            sha256Hex: lyingSha
        )
        switch failed {
        case .failed(let message):
            check(message.contains("vpu40_1v.mbn"), "error should name the file, got \(message)")
            check(message.contains("SHA-256") || message.contains("校验") || message.contains("不符"),
                  "error should mention hash mismatch, got \(message)")
        default:
            check(false, "expected .failed, got \(failed)")
        }
        check(!fm.fileExists(atPath: box.espFw.appendingPathComponent(".imported").path),
              "hash mismatch must not write .imported")
        check(fm.fileExists(atPath: box.espFw.appendingPathComponent("vpu40_1v.mbn").path),
              "source file must be preserved")

        let retried = OPDOnboardingFirmwareImport.run(
            sourceDirectory: box.espFw,
            destinationDirectory: box.dest
        )
        switch retried {
        case .imported(let files):
            check(files.contains("vpu40_1v.mbn") && files.contains("regdb.bin"),
                  "retry should import remaining files, got \(files)")
        default:
            check(false, "retry expected .imported, got \(retried)")
        }
        check(fm.fileExists(atPath: box.espFw.appendingPathComponent(".imported").path),
              "retry success must write .imported")
        check((try? Data(contentsOf: box.dest.appendingPathComponent("vpu40_1v.mbn"))) == Data("good-bytes".utf8),
              "retry dest bytes")
    }

    private static func testMissingDirectoryIsSilentSkip() {
        let fm = FileManager.default
        guard let box = try? makeSandbox() else {
            check(false, "sandbox create failed")
            return
        }
        defer { try? fm.removeItem(at: box.root) }

        let missing = box.root.appendingPathComponent("esp/installer/firmware-absent", isDirectory: true)
        let status = OPDOnboardingFirmwareImport.run(
            sourceDirectory: missing,
            destinationDirectory: box.dest
        )
        check(status == .skippedMissingSource, "missing dir should skip, got \(status)")
        check(!fm.fileExists(atPath: box.dest.path), "skip must not create dest")

        let envSkip = OPDOnboardingFirmwareImport.findESPMount(
            environment: [:],
            fileManager: fm
        )
        // Host sandbox has no UNIXNU_ESP; finder must not crash.
        _ = envSkip

        let mockRoot = box.root.appendingPathComponent("esp", isDirectory: true)
        let found = OPDOnboardingFirmwareImport.findESPMount(
            environment: [OPDOnboardingFirmwareImport.mockEspDirEnv: mockRoot.path],
            fileManager: fm
        )
        check(found?.standardizedFileURL.path == mockRoot.standardizedFileURL.path,
              "OPD_OTA_MOCK_ESP_DIR should win, got \(String(describing: found))")
    }
}
