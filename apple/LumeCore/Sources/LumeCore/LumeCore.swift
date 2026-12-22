import Foundation

public struct LumeEQProfile: Codable, Equatable, Sendable {
    public var warmth: Double
    public var body: Double
    public var mid: Double
    public var presence: Double
    public var air: Double

    public init(
        warmth: Double = 0.0,
        body: Double = 0.0,
        mid: Double = 0.0,
        presence: Double = 0.0,
        air: Double = 0.0
    ) {
        self.warmth = Self.clampDB(warmth)
        self.body = Self.clampDB(body)
        self.mid = Self.clampDB(mid)
        self.presence = Self.clampDB(presence)
        self.air = Self.clampDB(air)
    }

    public static func clampDB(_ value: Double) -> Double {
        guard value.isFinite else { return 0.0 }
        return min(12.0, max(-12.0, (value * 100.0).rounded() / 100.0))
    }

    public static let zoeVelvet = LumeEQProfile(
        warmth: 2.5, body: -1.5, mid: 0.5, presence: 2.0, air: 3.5
    )
}

public enum LumeSpeechChunker {
    /// Splits arbitrary prose into low-latency sentence chunks where chunk 0 is capped
    /// at `firstMaxChars` (default 120) so playback begins immediately on iPhone, iPad, and Mac.
    public static func split(
        _ text: String,
        firstMaxChars: Int = 120,
        maxChars: Int = 280
    ) -> [String] {
        let trimmed = text.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return [] }

        var rawSentences: [String] = []
        var buffer = ""
        for ch in trimmed {
            buffer.append(ch)
            if ch == "." || ch == "!" || ch == "?" || ch == "\n" {
                let s = buffer.trimmingCharacters(in: .whitespacesAndNewlines)
                if !s.isEmpty { rawSentences.append(s) }
                buffer.removeAll(keepingCapacity: true)
            }
        }
        let tail = buffer.trimmingCharacters(in: .whitespacesAndNewlines)
        if !tail.isEmpty { rawSentences.append(tail) }

        var chunks: [String] = []
        for sentence in rawSentences {
            let budget = chunks.isEmpty ? firstMaxChars : maxChars
            if sentence.count <= budget {
                chunks.append(sentence)
            } else {
                let words = sentence.split(whereSeparator: { $0.isWhitespace }).map(String.init)
                var current = ""
                for word in words {
                    let activeBudget = chunks.isEmpty ? firstMaxChars : maxChars
                    if !current.isEmpty && (current.count + 1 + word.count) > activeBudget {
                        chunks.append(current)
                        current = word
                    } else {
                        current = current.isEmpty ? word : "\(current) \(word)"
                    }
                }
                if !current.isEmpty { chunks.append(current) }
            }
        }
        return chunks
    }
}
