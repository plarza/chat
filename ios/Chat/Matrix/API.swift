import Foundation
import MatrixRustSDK

/// Client-server API calls the SDK doesn't wrap (devices, profile fields, keyword push rules),
/// made with the session's own token, as the web app's worker makes them.
nonisolated enum API {
    struct Failure: LocalizedError {
        let status: Int
        let code: String?
        let message: String
        /// The interactive-auth flow the server wants, when it asks for one (401 with a session).
        let uia: [String: Any]?
        var errorDescription: String? { message }
    }

    static func call(_ client: Client?, _ method: String, _ path: String, _ body: Any? = nil) async throws -> Any? {
        guard let client, let session = try? client.session() else { throw Failure(status: 0, code: nil, message: "Not signed in", uia: nil) }
        guard let url = URL(string: client.homeserver().trimmingSuffix("/") + path) else { throw Failure(status: 0, code: nil, message: "Bad URL", uia: nil) }
        var req = URLRequest(url: url)
        req.httpMethod = method
        // What the server has now, never a remembered answer.
        req.cachePolicy = .reloadIgnoringLocalCacheData
        req.setValue("Bearer \(session.accessToken)", forHTTPHeaderField: "Authorization")
        if let body {
            req.setValue("application/json", forHTTPHeaderField: "Content-Type")
            req.httpBody = try JSONSerialization.data(withJSONObject: body)
        }
        let (data, response) = try await URLSession.shared.data(for: req)
        let status = (response as? HTTPURLResponse)?.statusCode ?? 0
        let json = data.isEmpty ? nil : try? JSONSerialization.jsonObject(with: data)
        guard (200..<300).contains(status) else {
            let obj = json as? [String: Any]
            throw Failure(status: status, code: obj?["errcode"] as? String,
                          message: obj?["error"] as? String ?? HTTPURLResponse.localizedString(forStatusCode: status).capitalized,
                          uia: status == 401 && obj?["session"] != nil ? obj : nil)
        }
        return json
    }

    static func path(_ s: String) -> String { s.addingPercentEncoding(withAllowedCharacters: .alphanumerics.union(.init(charactersIn: "-._~"))) ?? s }
}

extension String {
    nonisolated func trimmingSuffix(_ s: String) -> String { hasSuffix(s) ? String(dropLast(s.count)) : self }
}
