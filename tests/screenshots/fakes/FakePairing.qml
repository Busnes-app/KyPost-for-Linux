import QtQuick

QtObject {
    property string pairingState: "idle"
    property bool isPaired: true
    property string pendingPairOrigin: "https://relay.kypost-demo.local"
    property bool pendingPairInsecure: false
    property bool pendingPairRepins: false
    property string pairingError: ""
    property string deviceId: "linux-7f3a2c"
    property string deliveryMode: "push"
    property string transport: "UnifiedPush"
    property bool distributorActive: true
    property bool pushEncrypted: true
    property string pushServerHost: "ntfy.kypost-demo.local"
    property string pairedServerHost: "relay.kypost-demo.local"
    property bool certificateMismatch: false
    property string expectedCertificateFingerprint: "AA:BB"
    property string observedCertificateFingerprint: "CC:DD"
    property bool reregistrationRejected: false
    property string approvalCode: "048213"
    property string approvalServer: "https://relay.kypost-demo.local"
    signal pairingChanged()
    signal pairedFromLink()
    function confirmPendingPair() {}
    function cancelPendingPair() { pairingState = "idle" }
    function cancelApproval() { pairingState = "idle" }
    function pairFromDeepLink() {}
    function pairFromPastedLink() {}
    // Two answers are enough for a picture; ServerAddress.h has the rules.
    function selfHostedServer(typed) {
        if (typed.indexOf("krotri.app") !== -1)
            return {origin: "", page: "", error: "This address signs in with Krotri Account. Use Krotri Account instead."}
        return {origin: "https://" + typed, page: "", error: ""}
    }
    function reset() {}
    function removePairing() {}
    function reconnectToServer() {}
}
