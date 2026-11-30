import MatrixRustSDK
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
            header

            // Your name, edited where it shows, in the colour it shows in.
            HStack(spacing: 10) {
                TextField("Your name", text: $name)
                    .font(.ui(size: 28, weight: .bold)).tracking(-0.8)
                    .foregroundStyle(nameColor.flatMap { Color(hex: theme.dark ? $0.dark : $0.light) } ?? theme.fg)
                    .fixedSize()
                    .focused($nameFocused)
                    .submitLabel(.done)
                    .onSubmit(saveName)
                    .textContentType(.nickname)
                    .autocorrectionDisabled()
                if nameChanged {
                    Button(action: saveName) {
                        ZStack { Text("Save").opacity(busy == "name" ? 0 : 1); if busy == "name" { ProgressView().tint(theme.main) } }
                    }
                    .buttonStyle(PillButton(prominent: true))
                    .transition(.scale(scale: 0.6).combined(with: .opacity))
                } else if !nameFocused {
                    Image(systemName: "pencil").font(.system(size: 15, weight: .medium)).foregroundStyle(theme.subtle)
                        .onTapGesture { nameFocused = true }
                }
                Spacer(minLength: 0)
            }
            .padding(.leading, 16).padding(.top, 8)
            .animation(.snappy(duration: 0.2), value: nameChanged)

            Button {
                UIPasteboard.general.string = session.userId
                Haptics.tap()
                toast("Copied")
            } label: {
                HStack(spacing: 6) {
                    Text(session.userId ?? "").lineLimit(1).truncationMode(.middle)
                    Image(systemName: "doc.on.doc").font(.system(size: 12))
                }
                .font(.ui(size: 15)).foregroundStyle(theme.subtle)
                .padding(.horizontal, 16).frame(minHeight: 30)
                .contentShape(.rect)
            }
            .buttonStyle(PressScale())

            SectionLabel("Name colour")
            NameColorRow(value: nameColor?.dark, busy: busy == "color") { setColor($0) }

            SectionLabel("Signed in")
            SettingsGroup {
                SettingsRow("Server") {
                    Text(session.client?.homeserver().replacingOccurrences(of: "https://", with: "").replacingOccurrences(of: "http://", with: "").trimmingSuffix("/") ?? "")
                        .foregroundStyle(theme.subtle).lineLimit(1)
                }
                copyRow("Device", (try? session.client?.deviceId()) ?? "")
                if let accountURL, let url = URL(string: accountURL) {
                    Button { openURL(url) } label: {
                        SettingsRow("Manage account") { Image(systemName: "arrow.up.forward").foregroundStyle(theme.subtle) }
                    }
                    .buttonStyle(PressRowStyle())
                }
            }
        }
        // No banner: adding one sits at the top, where it would go. Nothing stands in for it.
        .toolbar {
            if banner == nil && busy != "banner" {
                ToolbarItem(placement: .topBarTrailing) {
                    Button { pickBanner = true } label: {
                        Label("Add banner", systemImage: "photo.badge.plus").labelStyle(.titleAndIcon)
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
        }
        .confirmationDialog("Banner", isPresented: $bannerMenu) {
            Button("Choose a photo") { pickBanner = true }
            if banner != nil { Button("Remove banner", role: .destructive) { Task { await setField(ProfileField.banner, nil, done: "Banner removed"); banner = nil } } }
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
                    .clipShape(.rect(cornerRadius: 28, style: .continuous))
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
                    Image(systemName: "camera.fill").font(.system(size: 13, weight: .semibold))
                        .frame(width: 34, height: 34).background(theme.fg, in: .circle).foregroundStyle(theme.main)
                        .overlay(Circle().stroke(theme.main, lineWidth: 4))
                        .offset(x: 2, y: 2)
                }
                .padding(6)
                .background(theme.main, in: .circle)
            }
            .buttonStyle(PressScale())
            .accessibilityLabel("Change profile picture")
            .padding(.leading, 10)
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
                    Text(value).font(.ui(size: 15)).foregroundStyle(theme.subtle).lineLimit(1).truncationMode(.middle)
                    Image(systemName: "doc.on.doc").font(.system(size: 13)).foregroundStyle(theme.subtle)
                }
            }
        }
        .buttonStyle(PressRowStyle())
    }

    // MARK: Loading and saving

    private func load() async {
        guard let client = session.client, let me = session.userId else { return }
        async let url = try? client.accountUrl(action: .profile)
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
                try await client.setDisplayName(name: n)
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
        guard let data = try? await item.loadTransferable(type: Data.self), let jpeg = ImageData.jpeg(data, maxSide: 800) else { return toast("Couldn't read that photo", danger: true) }
        do {
            try await client.uploadAvatar(mimeType: "image/jpeg", data: jpeg.data)
            session.avatarURL = try? await client.avatarUrl()
            Haptics.success()
        } catch { Toasts.shared.error(error) }
    }

    private func removeAvatar() async {
        guard let client = session.client else { return }
        busy = "avatar"
        defer { busy = nil }
        do { try await client.removeAvatar(); session.avatarURL = nil } catch { Toasts.shared.error(error) }
    }

    private func setBanner(_ item: PhotosPickerItem) async {
        guard let client = session.client else { return }
        busy = "banner"
        defer { busy = nil }
        guard let data = try? await item.loadTransferable(type: Data.self), let jpeg = ImageData.jpeg(data, maxSide: 1500) else { return toast("Couldn't read that photo", danger: true) }
        do {
            let mxc = try await client.uploadMedia(mimeType: "image/jpeg", data: jpeg.data, progressWatcher: nil)
            await setField(ProfileField.banner, mxc)
            banner = mxc
        } catch { Toasts.shared.error(error) }
    }

    private func setColor(_ hex: String?) {
        let pair = hex.map(Self.legible)
        nameColor = pair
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

/// The theme's colours for your name, with the default and a custom colour.
private struct NameColorRow: View {
    let value: String?
    let busy: Bool
    let pick: (String?) -> Void
    @Environment(\.theme) private var theme
    @State private var custom: Color = .blue

    var body: some View {
        let swatches = Palette.of(theme).filter { $0.id != "ink" && $0.id != "paper" }
        LazyVGrid(columns: Array(repeating: GridItem(.flexible(), spacing: 0), count: 7), spacing: 4) {
            Button { pick(nil) } label: {
                Image(systemName: "nosign").font(.system(size: 16)).foregroundStyle(theme.subtle)
                    .frame(width: 34, height: 34).background(theme.active, in: .circle)
                    .padding(3).overlay(Circle().stroke(value == nil ? theme.fg : .clear, lineWidth: 2))
                    .frame(minWidth: 44, minHeight: 44).contentShape(.rect)
            }
            .buttonStyle(.plain)
            .accessibilityLabel("Default")
            .accessibilityAddTraits(value == nil ? .isSelected : [])
            ForEach(swatches) { s in
                let on = value.map { AccountSettings.legible(s.hex).dark == $0 } ?? false
                Button { pick(s.hex) } label: {
                    Circle().fill(s.color).frame(width: 34, height: 34)
                        .padding(3).overlay(Circle().stroke(on ? theme.fg : .clear, lineWidth: 2))
                        .frame(minWidth: 44, minHeight: 44).contentShape(.rect)
                }
                .buttonStyle(.plain)
                .accessibilityLabel(s.name)
                .accessibilityAddTraits(on ? .isSelected : [])
            }
            ColorPicker("Custom", selection: Binding(get: { custom }, set: { custom = $0; pick($0.hexString) }), supportsOpacity: false)
                .labelsHidden().frame(width: 40, height: 40)
        }
        .padding(14)
        .background(theme.sunken, in: .rect(cornerRadius: 22, style: .continuous))
        .opacity(busy ? 0.6 : 1)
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
