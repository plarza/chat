import Foundation
import Security

/// An absent record is the only successful read that means "signed out".
/// Lock state, access failures and corrupt data must preserve the store.
nonisolated enum Keychain {
    struct Locked: Error {}
    struct Failure: LocalizedError {
        let code: OSStatus
        var errorDescription: String? { "Chat couldn’t access the saved account (\(code))." }
    }

    private static func query(_ key: String) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword,
         kSecAttrService as String: "network.aza.chat",
         kSecAttrAccount as String: key]
    }

    private static func check(_ status: OSStatus) throws {
        switch status {
        case errSecSuccess: return
        case errSecInteractionNotAllowed: throw Locked()
        default: throw Failure(code: status)
        }
    }

    static func load<T: Decodable>(_ key: String, as type: T.Type) -> T? {
        try? read(key, as: type)
    }

    static func read<T: Decodable>(_ key: String, as: T.Type) throws -> T? {
        var lookup = query(key)
        lookup[kSecReturnData as String] = true
        lookup[kSecMatchLimit as String] = kSecMatchLimitOne
        var result: CFTypeRef?
        let status = SecItemCopyMatching(lookup as CFDictionary, &result)
        if status == errSecItemNotFound { return nil }
        try check(status)
        guard let data = result as? Data else { throw Failure(code: errSecDecode) }
        return try JSONDecoder().decode(T.self, from: data)
    }

    static func save<T: Encodable>(_ key: String, _ value: T) throws {
        let data = try JSONEncoder().encode(value)
        let item = query(key)
        let fields = [kSecValueData as String: data]
        let status = SecItemUpdate(item as CFDictionary, fields as CFDictionary)
        if status != errSecItemNotFound { return try check(status) }
        var insert = item
        insert[kSecValueData as String] = data
        insert[kSecAttrAccessible as String] = kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly
        let created = SecItemAdd(insert as CFDictionary, nil)
        if created == errSecDuplicateItem {
            try check(SecItemUpdate(item as CFDictionary, fields as CFDictionary))
        } else { try check(created) }
    }

    static func delete(_ key: String) throws {
        let status = SecItemDelete(query(key) as CFDictionary)
        if status != errSecItemNotFound { try check(status) }
    }
}
