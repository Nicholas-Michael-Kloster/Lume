import XCTest
@testable import LumeCoreTests

fileprivate extension LumeCoreTests {
    @available(*, deprecated, message: "Not actually deprecated. Marked as deprecated to allow inclusion of deprecated tests (which test deprecated functionality) without warnings")
    static nonisolated(unsafe) let __allTests__LumeCoreTests = [
        ("testEmptyInputReturnsNoChunks", testEmptyInputReturnsNoChunks),
        ("testFiveBandEQClampingAndNonFiniteSafety", testFiveBandEQClampingAndNonFiniteSafety),
        ("testLeadInMicroChunkBudget", testLeadInMicroChunkBudget)
    ]
}
@available(*, deprecated, message: "Not actually deprecated. Marked as deprecated to allow inclusion of deprecated tests (which test deprecated functionality) without warnings")
func __LumeCoreTests__allTests() -> [XCTestCaseEntry] {
    return [
        testCase(LumeCoreTests.__allTests__LumeCoreTests)
    ]
}