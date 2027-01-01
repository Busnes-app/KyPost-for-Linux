import QtQuick

QtObject {
    property bool busy: false
    property int state: 0
    property string status: ""
    property string verificationCode: ""
    function start() {}
    function cancel() {}
    function checkAgain() {}
    property bool accountKeyRemovable: false
    property string keyRemovalStatus: ""
    property bool canRetryKeyRemoval: false
    property int retries: 0
    property var unpairedCalls: []
    function canRemoveAccountKey() { return accountKeyRemovable }
    property bool keyStaysInGnupg: false
    function accountKeyStaysInGnupg() { return keyStaysInGnupg }
    function unpairing(removeKey) { return true }
    function unpaired(removeKey) { unpairedCalls = unpairedCalls.concat([removeKey]) }
    property var replacingCalls: []
    function replacing(removeKey) { replacingCalls = replacingCalls.concat([removeKey]); return true }
    function retryKeyRemoval() { ++retries }
}
