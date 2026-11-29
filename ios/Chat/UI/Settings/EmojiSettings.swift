import PhotosUI
import SwiftUI

/// Your custom emoji and stickers, and the room packs you use everywhere, as the web app's Emoji
/// section (account data `im.ponies.user_emotes` and `im.ponies.emote_rooms`). A section of the
/// Account page, as on the web.
struct EmojiSection: View {
    struct Emote: Identifiable, Equatable { let shortcode: String; let url: String; var id: String { shortcode } }
    struct RoomPack: Identifiable, Equatable { let roomId: String; let stateKey: String; var name: String; var count: Int; var id: String { "\(roomId)|\(stateKey)" } }

    static let userPack = "im.ponies.user_emotes"
    static let emoteRooms = "im.ponies.emote_rooms"

    @Environment(Session.self) private var session
    @Environment(Rooms.self) private var rooms
    @Environment(\.theme) private var theme

    @State private var pack: [String: Any] = [:]
    @State private var emotes: [Emote] = []
    @State private var roomPacks: [RoomPack] = []
    @State private var loaded = false
    @State private var picking = false
    @State private var item: PhotosPickerItem?
    @State private var upload: (data: Data, size: CGSize, mime: String)?
    @State private var shortcode = ""
    @State private var busy = false
    @State private var deleting: Emote?

    var body: some View {
        VStack(alignment: .leading, spacing: 0) {
            SectionLabel("Emoji")
            if loaded && emotes.isEmpty {
                // Nothing yet: one row that says what this is and adds the first.
                SettingsGroup {
                    Button { picking = true } label: {
                        SettingsRow("Add an emoji or sticker", icon: "plus.circle") { if busy { ProgressView() } }
                    }
                    .buttonStyle(PressRowStyle())
                    .disabled(busy)
                }
                SectionFooter("PNG, GIF or WebP. Use it in any chat as :its-name:.")
            } else {
                LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 8), count: 4), spacing: 14) {
                    Button { picking = true } label: {
                        VStack(spacing: 6) {
                            ZStack {
                                RoundedRectangle(cornerRadius: 16, style: .continuous).strokeBorder(theme.lineStrong, style: StrokeStyle(lineWidth: 1.5, dash: [5, 4]))
                                if busy { ProgressView() } else { Image(systemName: "plus").font(.system(size: 20, weight: .medium)).foregroundStyle(theme.muted) }
                            }
                            .frame(width: 60, height: 60)
                            Text("Add").font(.ui(size: 12)).foregroundStyle(theme.subtle)
                        }
                    }
                    .buttonStyle(PressScale())
                    .disabled(busy)
                    .accessibilityLabel("Add an emoji or sticker")
                    ForEach(emotes) { e in
                        VStack(spacing: 6) {
                            RemoteImage(mxc: e.url, size: 60, fit: true) { theme.raised }
                                .frame(width: 60, height: 60)
                            Text(e.shortcode).font(.ui(size: 12)).foregroundStyle(theme.subtle).lineLimit(1).truncationMode(.middle)
                        }
                        .contextMenu {
                            Group {
                            Button("Copy :\(e.shortcode):", systemImage: "doc.on.doc") { UIPasteboard.general.string = ":\(e.shortcode):"; Haptics.tap(); toast("Copied") }
                            Button("Delete", systemImage: "trash", role: .destructive) { deleting = e }
                            }
                            .tint(theme.fg)
                        }
                        .accessibilityLabel(":\(e.shortcode):")
                    }
                }
                .padding(14)
                .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
                SectionFooter("Long-press one to copy or delete it.")
            }

            if !roomPacks.isEmpty {
                SectionLabel("From rooms, in every room")
                SettingsGroup {
                    ForEach(roomPacks) { p in
                        SettingsRow(p.name, subtitle: "\(rooms.summary(p.roomId)?.name ?? p.roomId) · \(p.count) \(p.count == 1 ? "image" : "images")") {
                            Button("Remove") { Task { await removeRoomPack(p) } }
                                .font(.ui(size: 14, weight: .semibold))
                                .padding(.horizontal, 14).frame(minHeight: 34)
                                .background(theme.active, in: .capsule)
                                .buttonStyle(.plain)
                        }
                    }
                }
            }
        }
        .task { await load() }
        .photosPicker(isPresented: $picking, selection: $item, matching: .images)
        .onChange(of: item) { _, i in if let i { item = nil; Task { await prepare(i) } } }
        .confirmationDialog("Delete :\(deleting?.shortcode ?? ""):?", isPresented: Binding(get: { deleting != nil }, set: { if !$0 { deleting = nil } }), titleVisibility: .visible) {
            Button("Delete", role: .destructive) { if let e = deleting { Task { await remove(e) } }; deleting = nil }
        } message: { Text("It stops showing in messages that use it.") }
        // The picture you chose, big, and how it'll sit in a message, while you name it.
        .sheet(isPresented: Binding(get: { upload != nil }, set: { if !$0 { upload = nil } })) {
            if let u = upload {
                NewEmojiSheet(data: u.data, shortcode: $shortcode, code: cleanCode,
                              taken: emotes.contains { $0.shortcode == cleanCode },
                              onAdd: { Task { await add() } }, onCancel: { upload = nil })
                    .themedSheet()
            }
        }
    }

    private var cleanCode: String {
        shortcode.lowercased().replacingOccurrences(of: ":", with: "").replacingOccurrences(of: " ", with: "_")
            .filter { $0.isLetter || $0.isNumber || $0 == "_" || $0 == "-" }
    }

    private func accountData(_ type: String) async -> [String: Any] {
        guard let json = try? await session.client?.accountData(eventType: type) else { return [:] }
        return (try? JSONSerialization.jsonObject(with: Data(json.utf8)) as? [String: Any]) ?? [:]
    }

    private func setAccountData(_ type: String, _ value: [String: Any]) async throws {
        let data = try JSONSerialization.data(withJSONObject: value)
        try await session.client?.setAccountData(eventType: type, content: String(decoding: data, as: UTF8.self))
    }

    private func load() async {
        pack = await accountData(Self.userPack)
        emotes = ((pack["images"] as? [String: Any]) ?? [:]).compactMap { k, v in
            (v as? [String: Any])?["url"].flatMap { $0 as? String }.map { Emote(shortcode: k, url: $0) }
        }
        .sorted { $0.shortcode < $1.shortcode }
        loaded = true
        let roomsData = await accountData(Self.emoteRooms)
        var out: [RoomPack] = []
        for (roomId, keys) in (roomsData["rooms"] as? [String: Any]) ?? [:] {
            for stateKey in ((keys as? [String: Any]) ?? [:]).keys {
                let state = try? await API.call(session.client, "GET", "/_matrix/client/v3/rooms/\(API.path(roomId))/state/im.ponies.room_emotes/\(API.path(stateKey))") as? [String: Any]
                let name = ((state?["pack"] as? [String: Any])?["display_name"] as? String) ?? (stateKey.isEmpty ? "Room emoji" : stateKey)
                out.append(RoomPack(roomId: roomId, stateKey: stateKey, name: name, count: (state?["images"] as? [String: Any])?.count ?? 0))
            }
        }
        roomPacks = out.sorted { $0.name < $1.name }
    }

    private func prepare(_ item: PhotosPickerItem) async {
        guard let data = try? await item.loadTransferable(type: Data.self) else { return }
        // A GIF stays a GIF, so it keeps moving; small PNGs keep their transparency; anything else
        // becomes a small PNG.
        if let image = UIImage(data: data), data.starts(with: Array("GIF8".utf8)), data.count <= 1_000_000 {
            upload = (data, image.size, "image/gif")
        } else if let image = UIImage(data: data), data.starts(with: [0x89, 0x50, 0x4E, 0x47]), max(image.size.width, image.size.height) <= 512 {
            upload = (data, image.size, "image/png")
        } else if let png = ImageData.png(data, maxSide: 256) {
            upload = (png.data, png.size, "image/png")
        }
        shortcode = ""
    }

    private func add() async {
        guard let u = upload, !cleanCode.isEmpty, let client = session.client else { return }
        let code = cleanCode
        upload = nil
        busy = true
        defer { busy = false }
        do {
            let mxc = try await client.uploadMedia(mimeType: u.mime, data: u.data, progressWatcher: nil)
            var fresh = await accountData(Self.userPack)
            var images = fresh["images"] as? [String: Any] ?? [:]
            images[code] = ["url": mxc, "info": ["mimetype": u.mime, "w": Int(u.size.width), "h": Int(u.size.height), "size": u.data.count]]
            fresh["images"] = images
            try await setAccountData(Self.userPack, fresh)
            Haptics.success()
            await load()
        } catch { Toasts.shared.error(error) }
    }

    private func remove(_ e: Emote) async {
        withAnimation(.snappy) { emotes.removeAll { $0 == e } }
        var fresh = await accountData(Self.userPack)
        var images = fresh["images"] as? [String: Any] ?? [:]
        images[e.shortcode] = nil
        fresh["images"] = images
        do { try await setAccountData(Self.userPack, fresh) } catch { Toasts.shared.error(error); await load() }
    }

    private func removeRoomPack(_ p: RoomPack) async {
        withAnimation(.snappy) { roomPacks.removeAll { $0 == p } }
        var fresh = await accountData(Self.emoteRooms)
        var all = fresh["rooms"] as? [String: Any] ?? [:]
        var keys = all[p.roomId] as? [String: Any] ?? [:]
        keys[p.stateKey] = nil
        all[p.roomId] = keys.isEmpty ? nil : keys
        fresh["rooms"] = all
        do { try await setAccountData(Self.emoteRooms, fresh) } catch { Toasts.shared.error(error); await load() }
    }
}

extension ImageData {
    nonisolated static func png(_ data: Data, maxSide: CGFloat) -> (data: Data, size: CGSize)? {
        guard let image = UIImage(data: data) else { return nil }
        let scale = min(1, maxSide / max(image.size.width, image.size.height))
        let size = CGSize(width: (image.size.width * scale).rounded(), height: (image.size.height * scale).rounded())
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        let out = UIGraphicsImageRenderer(size: size, format: format).pngData { _ in image.draw(in: CGRect(origin: .zero, size: size)) }
        return (out, size)
    }
}

/// Naming a new emoji: the picture big, how it looks in a message as you type its name, and Add.
private struct NewEmojiSheet: View {
    let data: Data
    @Binding var shortcode: String
    let code: String
    let taken: Bool
    let onAdd: () -> Void
    let onCancel: () -> Void
    @Environment(\.theme) private var theme
    @FocusState private var focused: Bool

    private var image: UIImage? { UIImage(data: data) }

    var body: some View {
        VStack(spacing: 0) {
            HStack {
                Button("Cancel", action: onCancel).font(.ui(size: 16)).foregroundStyle(theme.muted)
                Spacer()
                Text("New emoji").font(.ui(size: 16.5, weight: .semibold))
                Spacer()
                Button("Cancel", action: {}).font(.ui(size: 16)).hidden()
            }
            .padding(.horizontal, 20).padding(.top, 18)

            // The picture on its own, then in a message the way people will see it.
            if let image {
                Image(uiImage: image).resizable().interpolation(.high).aspectRatio(contentMode: .fit)
                    .frame(width: 104, height: 104)
                    .padding(18)
                    .background(theme.sunken, in: .rect(cornerRadius: 28, style: .continuous))
                    .padding(.top, 22)
                HStack(spacing: 5) {
                    Text("nice")
                    Image(uiImage: image).resizable().interpolation(.high).aspectRatio(contentMode: .fit).frame(width: 22, height: 22)
                }
                .font(.ui(size: 16))
                .foregroundStyle(theme.mineFg)
                .padding(.horizontal, 14).frame(height: 38)
                .background(theme.mine, in: .rect(cornerRadius: 19, style: .continuous))
                .padding(.top, 14)
                .accessibilityHidden(true)
            }

            // Its name, between the colons you'll type it with.
            HStack(spacing: 2) {
                Text(":").foregroundStyle(theme.subtle)
                TextField("name", text: $shortcode)
                    .textInputAutocapitalization(.never).autocorrectionDisabled()
                    .focused($focused)
                    .submitLabel(.done)
                    .onSubmit { if !code.isEmpty && !taken { onAdd() } }
                    .fixedSize()
                Text(":").foregroundStyle(theme.subtle)
            }
            .font(.ui(size: 20, weight: .semibold))
            .frame(maxWidth: .infinity, minHeight: 52)
            .background(theme.sunken, in: .capsule)
            .padding(.horizontal, 20).padding(.top, 24)

            Text(taken ? "You already have :\(code):. Adding replaces it." : code.isEmpty ? "Letters, numbers, - and _." : "Type :\(code): in any chat to use it.")
                .font(.ui(size: 13)).foregroundStyle(taken ? theme.warning : theme.subtle)
                .padding(.top, 8)
                .contentTransition(.opacity)
                .animation(.easeOut(duration: 0.15), value: taken)

            Spacer(minLength: 16)

            Button(action: onAdd) { Text(taken ? "Replace" : "Add").frame(maxWidth: .infinity) }
                .buttonStyle(PillButton(prominent: true))
                .disabled(code.isEmpty)
                .padding(.horizontal, 20).padding(.bottom, 12)
        }
        .frame(maxWidth: .infinity)
        .background(theme.main)
        .presentationDetents([.medium, .large])
        .presentationDragIndicator(.hidden)
        .onAppear { focused = true }
    }
}

