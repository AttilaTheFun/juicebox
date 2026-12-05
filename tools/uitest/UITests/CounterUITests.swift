import XCTest

final class CounterUITests: XCTestCase {
    func testAddingThree() {
        let app = XCUIApplication()
        app.launch()
        XCTAssertTrue(app.staticTexts["count"].waitForExistence(timeout: 60))
        XCTAssertEqual(app.staticTexts["count"].label, "Count: 0")
        keep(app, "start")
        for _ in 0..<3 { app.buttons["add"].tap() }
        XCTAssertEqual(app.staticTexts["count"].label, "Count: 3")
        keep(app, "after-three-taps")
    }

    private func keep(_ app: XCUIApplication, _ name: String) {
        let shot = XCTAttachment(screenshot: XCUIScreen.main.screenshot())
        shot.name = name
        shot.lifetime = .keepAlways
        add(shot)
    }
}
