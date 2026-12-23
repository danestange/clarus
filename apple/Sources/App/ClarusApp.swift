/*
 * ClarusApp -- the host app for the Clarus system voices.
 *
 * The voices live in the embedded extension (ClarusVoice.appex); macOS and iOS
 * only pick third-party speech providers up from an installed app. This app
 * previews the voices and edits the shared settings the extension reads.
 */
import SwiftUI

@main
struct ClarusApp: App {
    var body: some Scene {
        WindowGroup {
            ContentView()
        }
    }
}
