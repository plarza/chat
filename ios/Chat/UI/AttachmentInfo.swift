import SwiftUI
import MapKit

/// A photo or file in the message being written, opened: what it is, what it says about itself
/// (its EXIF: camera, when, where), and how it goes: made small, or as the original, with or
/// without its metadata. As the web app's AttachmentInfo.svelte.
struct AttachmentInfo: View {
    @Binding var attachment: Attachment
    @Environment(\.theme) private var theme
    @Environment(\.openURL) private var openURL
    @State private var strippable = false

    private var original: Attachment.Original? { attachment.original }
    private var compressed: Bool { original != nil && original?.data != attachment.data }
    /// Whether the metadata stays behind: a smaller copy never has it; the original, if asked.
    private var stripping: Bool { (compressed && !attachment.sendOriginal) || attachment.strip }
    @State private var showAll = false
    /// Where the photo was taken, by name: the town and its region, from Maps.
    @State private var placeName: String?

    var body: some View {
        NavigationStack {
            SettingsPage(title: original?.filename ?? attachment.filename) {
                if let preview = attachment.preview {
                    Section {
                        // The photo in its own shape, as wide as the groups below it when it can be.
                        Image(uiImage: preview).resizable().scaledToFit()
                            .clipShape(.rect(cornerRadius: 22, style: .continuous))
                            .frame(maxWidth: .infinity, maxHeight: 320)
                            .accessibilityLabel("Photo")
                    }
                    .listRowInsets(EdgeInsets())
                    .listRowBackground(Color.clear)
                }

                if original != nil, compressed || strippable {
                    SettingsGroup {
                        if compressed {
                            ToggleRow(title: "Original file", isOn: $attachment.sendOriginal)
                        }
                        // A photo made small goes without its metadata already: only the original can keep it.
                        ToggleRow(title: "Remove metadata",
                                  isOn: Binding(get: { (compressed && !attachment.sendOriginal) || attachment.strip }, set: { attachment.strip = $0 }),
                                  disabled: !strippable || (compressed && !attachment.sendOriginal))
                    }
                }

                SettingsGroup {
                    SettingsRow("Type") { Text(type) }
                    SettingsRow("Size") { Text(bytes(original?.data.count ?? attachment.data.count)) }
                    if compressed, !attachment.sendOriginal { SettingsRow("Sent as") { Text("\(bytes(attachment.data.count)) AVIF") } }
                    if let size = original?.size ?? attachment.size { SettingsRow("Dimensions") { Text("\(Int(size.width)) × \(Int(size.height))") } }
                }

                // What it says about itself, apart: with Remove metadata on, none of it goes.
                if let m = original?.metadata, m.camera ?? m.lens ?? m.exposure ?? m.taken ?? m.software != nil || m.location != nil {
                    SettingsGroup {
                        Group {
                        if let v = m.camera { SettingsRow("Camera") { Text(v).lineLimit(1) } }
                        if let v = m.lens { SettingsRow("Lens") { Text(v).lineLimit(1) } }
                        if let v = m.exposure { SettingsRow("Exposure") { Text(v).lineLimit(1) } }
                        if let v = m.taken { SettingsRow("Taken") { Text(v).lineLimit(1) } }
                        if let l = m.location {
                            Button {
                                if let url = URL(string: "https://maps.apple.com/?ll=\(l.latitude),\(l.longitude)") { openURL(url) }
                            } label: {
                                SettingsRow("Location") { Text(placeName ?? place(l)).lineLimit(1) }
                            }
                            .tint(theme.fg)
                        }
                        if let v = m.software { SettingsRow("Software") { Text(v).lineLimit(1) } }
                        }
                        // Not going with the photo: shown as what's left behind.
                        .opacity(stripping ? 0.45 : 1)
                    }
                }

                if let all = original?.metadata.all, !all.isEmpty {
                    SettingsGroup {
                        Button { withAnimation(.snappy) { showAll.toggle() } } label: {
                            SettingsRow("All metadata") {
                                Image(systemName: "chevron.right").font(.system(size: 13, weight: .semibold))
                                    .foregroundStyle(theme.subtle.opacity(0.7))
                                    .rotationEffect(.degrees(showAll ? 90 : 0))
                            }
                            .contentShape(.rect)
                        }
                        .buttonStyle(.plain)
                        .accessibilityValue(showAll ? "Shown" : "Hidden")
                        if showAll {
                            ForEach(all, id: \.key) { tag in
                                LabeledContent(tag.key) { Text(tag.value).lineLimit(2).foregroundStyle(theme.subtle) }
                                    .font(.system(size: 12.5, design: .monospaced))
                            }
                        }
                    }
                }
            }
            .sheetRoot(deeper: false)
        }
        .task(id: attachment.id) {
            if let l = original?.metadata.location { placeName = await Self.name(of: l) }
        }
        .task(id: attachment.id) {
            let data = original?.data
            strippable = await Task.detached { data.map { ImageEncoding.strip($0) != nil } ?? false }.value
        }
    }

    private var type: String {
        let mime = original?.mimetype ?? attachment.mimetype
        return (mime.split(separator: "/").last.map(String.init) ?? mime).replacingOccurrences(of: "x-", with: "").uppercased()
    }

    private func bytes(_ n: Int) -> String { ByteCountFormatter.string(fromByteCount: Int64(n), countStyle: .file) }

    /// The town and region at a point, as Maps names it ("Sydney, NSW"), or nil offline.
    private static func name(of l: (latitude: Double, longitude: Double)) async -> String? {
        guard let request = MKReverseGeocodingRequest(location: CLLocation(latitude: l.latitude, longitude: l.longitude)),
              let item = try? await request.mapItems.first else { return nil }
        return item.addressRepresentations?.cityWithContext ?? item.name
    }

    private func place(_ l: (latitude: Double, longitude: Double)) -> String {
        String(format: "%.5f° %@, %.5f° %@", abs(l.latitude), l.latitude < 0 ? "S" : "N", abs(l.longitude), l.longitude < 0 ? "W" : "E")
    }
}
