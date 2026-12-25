import AzaStoreRows
import Foundation

// The engine's lists, read from its rows (sdk/src/rows.rs says how they're made). One place knows
// the columns: this one here, src/lib/client/rows.ts in the browser.

nonisolated extension Row {
    /// Short names without line breaks, together in one cell.
    func names(_ column: Int) -> [String] {
        isNull(column) ? [] : string(column).split(separator: "\n").map(String.init)
    }

    /// A list inside the row.
    func list<T>(_ column: Int, _ make: (Row) -> T) -> [T] {
        withBytes(column) { bytes in
            Rows(base: bytes.baseAddress, count: bytes.count, owner: nil).map(make)
        }
    }

    func has(_ column: Int, bit: Int) -> Bool { int(column) & (1 << bit) != 0 }
    func date(_ column: Int) -> Date { Date(timeIntervalSince1970: TimeInterval(int(column)) / 1000) }
}
