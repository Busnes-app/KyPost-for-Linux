import QtQuick

QtObject {
    property string pairingState: "idle"
    property bool isPaired: true
    property string pendingPairOrigin: "https://relay.kypost-demo.local"
    property bool pendingPairInsecure: false
    property bool pendingPairRepins: false
    property bool pendingPairReplacesAccount: false
    property string pairingError: ""
    property bool deviceErased: false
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
    function reset() {}
    property bool removalRefused: false
    function removePairing() { if (!removalRefused) isPaired = false }
    function reconnectToServer() {}
}
