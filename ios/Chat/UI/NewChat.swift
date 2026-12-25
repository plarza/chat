import SwiftUI

/// A new chat: with one person, or a named one with several.
struct NewChat: View {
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
        var list = found.filter { p in !chosen.contains { $0.id == p.id } }
        // Anyone can be written to by their address, found or not.
        let q = query.trimmingCharacters(in: .whitespaces)
        if q.wholeMatch(of: /@[^\s:]+:[^\s]+/) != nil, !found.contains(where: { $0.id == q }), !chosen.contains(where: { $0.id == q }) { list.insert(Person(id: q, name: shortName(q)), at: 0) }
        return list
    }

    var body: some View {
        NavigationStack {
            List {
                if chosen.count > 1 { Section("Name") { TextField("What it’s about", text: $name) } }
                if !chosen.isEmpty { Section(chosen.count == 1 ? "With" : "With \(chosen.count) people") { ForEach(chosen) { p in row(p, on: true) } } }
                Section {
                    ForEach(people) { p in row(p, on: false) }
                    if looking, people.isEmpty { ProgressView().frame(maxWidth: .infinity) }
                    else if people.isEmpty, chosen.isEmpty { Text(query.isEmpty ? "Search for someone by name or address." : "Nobody found").foregroundStyle(theme.subtle) }
                }
            }
            .searchable(text: $query, prompt: "Name or @address")
            .textInputAutocapitalization(.never).autocorrectionDisabled()
            .navigationTitle("New chat")
            .navigationBarTitleDisplayMode(.inline)
            .toolbar {
                ToolbarItem(placement: .cancellationAction) { Button(role: .close) { dismiss() } }
                ToolbarItem(placement: .confirmationAction) {
                    if busy { ProgressView() } else { Button("Start", action: start).disabled(chosen.isEmpty) }
                }
            }
        }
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
                Image(systemName: on ? "checkmark.circle.fill" : "circle").foregroundStyle(on ? theme.accent : theme.subtle)
            }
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
