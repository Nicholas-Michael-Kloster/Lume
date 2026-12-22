import XCTest
@testable import LumeCore

final class LumeCoreTests: XCTestCase {
    func testLeadInMicroChunkBudget() {
        let longSentence = Array(repeating: "Starlight gathers over the quiet hills while our story begins", count: 8)
            .joined(separator: " ") + "."
        let chunks = LumeSpeechChunker.split(longSentence, firstMaxChars: 120, maxChars: 280)
        XCTAssertGreaterThan(chunks.count, 2)
        XCTAssertLessThanOrEqual(chunks[0].count, 120)
        for chunk in chunks.dropFirst() {
            XCTAssertLessThanOrEqual(chunk.count, 280)
        }
    }

    func testFiveBandEQClampingAndNonFiniteSafety() {
        let profile = LumeEQProfile(warmth: 18.0, body: -25.0, mid: .nan, presence: .infinity, air: 3.5)
        XCTAssertEqual(profile.warmth, 12.0)
        XCTAssertEqual(profile.body, -12.0)
        XCTAssertEqual(profile.mid, 0.0)
        XCTAssertEqual(profile.presence, 0.0)
        XCTAssertEqual(profile.air, 3.5)
    }

    func testEmptyInputReturnsNoChunks() {
        XCTAssertEqual(LumeSpeechChunker.split("   \n\t  "), [])
    }
}
