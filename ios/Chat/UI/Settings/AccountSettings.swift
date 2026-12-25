import PhotosUI
import SwiftUI

/// Extended profile fields the web app reads and writes too.
enum ProfileField {
    static let banner = "chat.commet.profile_banner"
    static let color = "eu.she-a.color"
}

/// Your profile and this session, as the web app's Account section: banner, picture, name, the
/// colour your name shows in, and where you're signed in.
struct AccountSettings: View {
    @Environment(Session.self) private var session
    @Environment(NameColors.self) private var nameColors
    @Environment(\.theme) private var theme
    @Environment(\.openURL) private var openURL

    @State private var name = ""
    @State private var banner: String?
    @State private var nameColor: (dark: String, light: String)?
    @State private var busy: String?
    @State private var pickAvatar = false
    @State private var pickBanner = false
    @State private var avatarItem: PhotosPickerItem?
    @State private var bannerItem: PhotosPickerItem?
    @State private var avatarMenu = false
    @State private var bannerMenu = false
    @State private var accountURL: String?
    @FocusState private var nameFocused: Bool

    private var nameChanged: Bool {
        let n = name.trimmingCharacters(in: .whitespaces)
        return !n.isEmpty && n != (session.displayName ?? "")
    }

    var body: some View {
        SettingsPage(title: "Account") {
            SettingsCard(surface: false) {
            VStack(alignment: .leading, spacing: 0) {
            header

            // Your name, edited where it shows, in the colour it shows in.
            HStack(spacing: 10) {
                // As wide as the name, so the pencil sits just after it: a hidden copy sizes the field.
                Text(name.isEmpty ? "Your name" : name)
                    .font(.ui(size: 28, weight: .bold)).tracking(-0.8)
                    .lineLimit(1)
                    .hidden()
                    .padding(.trailing, 2)
                    .overlay(alignment: .leading) {
                        TextField("Your name", text: $name, prompt: Text("Your name").foregroundStyle(theme.subtle))
                            .font(.ui(size: 28, weight: .bold)).tracking(-0.8)
                            .foregroundStyle(nameColor.flatMap { Color(hex: theme.dark ? $0.dark : $0.light) } ?? theme.fg)
                            .focused($nameFocused)
                            .submitLabel(.done)
                            .onSubmit(saveName)
                            .textContentType(.nickname)
                            .autocorrectionDisabled()
                    }
                if nameChanged {
                    Button(action: saveName) {
                        ZStack { Text("Save").opacity(busy == "name" ? 0 : 1); if busy == "name" { ProgressView().tint(theme.main) } }
                    }
                    .buttonStyle(PillButton(prominent: true))
                    .transition(.scale(scale: 0.6).combined(with: .opacity))
                } else if !nameFocused {
                    Button { nameFocused = true } label: {
                        Image(icon: "pencil").font(.system(size: 15, weight: .medium)).foregroundStyle(theme.subtle)
                            // A finger's worth to tap, without making the line any taller.
                            .padding(14).contentShape(.rect).padding(-14)
                    }
                    .buttonStyle(.plain)
                    .accessibilityLabel("Edit name")
                }
                Spacer(minLength: 0)
            }
            .padding(.leading, Spacing.rowText).padding(.top, 8)
            .animation(.snappy(duration: 0.2), value: nameChanged)

            Button {
                UIPasteboard.general.string = session.userId
                Haptics.tap()
                toast("Copied")
            } label: {
                HStack(spacing: 6) {
                    Text(session.userId ?? "").lineLimit(1).truncationMode(.middle)
                    Image(icon: "copy").font(.system(size: 12))
                }
                .font(.ui(size: 15)).foregroundStyle(theme.subtle)
                .padding(.horizontal, Spacing.rowText).frame(minHeight: 30)
                .contentShape(.rect)
            }
            .buttonStyle(PressScale())
            // Said as what it does; the ID itself is its value, not its name.
            .accessibilityLabel("Copy user ID")
            .accessibilityValue(session.userId ?? "")
            }
            }

            ColorChoice(title: "Name colour", value: chosenColor, fallback: theme.fg) { setColor($0.flatMap { Palette.resolve($0, in: theme) }) }
                .opacity(busy == "color" ? 0.6 : 1)

            SettingsGroup("Signed in") {
                SettingsRow("Server") {
                    Text(session.client?.homeserver.replacingOccurrences(of: "https://", with: "").replacingOccurrences(of: "http://", with: "").trimmingSuffix("/") ?? "")
                        .foregroundStyle(theme.subtle).lineLimit(1)
                }
                copyRow("Device", session.client?.deviceId ?? "")
                if let accountURL, let url = URL(string: accountURL) {
                    Button { openURL(url) } label: {
                        SettingsRow("Manage account") { Image(icon: "arrow-up-right") }.foregroundStyle(theme.fg)
                    }
                }
            }
        }
        // No banner: adding one sits at the top, where it would go. Nothing stands in for it.
        .toolbar {
            if banner == nil && busy != "banner" {
                ToolbarItem(placement: .topBarTrailing) {
                    Button { pickBanner = true } label: {
                        Label("Add banner", icon: "image-plus").labelStyle(.titleAndIcon)
                            .font(.ui(size: 14, weight: .semibold))
                    }
                }
            }
        }
        .onAppear { if name.isEmpty { name = session.displayName ?? "" } }
        .task { await load() }
        .photosPicker(isPresented: $pickAvatar, selection: $avatarItem, matching: .images)
        .photosPicker(isPresented: $pickBanner, selection: $bannerItem, matching: .images)
        .onChange(of: avatarItem) { _, item in if let item { avatarItem = nil; Task { await setAvatar(item) } } }
        .onChange(of: bannerItem) { _, item in if let item { bannerItem = nil; Task { await setBanner(item) } } }
        .confirmationDialog("Profile picture", isPresented: $avatarMenu) {
            Button("Choose a photo") { pickAvatar = true }
            if session.avatarURL != nil { Button("Remove photo", role: .destructive) { Task { await removeAvatar() } } }
            Button("Cancel", role: .cancel) {}
        }
        .confirmationDialog("Banner", isPresented: $bannerMenu) {
            Button("Choose a photo") { pickBanner = true }
            if banner != nil { Button("Remove banner", role: .destructive) { Task { await setField(ProfileField.banner, nil, done: "Banner removed"); banner = nil } } }
            Button("Cancel", role: .cancel) {}
        }
    }

    /// Your banner when you've set one, with your picture over its foot; otherwise just your picture.
    private var header: some View {
        VStack(alignment: .leading, spacing: 0) {
            if banner != nil || busy == "banner" {
                Button { bannerMenu = true } label: {
                    ZStack {
                        if let banner { RemoteImage(mxc: banner, size: 600) { theme.sunken } } else { theme.sunken }
                        if busy == "banner" { Color.black.opacity(0.3); ProgressView().tint(.white) }
                    }
                    .frame(height: 156)
                    .clipShape(.rect(cornerRadius: Spacing.corner, style: .continuous))
                    .contentShape(.rect)
                }
                .buttonStyle(PressScale())
                .accessibilityLabel("Change banner")
            }

            Button { avatarMenu = true } label: {
                ZStack {
                    Avatar(url: session.avatarURL, name: session.displayName ?? session.userId ?? "?", id: session.userId ?? "", size: 96)
                    if busy == "avatar" { Circle().fill(.black.opacity(0.35)); ProgressView().tint(.white) }
                }
                .frame(width: 96, height: 96)
                .overlay(alignment: .bottomTrailing) {
                    Image(icon: "camera").font(.system(size: 13, weight: .semibold))
                        .frame(width: 34, height: 34).foregroundStyle(theme.fg)
                        .glassEffect(.regular.interactive(), in: .circle)
                        .offset(x: 2, y: 2)
                }
                .padding(6)
                .background(theme.main, in: .circle)
            }
            .buttonStyle(PressScale())
            .accessibilityLabel("Change profile picture")
            // The picture on the rows' text line (its ring takes 6).
            .padding(.leading, Spacing.rowText - 6)
            .padding(.top, banner != nil || busy == "banner" ? -56 : 4)
        }
    }

    private func copyRow(_ title: String, _ value: String) -> some View {
        Button {
            UIPasteboard.general.string = value
            Haptics.tap()
            toast("Copied")
        } label: {
            SettingsRow(title) {
                HStack(spacing: 8) {
                    Text(value).lineLimit(1).truncationMode(.middle)
                    Image(icon: "copy").font(.system(size: 13))
                }
            }
            .foregroundStyle(theme.fg)
        }
    }

    // MARK: Loading and saving

    private func load() async {
        guard let client = session.client, let me = session.userId else { return }
        async let url = try? client.call("accountUrl") as? String
        if let profile = try? await API.call(client, "GET", "/_matrix/client/v3/profile/\(API.path(me))") as? [String: Any] {
            banner = profile[ProfileField.banner] as? String
            if let c = profile[ProfileField.color] as? [String: String], let d = c["on_dark"], let l = c["on_light"] { nameColor = (d, l) }
        }
        accountURL = await url ?? nil
    }

    private func saveName() {
        guard nameChanged, let client = session.client else { nameFocused = false; return }
        let n = name.trimmingCharacters(in: .whitespaces)
        busy = "name"
        Task {
            do {
                try await client.call("setDisplayName", n)
                session.displayName = n
                nameFocused = false
                Haptics.success()
            } catch { Toasts.shared.error(error) }
            busy = nil
        }
    }

    private func setAvatar(_ item: PhotosPickerItem) async {
        guard let client = session.client else { return }
        busy = "avatar"
        defer { busy = nil }
        guard let data = try? await item.loadTransferable(type: Data.self), let small = ImageEncoding.encode(data, maxSide: ImageEncoding.avatarSide) else { return toast("Couldn't read that photo", danger: true) }
        do {
            let mxc = try await client.upload(small.data, mimetype: small.format.mimetype)
            try await client.call("setAvatarUrl", ["url": mxc])
            session.avatarURL = mxc
            Haptics.success()
        } catch { Toasts.shared.error(error) }
    }

    private func removeAvatar() async {
        guard let client = session.client else { return }
        busy = "avatar"
        defer { busy = nil }
        do { try await client.api("DELETE", "/_matrix/client/v3/profile/\(API.path(client.userId))/avatar_url"); session.avatarURL = nil } catch { Toasts.shared.error(error) }
    }

    private func setBanner(_ item: PhotosPickerItem) async {
        guard let client = session.client else { return }
        busy = "banner"
        defer { busy = nil }
        guard let data = try? await item.loadTransferable(type: Data.self), let small = ImageEncoding.encode(data, maxSide: ImageEncoding.bannerSide) else { return toast("Couldn't read that photo", danger: true) }
        do {
            let mxc = try await client.upload(small.data, mimetype: small.format.mimetype)
            await setField(ProfileField.banner, mxc)
            banner = mxc
        } catch { Toasts.shared.error(error) }
    }

    /// Your name colour as the picker's choice: the palette colour it was made from, if any.
    private var chosenColor: String? {
        guard let c = nameColor else { return nil }
        if let p = Palette.choices(theme).first(where: { Self.legible($0.hex).dark == c.dark }) { return "p:\(p.id)" }
        return c.light
    }

    private func setColor(_ hex: String?) {
        let pair = hex.map(Self.legible)
        nameColor = pair
        if let me = session.userId { nameColors.set(me, pair.map { NameColors.Pair(dark: $0.dark, light: $0.light) }) }
        Haptics.selection()
        busy = "color"
        Task {
            await setField(ProfileField.color, pair.map { ["on_dark": $0.dark, "on_light": $0.light] })
            busy = nil
        }
    }

    private func setField(_ key: String, _ value: Any?, done: String? = nil) async {
        guard let me = session.userId else { return }
        do {
            let path = "/_matrix/client/v3/profile/\(API.path(me))/\(API.path(key))"
            if let value { _ = try await API.call(session.client, "PUT", path, [key: value]) }
            else { _ = try await API.call(session.client, "DELETE", path) }
            if let done { toast(done) }
        } catch { Toasts.shared.error(error) }
    }

    /// One picked colour as the pair the profile stores: readable on dark and on light (the web
    /// app's own sums).
    static func legible(_ hex: String) -> (dark: String, light: String) {
        let n = UInt32(hex.dropFirst(), radix: 16) ?? 0
        let rgb = [Double(n >> 16 & 255), Double(n >> 8 & 255), Double(n & 255)]
        func mix(_ t: Double, _ to: Double) -> String {
            "#" + rgb.map { String(format: "%02x", Int(($0 + (to - $0) * t).rounded())) }.joined()
        }
        let luma = (0.299 * rgb[0] + 0.587 * rgb[1] + 0.114 * rgb[2]) / 255
        return (luma < 0.55 ? mix(0.45 - luma * 0.4, 255) : hex, luma > 0.45 ? mix((luma - 0.35) * 0.9, 0) : hex)
    }
}

/// Photos from the library, made small enough to send.
nonisolated enum ImageData {
    static func jpeg(_ data: Data, maxSide: CGFloat, quality: CGFloat = 0.85) -> (data: Data, size: CGSize)? {
        guard let image = UIImage(data: data) else { return nil }
        let scale = min(1, maxSide / max(image.size.width, image.size.height))
        let size = CGSize(width: (image.size.width * scale).rounded(), height: (image.size.height * scale).rounded())
        let format = UIGraphicsImageRendererFormat()
        format.scale = 1
        let resized = scale < 1 ? UIGraphicsImageRenderer(size: size, format: format).image { _ in image.draw(in: CGRect(origin: .zero, size: size)) } : image
        guard let out = resized.jpegData(compressionQuality: quality) else { return nil }
        return (out, size)
    }
}
