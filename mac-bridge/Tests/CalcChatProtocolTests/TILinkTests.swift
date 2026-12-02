import CalcChatProtocol
import Foundation
import XCTest

final class TILinkTests: XCTestCase {
    func testParsesTheRealCalcChatProgram() throws {
        let url = URL(fileURLWithPath: #filePath)
            .deletingLastPathComponent().appendingPathComponent("../../../calculator-ce/bin/CALCHAT.8xp")
        guard let data = try? Data(contentsOf: url) else { throw XCTSkip("build calculator-ce first") }
        let vars = try TIVariable.parse(data)
        XCTAssertEqual(vars.count, 1)
        XCTAssertEqual(vars[0].displayName, "CALCHAT")
        XCTAssertTrue(vars[0].type == 0x05 || vars[0].type == 0x06)
        XCTAssertGreaterThan(vars[0].data.count, 1000)
    }

    func testRejectsBadFiles() {
        XCTAssertThrowsError(try TIVariable.parse(Data("hello".utf8)))
        var junk = [UInt8]("**TI83F*".utf8) + [0x1A, 0x0A, 0] + [UInt8](repeating: 0, count: 42) + [10, 0]
        junk += [UInt8](repeating: 1, count: 10) + [0, 0]              // wrong checksum
        XCTAssertThrowsError(try TIVariable.parse(Data(junk)))
    }
}
