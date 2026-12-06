import XCTest

/// Signs the app as it was before Chat's own engine (matrix-rust-sdk) in, and waits until it has
/// read an encrypted message: copied into that app's UI tests by tests/takeover.test.ts.
@MainActor
final class SignIn: XCTestCase {
    func testSignsInAndReads() throws {
        let env = ProcessInfo.processInfo.environment
        let app = XCUIApplication()
        app.launchArguments = ["-login.server", try XCTUnwrap(env["TAKEOVER_HS"])]
        app.launch()
        let go = app.buttons["Continue"]
        XCTAssert(go.waitForExistence(timeout: 30), "the sign-in screen")
        go.tap()
        let user = app.textFields["Username"]
        XCTAssert(user.waitForExistence(timeout: 30), "asks for a password")
        user.tap()
        user.typeText(try XCTUnwrap(env["TAKEOVER_USER"]))
        app.secureTextFields["Password"].tap()
        app.secureTextFields["Password"].typeText("bench-password\n")
        XCTAssert(app.buttons["Settings"].waitForExistence(timeout: 90), "signed in")
        // iOS offers to keep the password: not now.
        let notNow = app.buttons["Not Now"]
        if notNow.waitForExistence(timeout: 5) { notNow.tap() }
        // The message the other account sends once this device is there, read with its key.
        let said = app.staticTexts.containing(NSPredicate(format: "label CONTAINS %@", try XCTUnwrap(env["TAKEOVER_BEFORE"]))).firstMatch
        XCTAssert(said.waitForExistence(timeout: 120), "the message sent before the move, decrypted")
    }
}
