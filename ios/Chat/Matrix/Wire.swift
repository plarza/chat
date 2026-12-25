import Foundation
import os

/// The engine's small states and answers, as JSON (protocol.ts). Lists come as rows (Lists.swift).
nonisolated enum Wire {
    struct Settings: Decodable, Sendable, Equatable {
        struct Privacy: Decodable, Sendable, Equatable {
            let readReceipts: Bool
            let typing: Bool
            let presence: Bool
        }
        let privacy: Privacy
        let reactions: [String]
        let spaceOrder: [String]
        let ignored: [String]
    }

    struct Session: Decodable, Sendable {
        var status: String
        var userId: String?
        var deviceId: String?
        var homeserver: String?
        var displayName: String?
        var avatarUrl: String?
        var sync: String
        var syncing: Bool
        var error: String?
    }

    struct Crypto: Decodable, Sendable, Equatable {
        var verification: String
        var recovery: String
        var backup: String?
        var hasOtherDevices: Bool?
    }

    struct Permissions: Decodable, Sendable {
        var canSend: Bool
        var canRedactOther: Bool
        var canInvite: Bool
        var canKick: Bool
        var canBan: Bool
        var canPin: Bool
        var canChangeName: Bool
        var canChangeTopic: Bool
    }
}

nonisolated enum Log {
    static let engine = Logger(subsystem: "network.aza.chat", category: "engine")
}
