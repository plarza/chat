import Foundation
import Security

/// One JSON value per key in the Keychain, for this device only.
nonisolated enum Keychain {
    private static let service = "network.aza.chat"

    static func load<T: Decodable>(_ key: String, as type: T.Type) -> T? {
        try? read(key, as: type)
    }

    /// The Keychain can't be read yet: the phone hasn't been unlocked since it started.
    struct Locked: Error {}

    /// The value, nil when there's none; throws `Locked` when there may be one that can't be read yet.
    static func read<T: Decodable>(_ key: String, as: T.Type) throws -> T? {
        var query = base(key)
        query[kSecReturnData as String] = true
        query[kSecMatchLimit as String] = kSecMatchLimitOne
        var out: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &out)
        if status == errSecInteractionNotAllowed { throw Locked() }
        guard status == errSecSuccess, let data = out as? Data else { return nil }
        return try? JSONDecoder().decode(T.self, from: data)
    }

    static func save<T: Encodable>(_ key: String, _ value: T) {
        guard let data = try? JSONEncoder().encode(value) else { return }
        let query = base(key)
        let attributes: [String: Any] = [kSecValueData as String: data]
        if SecItemUpdate(query as CFDictionary, attributes as CFDictionary) == errSecItemNotFound {
            var add = query
            add[kSecValueData as String] = data
            add[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
            SecItemAdd(add as CFDictionary, nil)
        }
    }

    static func delete(_ key: String) {
        SecItemDelete(base(key) as CFDictionary)
    }

    private static func base(_ key: String) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword, kSecAttrService as String: service, kSecAttrAccount as String: key]
    }
}
