import SwiftUI
import UniformTypeIdentifiers

/// Each person who has read this far, and when, latest first.
struct ReadList: View {
    let readers: [TReceipt]
    @Environment(\.theme) private var theme

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                ForEach(readers) { r in
                    HStack(spacing: 10) {
                        Avatar(url: r.avatar, name: r.displayName, id: r.userId, size: 28)
                        Text(r.displayName).font(.ui(size: 15, weight: .medium)).foregroundStyle(theme.fg).lineLimit(1)
                        Spacer(minLength: 12)
                        if let d = r.date { Text(Format.when(d)).font(.ui(size: 13).monospacedDigit()).foregroundStyle(theme.subtle) }
                    }
                    .padding(.vertical, 7)
                    .accessibilityElement(children: .combine)
                }
            }
            .padding(.horizontal, Spacing.margin).padding(.top, Spacing.sheetTop).padding(.bottom, 9)
        }
        .scrollBounceBehavior(.basedOnSize)
    }
}

/// Who reacted with one emoji.
struct ReactorList: View {
    let reaction: TReaction
    let name: (String) -> String
    @Environment(\.theme) private var theme

    var body: some View {
        ScrollView {
            VStack(alignment: .leading, spacing: 0) {
                HStack(spacing: 8) {
                    if reaction.key.hasPrefix("mxc://") { RemoteImage(mxc: reaction.key, size: 32, fit: true) { Color.clear }.frame(width: 28, height: 28) } else { Text(reaction.key).font(.ui(size: 26)) }
                    Text(reaction.count == 1 ? "1 person" : "\(reaction.count) people").font(.ui(size: 15, weight: .semibold))
                }
                .padding(.bottom, 8)
                ForEach(reaction.senders, id: \.self) { id in
                    HStack(spacing: 10) {
                        Avatar(url: nil, name: name(id), id: id, size: 28)
                        Text(name(id)).font(.ui(size: 15, weight: .medium)).lineLimit(1)
                    }
                    .padding(.vertical, 7)
                }
            }
            .frame(maxWidth: .infinity, alignment: .leading)
            .padding(.horizontal, Spacing.margin).padding(.top, Spacing.sheetTop).padding(.bottom, 9)
        }
        .foregroundStyle(theme.fg)
        .scrollBounceBehavior(.basedOnSize)
    }
}

nonisolated enum FileIcon {
    /// A symbol for the kind of file, from its name.
    static func of(_ filename: String) -> String {
        guard let type = UTType(filenameExtension: (filename as NSString).pathExtension) else { return "file" }
        if type.conforms(to: .pdf) { return "file-text" }
        if type.conforms(to: .image) { return "image" }
        if type.conforms(to: .movie) { return "film" }
        if type.conforms(to: .audio) { return "audio-lines" }
        if type.conforms(to: .archive) { return "file-archive" }
        if type.conforms(to: .spreadsheet) { return "file-spreadsheet" }
        if type.conforms(to: .presentation) { return "presentation" }
        if type.conforms(to: .sourceCode) { return "file-code" }
        if type.conforms(to: .text) { return "file-text" }
        return "file"
    }
}
