import SwiftUI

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
                            ToggleRow(title: "Original file", subtitle: "Send without compressing", isOn: $attachment.sendOriginal)
                        }
                        // A photo made small goes without its metadata already: only the original can keep it.
                        ToggleRow(title: "Remove metadata",
                                  subtitle: compressed && !attachment.sendOriginal ? "Always, for a smaller copy" : "Camera, time and place",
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
                    SettingsGroup(footer: stripping ? "Not sent with the photo" : nil) {
                        if let v = m.camera { SettingsRow("Camera") { Text(v).lineLimit(1) } }
                        if let v = m.lens { SettingsRow("Lens") { Text(v).lineLimit(1) } }
                        if let v = m.exposure { SettingsRow("Exposure") { Text(v).lineLimit(1) } }
                        if let v = m.taken { SettingsRow("Taken") { Text(v).lineLimit(1) } }
                        if let l = m.location {
                            Button {
                                if let url = URL(string: "https://maps.apple.com/?ll=\(l.latitude),\(l.longitude)") { openURL(url) }
                            } label: {
                                SettingsRow("Location") { Text(place(l)).lineLimit(1) }
                            }
                            .tint(theme.fg)
                        }
                        if let v = m.software { SettingsRow("Software") { Text(v).lineLimit(1) } }
                    }
                }

                if let all = original?.metadata.all, !all.isEmpty {
                    SettingsGroup {
                        DisclosureGroup {
                            ForEach(all, id: \.key) { tag in
                                LabeledContent(tag.key) { Text(tag.value).lineLimit(2).foregroundStyle(theme.subtle) }
                                    .font(.system(size: 12.5, design: .monospaced))
                            }
                        } label: {
                            SettingsRow("All metadata") { Text("\(all.count)") }
                        }
                        .tint(theme.subtle)
                    }
                }
            }
            .sheetRoot(deeper: false)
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

    private func place(_ l: (latitude: Double, longitude: Double)) -> String {
        String(format: "%.5f° %@, %.5f° %@", abs(l.latitude), l.latitude < 0 ? "S" : "N", abs(l.longitude), l.longitude < 0 ? "W" : "E")
    }
}
