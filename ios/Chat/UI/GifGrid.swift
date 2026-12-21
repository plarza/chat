import SwiftUI

/// The emoji picker's GIF tab, under its search field: Discord's tiles (Trending, then its
/// categories) until something is typed, then results in two columns.
struct GifGrid: View {
    /// What's typed, trimmed.
    let query: String
    @Binding var trending: Bool
    let onCategory: (String) -> Void
    let onPick: (Gifs.Gif) -> Void

    @Environment(\.theme) private var theme
    @State private var tiles: (categories: [Gifs.Category], preview: Gifs.Gif?)?
    @State private var results: [Gifs.Gif]?
    /// What `results` answer: a query, or the trending list.
    @State private var answered: String?
    @State private var homeError: String?
    @State private var searchError: String?
    @State private var attempt = 0

    // The tiles change slowly: fetched once while the app runs, again after a failure.
    @MainActor private static var home: (categories: [Gifs.Category], preview: Gifs.Gif?)?

    private var wanted: String? { !query.isEmpty ? "q:\(query)" : trending ? "trending" : nil }

    var body: some View {
        ScrollView {
            content.padding(.horizontal, Spacing.margin).padding(.top, 8).padding(.bottom, 20)
        }
        .scrollDismissesKeyboard(.immediately)
        .task(id: attempt) {
            homeError = nil
            if let home = Self.home { tiles = home; return }
            do {
                let t = try await Gifs.trending()
                guard !Task.isCancelled else { return }
                Self.home = t
                tiles = t
            } catch where !Task.isCancelled { homeError = error.localizedDescription } catch {}
        }
        .task(id: "\(wanted ?? "")#\(attempt)") {
            searchError = nil
            guard let key = wanted else { return }
            // Typing waits for a pause; a tile answers at once.
            if key != "trending", answered != nil { try? await Task.sleep(for: Gifs.debounce) }
            guard !Task.isCancelled else { return }
            do {
                let r = key == "trending" ? try await Gifs.trendingGifs() : try await Gifs.search(String(key.dropFirst(2)))
                guard !Task.isCancelled else { return }
                results = r
                answered = key
            } catch where !Task.isCancelled {
                results = nil
                answered = nil
                searchError = error.localizedDescription
            } catch {}
        }
    }

    @ViewBuilder private var content: some View {
        if let error = wanted == nil ? homeError : searchError {
            VStack(spacing: 12) {
                Text(error).font(.ui(size: 15)).foregroundStyle(theme.subtle).multilineTextAlignment(.center)
                Button("Retry") { attempt += 1 }.buttonStyle(.glass)
            }
            .frame(maxWidth: .infinity).padding(.top, 48)
        } else if wanted != nil {
            // The last answer stays up while the next one loads, so the grid never empties between them.
            if let results, results.isEmpty, answered == wanted {
                EmptyState(icon: "search-x", title: "No GIFs found")
            } else if let results {
                HStack(alignment: .top, spacing: 8) {
                    ForEach(Array(Gifs.columns(results).enumerated()), id: \.offset) { _, col in
                        LazyVStack(spacing: 8) {
                            ForEach(col) { g in
                                Button { onPick(g) } label: {
                                    RemoteGif(url: g.webp) { theme.sunken }
                                        .aspectRatio(CGFloat(g.width) / CGFloat(g.height), contentMode: .fit)
                                        .clipShape(.rect(cornerRadius: 12, style: .continuous))
                                        .contentShape(.rect)
                                }
                                .buttonStyle(GifPress())
                                .accessibilityLabel(g.title)
                            }
                        }
                    }
                }
            } else {
                ProgressView().frame(maxWidth: .infinity).padding(.top, 48)
            }
        } else if let tiles {
            LazyVGrid(columns: [GridItem(.flexible(), spacing: 8), GridItem(.flexible(), spacing: 8)], spacing: 8) {
                if let preview = tiles.preview { tile("Trending GIFs", preview.webp) { trending = true } }
                ForEach(tiles.categories) { c in tile(c.name.capitalized, c.src) { onCategory(c.name) } }
            }
        } else {
            ProgressView().frame(maxWidth: .infinity).padding(.top, 48)
        }
    }

    private func tile(_ name: String, _ src: URL, action: @escaping () -> Void) -> some View {
        Button(action: action) {
            RemoteGif(url: src) { theme.sunken }
                .frame(maxWidth: .infinity).frame(height: 96)
                .overlay(Color.black.opacity(0.42))
                .overlay { Text(name).font(.ui(size: 15, weight: .semibold)).foregroundStyle(.white).lineLimit(1).padding(.horizontal, 8) }
                .clipShape(.rect(cornerRadius: 12, style: .continuous))
                .contentShape(.rect)
        }
        .buttonStyle(GifPress())
    }
}

private struct GifPress: ButtonStyle {
    func makeBody(configuration: Configuration) -> some View {
        configuration.label
            .scaleEffect(configuration.isPressed ? 0.97 : 1)
            .animation(.spring(duration: 0.2), value: configuration.isPressed)
    }
}
