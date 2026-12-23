import AVFoundation
import SwiftUI
import WebKit

struct LumeWebContainer: UIViewRepresentable {
    func makeCoordinator() -> LumeSpeechCoordinator {
        LumeSpeechCoordinator()
    }

    func makeUIView(context: Context) -> WKWebView {
        let config = WKWebViewConfiguration()
        config.allowsInlineMediaPlayback = true
        config.mediaTypesRequiringUserActionForPlayback = []
        config.userContentController.add(context.coordinator, name: "lumeNativeTTS")

        let webView = WKWebView(frame: .zero, configuration: config)
        webView.isOpaque = false
        webView.backgroundColor = UIColor(red: 0.067, green: 0.075, blue: 0.133, alpha: 1.0)
        webView.scrollView.backgroundColor = webView.backgroundColor
        context.coordinator.webView = webView

        if let indexURL = Bundle.main.url(forResource: "index", withExtension: "html", subdirectory: "web") {
            webView.loadFileURL(indexURL, allowingReadAccessTo: indexURL.deletingLastPathComponent())
        }
        return webView
    }

    func updateUIView(_ uiView: WKWebView, context: Context) {}
}

final class LumeSpeechCoordinator: NSObject, WKScriptMessageHandler, AVSpeechSynthesizerDelegate {
    weak var webView: WKWebView?
    private let synthesizer = AVSpeechSynthesizer()
    private var activeGeneration: Int = 0

    override init() {
        super.init()
        synthesizer.delegate = self
        try? AVAudioSession.sharedInstance().setCategory(.playback, mode: .spokenAudio, options: [.duckOthers])
        try? AVAudioSession.sharedInstance().setActive(true)
    }

    func userContentController(_ userContentController: WKUserContentController, didReceive message: WKScriptMessage) {
        guard let body = message.body as? [String: Any],
              let action = body["action"] as? String else { return }

        switch action {
        case "listVoices":
            let allVoices = AVSpeechSynthesisVoice.speechVoices()
            let enVoices = allVoices.filter { $0.language.lowercased().hasPrefix("en") }
            let chosen = enVoices.isEmpty ? allVoices : enVoices
            let voices: [[String: String]] = chosen.map { v in
                let genderStr: String
                switch v.gender {
                case .female: genderStr = "Female"
                case .male: genderStr = "Male"
                default: genderStr = "Voice"
                }
                return ["id": v.identifier, "name": v.name, "lang": v.language, "gender": genderStr]
            }
            if let data = try? JSONSerialization.data(withJSONObject: voices),
               let json = String(data: data, encoding: .utf8) {
                webView?.evaluateJavaScript("window.__onLumeAppleVoices && window.__onLumeAppleVoices(\(json));")
            }

        case "speak":
            let text = (body["text"] as? String) ?? ""
            let voiceId = (body["voice"] as? String) ?? ""
            let rate = Float((body["rate"] as? Double) ?? 1.0)
            let pitch = Float((body["pitch"] as? Double) ?? 1.0)
            let volume = Float((body["volume"] as? Double) ?? 1.0)
            activeGeneration = (body["gen"] as? Int) ?? (activeGeneration + 1)

            if synthesizer.isSpeaking {
                synthesizer.stopSpeaking(at: .immediate)
            }
            guard !text.isEmpty else { return }

            let utterance = AVSpeechUtterance(string: text)
            if !voiceId.isEmpty, voiceId != "default", let v = AVSpeechSynthesisVoice(identifier: voiceId) {
                utterance.voice = v
            } else {
                utterance.voice = AVSpeechSynthesisVoice(language: "en-US")
            }
            utterance.rate = min(AVSpeechUtteranceMaximumSpeechRate, max(AVSpeechUtteranceMinimumSpeechRate, AVSpeechUtteranceDefaultSpeechRate * rate))
            utterance.pitchMultiplier = min(2.0, max(0.5, pitch))
            utterance.volume = min(1.0, max(0.0, volume))
            synthesizer.speak(utterance)

        case "stop":
            activeGeneration += 1
            if synthesizer.isSpeaking {
                synthesizer.stopSpeaking(at: .immediate)
            }

        default:
            break
        }
    }

    func speechSynthesizer(_ synthesizer: AVSpeechSynthesizer, didFinish utterance: AVSpeechUtterance) {
        let gen = activeGeneration
        DispatchQueue.main.async { [weak self] in
            self?.webView?.evaluateJavaScript("window.__onLumeNativeDone && window.__onLumeNativeDone(\(gen));")
        }
    }
}
