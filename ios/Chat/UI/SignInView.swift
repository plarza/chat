import AuthenticationServices
import SwiftUI

struct SignInView: View {
    @Environment(Session.self) private var session
    @Environment(\.theme) private var theme
    @AppStorage("login.server") private var server = Session.defaultServer
    @State private var error: String?
    @State private var busy = false
    /// The server only takes a password (no OAuth): ask for one.
    @State private var needsPassword = false
    @State private var user = ""
    @State private var password = ""
    @FocusState private var focus: Field?
    private enum Field { case server, user, password }

    var body: some View {
        // Scrolls only when it doesn't fit (big text, the keyboard up); otherwise it's centred.
        GeometryReader { g in
            ScrollView {
                content.frame(minHeight: g.size.height)
            }
            .scrollBounceBehavior(.basedOnSize)
            .scrollDismissesKeyboard(.interactively)
        }
        .animation(.snappy(duration: 0.25), value: error)
        .onChange(of: error) { _, e in if let e { AccessibilityNotification.Announcement(e).post(); Haptics.error() } }
    }

    private var content: some View {
        VStack(spacing: 0) {
            Spacer()
            Image("Icons/Chunky")
                .resizable()
                .frame(width: 88, height: 88)
                .accessibilityHidden(true)
                .clipShape(.rect(cornerRadius: Spacing.iconCorner(88), style: .continuous))
                .shadow(color: .black.opacity(0.12), radius: 16, y: 6)
            Text("Chat")
                .font(.ui(size: 30, weight: .bold))
                .accessibilityAddTraits(.isHeader)
                .tracking(-0.6)
                .padding(.top, 20)
            Spacer()
            VStack(spacing: 10) {
                HStack(spacing: 10) {
                    Image(icon: "server").font(.system(size: 15)).foregroundStyle(theme.subtle).frame(width: 18)
                    TextField("Server", text: $server, prompt: Text("Server").foregroundStyle(theme.subtle))
                        .font(.ui(size: 16))
                        .textInputAutocapitalization(.never)
                        .autocorrectionDisabled()
                        .keyboardType(.URL)
                        .frame(minHeight: 44)
                        .submitLabel(.go)
                        .onSubmit(signIn)
                        .disabled(busy)
                        .onChange(of: server) {
                            needsPassword = false
                            user = ""
                            password = ""
                            error = nil
                        }
                        .focused($focus, equals: .server)
                }
                .padding(.horizontal, 18)
                .frame(minHeight: 50)
                .background(theme.sunken, in: .capsule)
                // The whole pill is the field: the text's own line was a 19pt target.
                .contentShape(.capsule)
                .onTapGesture { focus = .server }

                if needsPassword {
                    field("user", "Username", $user, secure: false)
                        .focused($focus, equals: .user)
                        .onTapGesture { focus = .user }
                        .submitLabel(.next)
                        .onSubmit { focus = .password }
                    field("key", "Password", $password, secure: true)
                        .focused($focus, equals: .password)
                        .onTapGesture { focus = .password }
                        .submitLabel(.go)
                        .onSubmit(signIn)
                }
                Button(action: signIn) {
                    ZStack {
                        Text(needsPassword ? "Sign in" : "Continue").opacity(busy ? 0 : 1)
                        if busy { ProgressView().tint(theme.accentFg) }
                    }
                    .frame(maxWidth: .infinity)
                }
                .buttonStyle(PillButton(prominent: true))
                .disabled(busy || server.trimmingCharacters(in: .whitespaces).isEmpty || (needsPassword && (user.isEmpty || password.isEmpty)))

                if let error {
                    Text(error).font(.ui(size: 13)).foregroundStyle(theme.danger).multilineTextAlignment(.center).padding(.top, 4)
                }
            }
            .padding(.horizontal, 24)
            .padding(.bottom, 24)
        }
        .frame(maxWidth: 440)
        .frame(maxWidth: .infinity)
    }

    private func field(_ icon: String, _ title: String, _ text: Binding<String>, secure: Bool) -> some View {
        HStack(spacing: 10) {
            Image(icon: icon).font(.system(size: 15)).foregroundStyle(theme.subtle).frame(width: 18)
            Group {
                if secure { SecureField(title, text: text, prompt: Text(title).foregroundStyle(theme.subtle)).textContentType(.password) }
                else { TextField(title, text: text, prompt: Text(title).foregroundStyle(theme.subtle)).textContentType(.username) }
            }
            .font(.ui(size: 16))
            .textInputAutocapitalization(.never)
            .autocorrectionDisabled()
            .frame(minHeight: 44)
        }
        .padding(.horizontal, 18)
        .frame(minHeight: 50)
        .background(theme.sunken, in: .capsule)
        .contentShape(.capsule)
    }

    private func signIn() {
        guard !busy, !server.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty,
              !needsPassword || (!user.isEmpty && !password.isEmpty) else { return }
        busy = true
        error = nil
        Task {
            defer { busy = false }
            do {
                if needsPassword {
                    try await session.signInPassword(user: user, password: password)
                    return
                }
                let selected = server
                let ways = try await session.discover(server: selected)
                guard selected == server else { return }
                if ways.oauth {
                    guard let anchor = UIApplication.shared.connectedScenes.compactMap({ $0 as? UIWindowScene })
                        .first(where: { $0.activationState == .foregroundActive })?.keyWindow else {
                        error = "Return to Chat to finish signing in."
                        return
                    }
                    try await session.signInOAuth(anchor: anchor)
                } else if ways.password {
                    withAnimation(.snappy) { needsPassword = true }
                    focus = .user
                } else {
                    error = "\(server) has no sign-in this app supports"
                }
            } catch let e as ASWebAuthenticationSessionError where e.code == .canceledLogin {
            } catch is CancellationError {
            } catch {
                self.error = Toasts.describe(error)
            }
        }
    }
}
