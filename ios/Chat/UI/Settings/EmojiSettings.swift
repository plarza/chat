import PhotosUI
import SwiftUI

/// Your custom emoji and stickers, as the web app's editor: one row each, renamed in place, with
/// what it's offered as and delete beside it. Then the rooms' packs you use everywhere.
struct EmojiSettings: View {
    struct Emote: Identifiable, Equatable { let shortcode: String; let url: String; var kind: Kind; var id: String { shortcode } }
    struct RoomPack: Identifiable, Equatable { let roomId: String; let stateKey: String; var name: String; var count: Int; var id: String { "\(roomId)|\(stateKey)" } }
    enum Kind: String, CaseIterable {
        case emoji = "Emoji", sticker = "Sticker", both = "Both"
        var usage: [String] { switch self { case .emoji: ["emoticon"]; case .sticker: ["sticker"]; case .both: ["emoticon", "sticker"] } }
        init(_ usage: [String]) { self = usage.count == 1 ? (usage[0] == "sticker" ? .sticker : .emoji) : .both }
    }

    static let userPack = Emotes.userPack
    static let emoteRooms = Emotes.emoteRooms

    @Environment(Session.self) private var session
    @Environment(Rooms.self) private var rooms
    @Environment(\.theme) private var theme

    @State private var emotes: [Emote] = []
    @State private var roomPacks: [RoomPack] = []
    @State private var loaded = false
    @State private var picking = false
    @State private var item: PhotosPickerItem?
    @State private var upload: (data: Data, size: CGSize, mime: String)?
    @State private var shortcode = ""
    @State private var busy = false
    @State private var deleting: Emote?
    @State private var query = ""

    private var shown: [Emote] {
        let q = query.trimmingCharacters(in: .whitespaces).lowercased().replacingOccurrences(of: ":", with: "")
        return q.isEmpty ? emotes : emotes.filter { $0.shortcode.lowercased().contains(q) }
    }

    var body: some View {
        SettingsPage(title: "Emoji") {
            ReactionsEditor()
            SettingsCard("Your emoji") {
            if !loaded {
                ProgressView().frame(maxWidth: .infinity).padding(.vertical, 60)
            } else if emotes.isEmpty {
                EmptyState(icon: "smile", title: "No custom emoji yet") {
                    Button { picking = true } label: {
                        if busy { ProgressView().tint(theme.accentFg).frame(minWidth: 110) } else { Label("Add images", icon: "image-plus") }
                    }
                    .buttonStyle(PillButton(prominent: true)).disabled(busy)
                }
                .frame(maxWidth: .infinity)
                .padding(.vertical, 24)
            } else {
                VStack(spacing: 2) {
                    bar
                    ForEach(shown) { e in
                        EmojiRow(emote: e, rename: { rename(e, to: $0) }, setKind: { setKind(e, $0) }, delete: { deleting = e })
                    }
                    if shown.isEmpty {
                        Text("Nothing called “\(query.trimmingCharacters(in: .whitespaces))”").font(.ui(size: 14)).foregroundStyle(theme.subtle).frame(minHeight: 52)
                    }
                }
                .padding(8)
            }
            }

            if !roomPacks.isEmpty {
                SettingsGroup("From rooms, in every room") {
                    ForEach(roomPacks) { p in
                        SettingsRow(p.name, subtitle: "\(rooms.summary(p.roomId)?.name ?? p.roomId) · \(p.count) \(p.count == 1 ? "image" : "images")") {
                            Button("Remove") { Task { await removeRoomPack(p) } }
                                .font(.ui(size: 14, weight: .semibold))
                                .foregroundStyle(theme.fg)
                                .padding(.horizontal, 14).frame(minHeight: 34)
                                .buttonStyle(.plain)
                                .glassEffect(.regular.interactive(), in: .capsule)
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
            Button("Cancel", role: .cancel) {}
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

    private var bar: some View {
        HStack(spacing: 8) {
            if emotes.count > 6 {
                HStack(spacing: 8) {
                    Image(icon: "search").foregroundStyle(theme.subtle)
                    TextField("Search \(emotes.count) images", text: $query, prompt: Text("Search \(emotes.count) images").foregroundStyle(theme.subtle)).textInputAutocapitalization(.never).autocorrectionDisabled()
                }
                .font(.ui(size: 15))
                .padding(.horizontal, 12).frame(minHeight: 40)
                .glassEffect(.regular.interactive(), in: .capsule)
            } else {
                Text("\(emotes.count) \(emotes.count == 1 ? "image" : "images")").font(.ui(size: 13)).foregroundStyle(theme.subtle).padding(.leading, 10)
                Spacer()
            }
            Button { picking = true } label: {
                HStack(spacing: 6) {
                    if busy { ProgressView().tint(theme.main).controlSize(.small) } else { Image(icon: "image-plus") }
                    Text("Add")
                }
                .font(.ui(size: 14, weight: .medium)).foregroundStyle(theme.accentFg)
                .padding(.horizontal, 14).frame(minHeight: 40)
            }
            .buttonStyle(.plain).disabled(busy)
            .glassEffect(.regular.tint(theme.accent).interactive(), in: .capsule)
        }
        .padding(.bottom, 6)
    }

    static func clean(_ s: String) -> String {
        s.lowercased().replacingOccurrences(of: " ", with: "_").filter { $0.isASCII && ($0.isLetter || $0.isNumber || $0 == "_" || $0 == "-") }
    }

    /// Change the pack as it is on the server now, keeping whatever else is in it.
    private func edit(_ change: (inout [String: Any]) -> Void) async {
        do {
            var fresh = try await accountData(Self.userPack)
            var images = fresh["images"] as? [String: Any] ?? [:]
            change(&images)
            fresh["images"] = images
            try await setAccountData(Self.userPack, fresh)
        } catch { Toasts.shared.error(error) }
        await load()
    }

    /// Whether the name can be used; if so it's saved.
    private func rename(_ e: Emote, to name: String) -> Bool {
        let code = Self.clean(name)
        guard !code.isEmpty, code != e.shortcode else { return true }
        guard !emotes.contains(where: { $0.shortcode == code }) else { toast(":\(code): is taken", danger: true); return false }
        Task {
            await edit { images in
                // Never over one added elsewhere since this list loaded.
                guard images[code] == nil, var image = images[e.shortcode] as? [String: Any] else { return }
                if image["body"] as? String == e.shortcode { image["body"] = code }
                images[e.shortcode] = nil
                images[code] = image
            }
        }
        return true
    }

    private func setKind(_ e: Emote, _ kind: Kind) {
        Haptics.selection()
        Task {
            await edit { images in
                guard var image = images[e.shortcode] as? [String: Any] else { return }
                image["usage"] = kind.usage
                images[e.shortcode] = image
            }
        }
    }

    private var cleanCode: String { Self.clean(shortcode) }

    /// What's on the server now: the SDK's own copy only catches up on the next sync, and an edit
    /// made from it would undo the one before. Throws when it can't be read: that mustn't pass for
    /// empty, or the next save would replace everything with just the change.
    private func accountData(_ type: String) async throws -> [String: Any] {
        guard let client = session.client, let me = session.userId else { throw URLError(.notConnectedToInternet) }
        do {
            guard let data = try await API.call(client, "GET", "/_matrix/client/v3/user/\(API.path(me))/account_data/\(API.path(type))") as? [String: Any] else { throw URLError(.cannotParseResponse) }
            return data
        } catch let e as API.Failure where e.status == 404 && e.code == "M_NOT_FOUND" {
            return [:]
        }
    }

    private func setAccountData(_ type: String, _ value: [String: Any]) async throws {
        try await session.client?.call("setAccountData", ["type": type, "content": value])
    }

    private func load() async {
        guard let pack = try? await accountData(Self.userPack) else { if !loaded { toast("Couldn’t load your emoji", danger: true) }; return }
        let usual = (pack["pack"] as? [String: Any])?["usage"] as? [String] ?? []
        emotes = ((pack["images"] as? [String: Any]) ?? [:]).compactMap { k, v in
            guard let image = v as? [String: Any], let url = image["url"] as? String else { return nil }
            return Emote(shortcode: k, url: url, kind: Kind(image["usage"] as? [String] ?? usual))
        }
        .sorted { $0.shortcode < $1.shortcode }
        loaded = true
        guard let roomsData = try? await accountData(Self.emoteRooms) else { return }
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
        // Reading a photo can take seconds: the Add button turns while it does.
        busy = true
        defer { busy = false }
        guard let data = try? await item.loadTransferable(type: Data.self) else { return toast("Couldn’t read that image", danger: true) }
        // A GIF stays a GIF, so it keeps moving; small PNGs keep their transparency; anything else
        // becomes a small PNG.
        if let image = UIImage(data: data), data.starts(with: Array("GIF8".utf8)), data.count <= 1_000_000 {
            upload = (data, image.size, "image/gif")
        } else if let image = UIImage(data: data), data.starts(with: [0x89, 0x50, 0x4E, 0x47]), max(image.size.width, image.size.height) <= 512 {
            upload = (data, image.size, "image/png")
        } else if let png = ImageData.png(data, maxSide: 256) {
            upload = (png.data, png.size, "image/png")
        } else {
            return toast("Couldn’t read that image", danger: true)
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
            let mxc = try await client.upload(u.data, mimetype: u.mime)
            var fresh = try await accountData(Self.userPack)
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
        await edit { $0[e.shortcode] = nil }
    }

    private func removeRoomPack(_ p: RoomPack) async {
        withAnimation(.snappy) { roomPacks.removeAll { $0 == p } }
        do {
            var fresh = try await accountData(Self.emoteRooms)
            var all = fresh["rooms"] as? [String: Any] ?? [:]
            var keys = all[p.roomId] as? [String: Any] ?? [:]
            keys[p.stateKey] = nil
            all[p.roomId] = keys.isEmpty ? nil : keys
            fresh["rooms"] = all
            try await setAccountData(Self.emoteRooms, fresh)
        } catch { Toasts.shared.error(error); await load() }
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

/// One emoji: its picture, its name as a field, what it's offered as, and delete.
private struct EmojiRow: View {
    let emote: EmojiSettings.Emote
    /// False when the name's taken: the old one comes back.
    let rename: (String) -> Bool
    let setKind: @MainActor @Sendable (EmojiSettings.Kind) -> Void
    let delete: () -> Void
    @Environment(\.theme) private var theme
    @State private var name = ""
    @FocusState private var editing: Bool

    var body: some View {
        HStack(spacing: 6) {
            RemoteImage(mxc: emote.url, size: 64, fit: true) { theme.active.clipShape(.rect(cornerRadius: 8)) }
                .frame(width: 32, height: 32).frame(width: 40, height: 44)
                // Its name, in the field beside it, says what it is.
                .accessibilityHidden(true)
            HStack(spacing: 0) {
                Text(":").foregroundStyle(theme.subtle)
                TextField("", text: $name)
                    .textInputAutocapitalization(.never).autocorrectionDisabled().submitLabel(.done)
                    .focused($editing)
                    // As wide as the name, and the row's full height to tap.
                    .fixedSize(horizontal: true, vertical: false)
                    .frame(minHeight: 44)
                    .accessibilityLabel("Name of :\(emote.shortcode):")
                Text(":").foregroundStyle(theme.subtle)
            }
            .font(.ui(size: 15))
            .frame(height: 44)
            .padding(.horizontal, 8)
            // The whole pill takes the tap: a short name's field is only as wide as the name.
            .contentShape(.rect)
            .onTapGesture { editing = true }
            .frame(maxWidth: .infinity, minHeight: 40, alignment: .leading)
            .clipped()
            .background(editing ? theme.main : .clear, in: .rect(cornerRadius: 10, style: .continuous))
            .contentShape(.rect)
            .onTapGesture { editing = true }
            Menu {
                Picker("Use as", selection: Binding(get: { emote.kind }, set: setKind)) {
                    ForEach(EmojiSettings.Kind.allCases, id: \.self) { Text($0.rawValue).tag($0) }
                }
            } label: {
                HStack(spacing: 3) {
                    Text(emote.kind.rawValue)
                    Image(icon: "chevron-down").font(.system(size: 10, weight: .semibold)).opacity(0.6)
                }
                .font(.ui(size: 13, weight: .medium)).foregroundStyle(theme.muted)
                .padding(.horizontal, 6).frame(minHeight: 44).contentShape(.rect)
            }
            .accessibilityLabel("Use :\(emote.shortcode): as \(emote.kind.rawValue)")
            Button(action: delete) {
                Image(icon: "trash").font(.system(size: 15)).foregroundStyle(theme.subtle).frame(width: 40, height: 44).contentShape(.rect)
            }
            .buttonStyle(.plain)
            .accessibilityLabel("Delete :\(emote.shortcode):")
        }
        .frame(minHeight: 48)
        .onAppear { name = emote.shortcode }
        .onChange(of: name) { _, n in let c = EmojiSettings.clean(n); if c != n { name = c } }
        .onChange(of: editing) { _, on in
            if !on, name.isEmpty || !rename(name) { name = emote.shortcode }
        }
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

    /// As the other sheets of one decision are: the picture where their icon is, its name, then
    /// Add with the way out under it, and only as tall as that (it scrolls for the keyboard).
    var body: some View {
        FittedSheet {
            VStack(spacing: 0) {
                if let image {
                    Image(uiImage: image).resizable().interpolation(.high).aspectRatio(contentMode: .fit)
                        .frame(width: 88, height: 88)
                        .accessibilityHidden(true)
                }
                Text("New emoji").font(.ui(size: 22, weight: .bold)).tracking(-0.3)
                    .padding(.top, 14)
                // How it'll sit in a message.
                if let image {
                    HStack(spacing: 5) {
                        Text("nice")
                        Image(uiImage: image).resizable().interpolation(.high).aspectRatio(contentMode: .fit).frame(width: 22, height: 22)
                    }
                    .font(.ui(size: 16))
                    .foregroundStyle(theme.mineFg)
                    .padding(.horizontal, 14).frame(height: 38)
                    .background(theme.mine, in: .rect(cornerRadius: 19, style: .continuous))
                    .padding(.top, 12)
                    .accessibilityHidden(true)
                }

                // Its name, between the colons you'll type it with.
                HStack(spacing: 2) {
                    Text(":").foregroundStyle(theme.subtle)
                    TextField("name", text: $shortcode, prompt: Text("name").foregroundStyle(theme.subtle))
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
                .padding(.top, 24)

                Text(taken ? "You already have :\(code):. Adding replaces it." : code.isEmpty ? "Letters, numbers, - and _." : "Type :\(code): in any chat to use it.")
                    .font(.ui(size: 13)).foregroundStyle(taken ? theme.warning : theme.subtle)
                    .padding(.top, 8)
                    .contentTransition(.opacity)
                    .animation(.easeOut(duration: 0.15), value: taken)

                SheetButtons(primary: (taken ? "Replace" : "Add", onAdd), secondary: ("Cancel", onCancel), primaryDisabled: code.isEmpty)
                    .padding(.top, 28)
            }
        }
        .onAppear { focused = true }
    }
}

