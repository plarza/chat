import SwiftUI

/// Picks people: for a new chat with one of them, or a named one with several, or to come into a chat there is.
struct NewChat: View {
    /// The chat they're asked into, and who is in it.
    var room: String?
    var here: Set<String> = []
    @Environment(AppModel.self) private var model
    @Environment(\.theme) private var theme
    @Environment(\.dismiss) private var dismiss
    @State private var query = ""
    @State private var found: [Person] = []
    @State private var chosen: [Person] = []
    @State private var name = ""
    @State private var busy = false
    @State private var looking = false

    struct Person: Identifiable, Hashable { let id: String; var name: String; var avatar: String? }

    private var people: [Person] {
        var list = found.filter { p in !chosen.contains { $0.id == p.id } && !here.contains(p.id) }
        // Anyone can be written to by their address, found or not.
        let q = query.trimmingCharacters(in: .whitespaces)
        if q.wholeMatch(of: /@[^\s:]+:[^\s]+/) != nil, !found.contains(where: { $0.id == q }), !chosen.contains(where: { $0.id == q }), !here.contains(q) { list.insert(Person(id: q, name: shortName(q)), at: 0) }
        return list
    }

    var body: some View {
        NavigationStack {
            SettingsPage(title: room == nil ? "New chat" : "Add people") {
                if room == nil, chosen.count > 1 { SettingsGroup("Name") { FieldBox(placeholder: "Optional", text: $name) } }
                if !chosen.isEmpty { SettingsGroup(room != nil ? "Adding" : chosen.count == 1 ? "With" : "With \(chosen.count) people") { ForEach(chosen) { p in row(p, on: true) } } }
                if !people.isEmpty { SettingsGroup { ForEach(people) { p in row(p, on: false) } } }
                else if looking { SettingsCard(surface: false) { ProgressView().frame(maxWidth: .infinity) } }
                else if chosen.isEmpty || !query.isEmpty {
                    SettingsCard(surface: false) { EmptyState(icon: query.isEmpty ? "users" : "search", title: !query.isEmpty ? "Nobody found" : room == nil ? "Who with?" : "Who to add?", detail: query.isEmpty ? "Search by name or @address." : nil).frame(maxWidth: .infinity) }
                }
            }
            .searchable(text: $query, placement: .navigationBarDrawer(displayMode: .always), prompt: "Name or @address")
            .textInputAutocapitalization(.never).autocorrectionDisabled()
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button(role: .close) { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    if busy { ProgressView() } else { Button(action: start) { Text(room == nil ? "Start" : "Add").foregroundStyle(chosen.isEmpty ? theme.subtle : theme.fg) }.disabled(chosen.isEmpty) }
                }
            }
        }
        .tint(theme.fg)
        .toasts()
        .task(id: query) {
            let term = query.trimmingCharacters(in: .whitespaces)
            guard !term.isEmpty, let client = model.session.client else { found = []; return }
            looking = true
            defer { looking = false }
            do { try await Task.sleep(for: .milliseconds(256)) } catch { return }
            guard let changes = try? await client.list("searchUsers", ["term": term, "limit": 32]), !Task.isCancelled else { return }
            found = changes.first?.rows.map { Person(id: $0.string(0), name: $0.optionalString(1) ?? shortName($0.string(0)), avatar: $0.optionalString(2)) }.filter { $0.id != client.userId } ?? []
        }
    }

    private func row(_ p: Person, on: Bool) -> some View {
        Button {
            withAnimation(.snappy(duration: 0.2)) { if on { chosen.removeAll { $0.id == p.id } } else { chosen.append(p) } }
            Haptics.selection()
        } label: {
            HStack(spacing: 12) {
                Avatar(url: p.avatar, name: p.name, id: p.id, size: 36)
                VStack(alignment: .leading, spacing: 1) {
                    Text(p.name).font(.ui(size: 16, weight: .medium)).lineLimit(1)
                    Text(p.id).font(.ui(size: 13)).foregroundStyle(theme.subtle).lineLimit(1).truncationMode(.middle)
                }
                Spacer(minLength: 8)
                Image(systemName: on ? "checkmark.circle.fill" : "circle").font(.system(size: 20)).foregroundStyle(on ? theme.accent : theme.subtle)
            }
            .frame(minHeight: 50)
            .contentShape(.rect)
        }
        .buttonStyle(.plain)
        .accessibilityAddTraits(on ? .isSelected : [])
    }

    private func start() {
        guard let client = model.session.client, let first = chosen.first else { return }
        busy = true
        Task {
            defer { busy = false }
            do {
                if let room {
                    for p in chosen { try await client.call("invite", ["roomId": room, "userId": p.id]) }
                    Haptics.success()
                    toast(chosen.count == 1 ? "Invited \(first.name)" : "Invited \(chosen.count) people")
                    dismiss()
                    return
                }
                let alone = chosen.count == 1
                // The chat you already have with someone, rather than a second one.
                if alone, let room = try await client.call("dmRoom", first.id) as? String { dismiss(); model.open(room); return }
                var args: [String: Any] = ["isPublic": false, "encrypted": true, "invite": chosen.map(\.id), "isDm": alone]
                let title = name.trimmingCharacters(in: .whitespaces)
                if !alone, !title.isEmpty { args["name"] = title }
                guard let room = try await client.call("createRoom", args) as? String else { return }
                Haptics.success()
                dismiss()
                model.open(room)
            } catch { Toasts.shared.error(error) }
        }
    }
}
