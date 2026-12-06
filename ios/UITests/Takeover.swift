import XCTest

/// The app opening a sign-in made by the app before it (on matrix-rust-sdk): the same device,
/// its keys read from the old store. tests/takeover.test.ts signs the old app in first; run alone
/// this skips.
///
///   TEST_RUNNER_TAKEOVER_BEFORE   a message the old app read, which must still read
///   TEST_RUNNER_TAKEOVER_AFTER    a message sent after the move, which must read too
@MainActor
final class Takeover: XCTestCase {
    func testTakesOverTheSignIn() throws {
        let env = ProcessInfo.processInfo.environment
        guard let before = env["TAKEOVER_BEFORE"], let after = env["TAKEOVER_AFTER"] else { throw XCTSkip("tests/takeover.test.ts runs it") }
        let app = XCUIApplication()
        app.launch()
        XCTAssert(app.buttons["Settings"].waitForExistence(timeout: 90), "still signed in")
        let chat = app.buttons.containing(NSPredicate(format: "label CONTAINS %@", "Takeover")).firstMatch
        XCTAssert(chat.waitForExistence(timeout: 60), "the chat")
        chat.tap()
        let old = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", before)).firstMatch
        XCTAssert(old.waitForExistence(timeout: 60), "the message the old app read, still read")
        let new = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", after)).firstMatch
        XCTAssert(new.waitForExistence(timeout: 120), "a message sent after the move, decrypted")
    }
}
