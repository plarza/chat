import SwiftUI

/// Where you're signed in, as the web app's Sessions section: rename one, or sign it out.
struct SessionsSettings: View {
    struct Device: Identifiable, Equatable {
        let id: String
        var name: String?
        var ip: String?
        var lastSeen: Date?
    }

    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @Environment(\.openURL) private var openURL

    @State private var devices: [Device]?
    @State private var renaming: Device?
    @State private var newName = ""
    @State private var confirm: [String]?
    @State private var needsPassword: [String]?
    @State private var password = ""
    @State private var busy = false

    private var me: String? { try? session.client?.deviceId() }
    private var current: Device? { devices?.first { $0.id == me } }
    private var others: [Device] {
        (devices ?? []).filter { $0.id != me }.sorted { ($0.lastSeen ?? .distantPast) > ($1.lastSeen ?? .distantPast) }
    }

    var body: some View {
        SettingsPage(title: "Sessions") {
            SectionLabel("This session")
            SettingsGroup {
                if let current { row(current, isMe: true) } else { SettingsRow("Loading…") { ProgressView() } }
            }

            if !others.isEmpty {
                SectionLabel("Other sessions · \(others.count)")
                SettingsGroup {
                    ForEach(others) { d in row(d, isMe: false) }
                }
                SettingsGroup {
                    ActionRow(title: others.count == 1 ? "Sign out the other session" : "Sign out all other sessions",
                              icon: "rectangle.portrait.and.arrow.right", danger: true, busy: busy) { confirm = others.map(\.id) }
                }
                .padding(.top, 20)
            } else if devices != nil {
                SectionFooter("You’re not signed in anywhere else.").padding(.top, 8)
            }
        }
        .refreshable { await load() }
        .task { await load() }
        .alert("Rename session", isPresented: Binding(get: { renaming != nil }, set: { if !$0 { renaming = nil } })) {
            TextField("Name", text: $newName)
            Button("Cancel", role: .cancel) { renaming = nil }
            Button("Save") { if let d = renaming { rename(d) } }
        }
        .confirmationDialog(confirm?.count == 1 ? "Sign out this session?" : "Sign out \(confirm?.count ?? 0) sessions?",
                            isPresented: Binding(get: { confirm != nil }, set: { if !$0 { confirm = nil } }), titleVisibility: .visible) {
            Button("Sign out", role: .destructive) { if let ids = confirm { Task { await signOut(ids) } } }
        } message: { Text("They’ll need to sign in again, and verify to read encrypted messages.") }
        .alert("Confirm with your password", isPresented: Binding(get: { needsPassword != nil }, set: { if !$0 { needsPassword = nil } })) {
            SecureField("Password", text: $password)
            Button("Cancel", role: .cancel) { needsPassword = nil; password = "" }
            Button("Sign out", role: .destructive) { if let ids = needsPassword { Task { await signOut(ids, password: password) } } }
        }
    }

    private func row(_ d: Device, isMe: Bool) -> some View {
        HStack(spacing: 12) {
            Image(systemName: Self.icon(d.name))
                .font(.system(size: 17, weight: .medium)).foregroundStyle(theme.muted)
                .frame(width: 38, height: 38).background(theme.raised, in: .rect(cornerRadius: 11, style: .continuous))
            VStack(alignment: .leading, spacing: 2) {
                Text(d.name ?? d.id).font(.ui(size: 16)).lineLimit(1)
                Group {
                    if isMe {
                        Text(session.verified == true ? "Verified" : "Not verified").foregroundStyle(session.verified == true ? theme.success : theme.warning)
                            + Text(" · \(d.id)")
                    } else {
                        Text(detail(d))
                    }
                }
                .font(.ui(size: 13)).foregroundStyle(theme.subtle).lineLimit(1)
            }
            Spacer(minLength: 8)
            Menu {
                Button("Rename", systemImage: "pencil") { newName = d.name ?? ""; renaming = d }
                if !isMe { Button("Sign out", systemImage: "rectangle.portrait.and.arrow.right", role: .destructive) { confirm = [d.id] } }
            } label: {
                Image(systemName: "ellipsis").font(.system(size: 16, weight: .semibold)).foregroundStyle(theme.subtle)
                    .frame(width: 44, height: 44).contentShape(.rect)
            }
            .accessibilityLabel("Options for \(d.name ?? d.id)")
        }
        .padding(.leading, 14).padding(.trailing, 6)
        .frame(minHeight: 64)
        .containerValue(\.rowTextInset, 64)
    }

    private func detail(_ d: Device) -> String {
        [d.lastSeen.map { "Active \($0.formatted(.relative(presentation: .named)))" }, d.ip].compactMap { $0 }.joined(separator: " · ").ifEmpty(d.id)
    }

    private static func icon(_ name: String?) -> String {
        let n = (name ?? "").lowercased()
        if n.contains("iphone") || n.contains("ios") || n.contains("android") || n.contains("mobile") { return "iphone" }
        if n.contains("ipad") || n.contains("tablet") { return "ipad" }
        if n.contains("mac") || n.contains("windows") || n.contains("linux") || n.contains("desktop") { return "laptopcomputer" }
        return "globe"
    }

    private func load() async {
        do {
            let r = try await API.call(session.client, "GET", "/_matrix/client/v3/devices") as? [String: Any]
            devices = (r?["devices"] as? [[String: Any]] ?? []).compactMap { d in
                guard let id = d["device_id"] as? String else { return nil }
                return Device(id: id, name: (d["display_name"] as? String).flatMap { $0.isEmpty ? nil : $0 }, ip: d["last_seen_ip"] as? String,
                              lastSeen: (d["last_seen_ts"] as? Double).map { Date(timeIntervalSince1970: $0 / 1000) })
            }
        } catch { Toasts.shared.error(error) }
    }

    private func rename(_ d: Device) {
        let name = newName.trimmingCharacters(in: .whitespaces)
        renaming = nil
        guard !name.isEmpty, name != d.name else { return }
        if let i = devices?.firstIndex(of: d) { devices?[i].name = name }
        Task {
            do { _ = try await API.call(session.client, "PUT", "/_matrix/client/v3/devices/\(API.path(d.id))", ["display_name": name]) }
            catch { Toasts.shared.error(error); await load() }
        }
    }

    /// Signing out other sessions needs interactive auth: a password where the server allows it,
    /// otherwise the account page.
    private func signOut(_ ids: [String], password: String? = nil) async {
        confirm = nil
        needsPassword = nil
        busy = true
        defer { busy = false; self.password = "" }
        var body: [String: Any] = ["devices": ids]
        do {
            if let password, let me = session.userId {
                // The session the server handed out on the first try.
                do { _ = try await API.call(session.client, "POST", "/_matrix/client/v3/delete_devices", body) } catch let f as API.Failure where f.uia != nil {
                    body["auth"] = ["type": "m.login.password", "session": f.uia?["session"] ?? "", "identifier": ["type": "m.id.user", "user": me], "password": password]
                }
                if body["auth"] != nil { _ = try await API.call(session.client, "POST", "/_matrix/client/v3/delete_devices", body) }
            } else {
                _ = try await API.call(session.client, "POST", "/_matrix/client/v3/delete_devices", body)
            }
            Haptics.success()
            toast(ids.count == 1 ? "Signed out" : "Signed out \(ids.count) sessions")
            await load()
        } catch let f as API.Failure where f.uia != nil {
            let flows = f.uia?["flows"] as? [[String: Any]] ?? []
            if flows.contains(where: { ($0["stages"] as? [String]) == ["m.login.password"] }) {
                needsPassword = ids
            } else if let url = try? await session.client?.accountUrl(action: ids.count == 1 ? .deviceDelete(deviceId: ids[0]) : .devicesList), let u = URL(string: url) {
                openURL(u)
            } else {
                toast("Your server doesn’t allow this here", danger: true)
            }
        } catch {
            Toasts.shared.error(error)
        }
    }
}

extension String {
    func ifEmpty(_ other: String) -> String { isEmpty ? other : self }
}
