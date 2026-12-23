/*
 * AudioUnitFactory -- the extension's principal class. The system instantiates
 * it (NSExtensionPrincipalClass) and calls createAudioUnit(with:) to obtain the
 * Clarus AVSpeechSynthesisProviderAudioUnit.
 */
import AVFoundation

public final class AudioUnitFactory: NSObject, AUAudioUnitFactory {

    public func beginRequest(with context: NSExtensionContext) {}

    @objc public func createAudioUnit(
        with componentDescription: AudioComponentDescription
    ) throws -> AUAudioUnit {
        try ClarusAudioUnit(componentDescription: componentDescription, options: [])
    }
}
