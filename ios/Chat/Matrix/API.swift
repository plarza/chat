import Foundation

/// Client-server API calls the engine has no call for (devices, profile fields, keyword push
/// rules), made through it as the session, as the web app's worker makes them.
nonisolated enum API {
    struct Failure: LocalizedError {
        let status: Int
        let code: String?
        let message: String
        /// The interactive-auth flow the server wants, when it asks for one (401 with a session).
        let challenge: ChatError?
        var uia: [String: Any]? { challenge?.body }
        var errorDescription: String? { message }
    }

    static func call(_ client: EngineClient?, _ method: String, _ path: String, _ body: Any? = nil) async throws -> Any? {
        guard let client else { throw Failure(status: 0, code: nil, message: "Not signed in", challenge: nil) }
        do { return try await client.api(method, path, body) } catch let e as ChatError {
            let obj = e.body
            throw Failure(status: e.status ?? 0, code: e.errcode, message: e.message, challenge: e.status == 401 && obj?["session"] != nil ? e : nil)
        }
    }

    static func path(_ s: String) -> String { s.addingPercentEncoding(withAllowedCharacters: .alphanumerics.union(.init(charactersIn: "-._~"))) ?? s }
}

extension String {
    nonisolated func trimmingSuffix(_ s: String) -> String { hasSuffix(s) ? String(dropLast(s.count)) : self }
}
