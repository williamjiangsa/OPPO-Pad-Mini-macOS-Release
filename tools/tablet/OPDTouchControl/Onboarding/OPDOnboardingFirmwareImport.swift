// SPDX-License-Identifier: BSD-2-Clause-Patent
// First-run ESP firmware import for OPDTouchControl.
// The tablet installer stages vendor firmware on p17 unixnu_esp at installer/firmware/
// before the Data volume exists. On first Aqua launch this copies those files into
// /Users/macos/Library/Firmware/, SHA-256 verifies each copy, then writes a .imported
// marker on ESP so later launches are a no-op.
//
// ESP lookup mirrors OPDUpdater's mock + /Volumes/UNIXNU_ESP pattern without linking
// OPDUpdater (host builds must never open a block device from this path).

import CommonCrypto
import Foundation

public enum OPDFirmwareImportStatus: Equatable, Sendable {
    case skippedMissingSource
    case skippedAlreadyImported
    case imported(files: [String])
    case failed(message: String)

    public var isSuccess: Bool {
        switch self {
        case .skippedMissingSource, .skippedAlreadyImported, .imported: return true
        case .failed: return false
        }
    }
}

public enum OPDOnboardingFirmwareImport {
    public static let markerFileName = ".imported"
    public static let relativeSourcePath = "installer/firmware"
    public static let defaultDestinationPath = "/Users/macos/Library/Firmware"
    public static let mockEspDirEnv = "OPD_OTA_MOCK_ESP_DIR"
    public static let unixnuEspVolumePath = "/Volumes/UNIXNU_ESP"

    public static let destinationDirPermissions: Int16 = 0o700
    public static let destinationFilePermissions: Int16 = 0o600

    /// Registers this step on `OPDOnboardingBackgroundTasks` (idempotent).
    public static func install() {
        OPDOnboardingBackgroundTasks.register(id: OPDOnboardingBackgroundTasks.firmwareImportStepID) {
            _ = run()
        }
    }

    /// Production entry: locate ESP, then import. Missing ESP/dir is a silent skip.
    @discardableResult
    public static func run(
        environment: [String: String] = ProcessInfo.processInfo.environment,
        fileManager: FileManager = .default
    ) -> OPDFirmwareImportStatus {
        install()
        guard let esp = findESPMount(environment: environment, fileManager: fileManager) else {
            return .skippedMissingSource
        }
        let source = esp.appendingPathComponent(relativeSourcePath, isDirectory: true)
        let dest = URL(fileURLWithPath: defaultDestinationPath, isDirectory: true)
        return run(sourceDirectory: source, destinationDirectory: dest, fileManager: fileManager)
    }

    /// Testable core: copy regular files from `sourceDirectory` to `destinationDirectory`.
    @discardableResult
    public static func run(
        sourceDirectory: URL,
        destinationDirectory: URL,
        now: Date = Date(),
        fileManager: FileManager = .default,
        sha256Hex: (URL) throws -> String = { try sha256HexOfFile($0) }
    ) -> OPDFirmwareImportStatus {
        install()
        let fm = fileManager
        var isDir: ObjCBool = false
        guard fm.fileExists(atPath: sourceDirectory.path, isDirectory: &isDir), isDir.boolValue else {
            return .skippedMissingSource
        }

        let markerURL = sourceDirectory.appendingPathComponent(markerFileName, isDirectory: false)
        if fm.fileExists(atPath: markerURL.path) {
            return .skippedAlreadyImported
        }

        let files: [URL]
        do {
            files = try listFirmwareFiles(in: sourceDirectory, fileManager: fm)
        } catch {
            return fail("无法读取 ESP 固件目录 \(sourceDirectory.path): \(error.localizedDescription)")
        }

        do {
            try ensureDestinationDirectory(destinationDirectory, fileManager: fm)
        } catch {
            return fail("无法创建目标目录 \(destinationDirectory.path): \(error.localizedDescription)")
        }

        var imported: [String] = []
        for src in files {
            let name = src.lastPathComponent
            let dest = destinationDirectory.appendingPathComponent(name, isDirectory: false)
            do {
                try copyAndVerify(from: src, to: dest, fileManager: fm, sha256Hex: sha256Hex)
                imported.append(name)
            } catch {
                return fail(
                    "固件 \(name) 导入失败：\(error.localizedDescription)。ESP 源文件已保留，下次启动将重试。"
                )
            }
        }

        let stamp = iso8601(now)
        let body = ([stamp] + imported).joined(separator: "\n") + "\n"
        do {
            try body.data(using: .utf8)?.write(to: markerURL, options: .atomic)
        } catch {
            return fail("固件已复制但无法写入 ESP 标记 \(markerURL.path): \(error.localizedDescription)。下次启动将重试。")
        }
        return .imported(files: imported)
    }

    /// Same order as OPDUpdater: `OPD_OTA_MOCK_ESP_DIR`, then `/Volumes/UNIXNU_ESP`, then mounted volumes.
    public static func findESPMount(
        environment: [String: String] = ProcessInfo.processInfo.environment,
        fileManager: FileManager = .default
    ) -> URL? {
        if let mock = environment[mockEspDirEnv]?.trimmingCharacters(in: .whitespacesAndNewlines),
           !mock.isEmpty {
            return URL(fileURLWithPath: mock, isDirectory: true)
        }

        let unixnu = URL(fileURLWithPath: unixnuEspVolumePath, isDirectory: true)
        var isDir: ObjCBool = false
        if fileManager.fileExists(atPath: unixnu.path, isDirectory: &isDir), isDir.boolValue {
            return unixnu
        }

        let volumes = fileManager.mountedVolumeURLs(
            includingResourceValuesForKeys: [.volumeNameKey],
            options: [.skipHiddenVolumes]
        ) ?? []
        for vol in volumes {
            let name = vol.lastPathComponent.uppercased()
            if name == "UNIXNU_ESP" { return vol }
            let staged = vol.appendingPathComponent(relativeSourcePath, isDirectory: true)
            if fileManager.fileExists(atPath: staged.path) {
                return vol
            }
        }
        return nil
    }

    public static func sha256HexOfFile(_ url: URL) throws -> String {
        let fh = try FileHandle(forReadingFrom: url)
        defer { try? fh.close() }
        var ctx = CC_SHA256_CTX()
        CC_SHA256_Init(&ctx)
        while true {
            let chunk = try fh.read(upToCount: 1 << 20) ?? Data()
            if chunk.isEmpty { break }
            chunk.withUnsafeBytes { raw in
                _ = CC_SHA256_Update(&ctx, raw.baseAddress, CC_LONG(raw.count))
            }
        }
        var digest = [UInt8](repeating: 0, count: Int(CC_SHA256_DIGEST_LENGTH))
        CC_SHA256_Final(&digest, &ctx)
        return digest.map { String(format: "%02x", $0) }.joined()
    }

    private static func listFirmwareFiles(in dir: URL, fileManager fm: FileManager) throws -> [URL] {
        let items = try fm.contentsOfDirectory(
            at: dir,
            includingPropertiesForKeys: [.isRegularFileKey, .isDirectoryKey],
            options: [.skipsHiddenFiles]
        )
        var files: [URL] = []
        for url in items {
            let name = url.lastPathComponent
            if name == markerFileName || name.hasPrefix("._") || name == ".DS_Store" { continue }
            let vals = try url.resourceValues(forKeys: [.isRegularFileKey, .isDirectoryKey])
            if vals.isDirectory == true { continue }
            if vals.isRegularFile != true { continue }
            files.append(url)
        }
        files.sort { $0.lastPathComponent.localizedStandardCompare($1.lastPathComponent) == .orderedAscending }
        return files
    }

    private static func ensureDestinationDirectory(_ dest: URL, fileManager fm: FileManager) throws {
        try fm.createDirectory(at: dest, withIntermediateDirectories: true)
        try fm.setAttributes(
            [.posixPermissions: NSNumber(value: destinationDirPermissions)],
            ofItemAtPath: dest.path
        )
    }

    private static func copyAndVerify(
        from src: URL,
        to dest: URL,
        fileManager fm: FileManager,
        sha256Hex: (URL) throws -> String
    ) throws {
        let tmp = dest.appendingPathExtension("opd-partial")
        if fm.fileExists(atPath: tmp.path) {
            try fm.removeItem(at: tmp)
        }
        try fm.copyItem(at: src, to: tmp)
        try fm.setAttributes(
            [.posixPermissions: NSNumber(value: destinationFilePermissions)],
            ofItemAtPath: tmp.path
        )
        let srcHash = try sha256Hex(src)
        let dstHash = try sha256Hex(tmp)
        if srcHash != dstHash {
            try? fm.removeItem(at: tmp)
            throw NSError(
                domain: "OPDOnboardingFirmwareImport",
                code: 1,
                userInfo: [
                    NSLocalizedDescriptionKey:
                        "SHA-256 不符（源 \(srcHash) ≠ 目标 \(dstHash)）"
                ]
            )
        }
        if fm.fileExists(atPath: dest.path) {
            try fm.removeItem(at: dest)
        }
        try fm.moveItem(at: tmp, to: dest)
        try fm.setAttributes(
            [.posixPermissions: NSNumber(value: destinationFilePermissions)],
            ofItemAtPath: dest.path
        )
    }

    private static func iso8601(_ date: Date) -> String {
        let fmt = ISO8601DateFormatter()
        fmt.formatOptions = [.withInternetDateTime]
        fmt.timeZone = TimeZone(secondsFromGMT: 0)
        return fmt.string(from: date)
    }

    private static func fail(_ message: String) -> OPDFirmwareImportStatus {
        fputs("[opd-fw-import] \(message)\n", stderr)
        return .failed(message: message)
    }
}
