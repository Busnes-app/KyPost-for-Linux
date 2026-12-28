import QtQuick
import "Fixture.js" as F

QtObject {
    property ListModel contactModel: ListModel {}
    property bool isBusy: false
    property string lastError: ""
    property string statusMessage: ""
    property int photoRevision: 0
    property bool empty: false
    function reload() {
        contactModel.clear()
        if (empty) return
        for (var i = 0; i < F.contacts.length; ++i) {
            var c = F.contacts[i]
            contactModel.append({uid: c.uid, rev: "1", fn: c.fn, givenName: c.givenName, familyName: c.familyName,
                                 org: c.org, notes: "", primaryEmail: c.email, primaryPhone: c.phone,
                                 synced: true, photoRef: "", isSelf: false, hasPgpKey: c.key})
        }
    }
    Component.onCompleted: reload()
    function allGroups() { return [] }
    function contactAt(uid) { return F.contact(uid) }
    function createContact() { return "c-new" }
    function updateContact() { return true }
    function deleteContact() { return true }
    function dedupe() {}
    function isSynced() { return true }
    function load() {}
    function sync() {}
    // {name, email} rows; when set, searched like the real controller does:
    // name or address, prefix matches first.
    property var people: null
    function searchContacts(q, limit) {
        if (people) {
            const starts = (p) => p.name.toLowerCase().startsWith(q) || p.email.toLowerCase().startsWith(q)
            const found = people.filter((p) => (p.name + "\n" + p.email).toLowerCase().indexOf(q) >= 0)
            const sorted = found.filter(starts).concat(found.filter((p) => !starts(p)))
            return limit > 0 ? sorted.slice(0, limit) : sorted
        }
        return F.contacts.filter(function (c) { return c.fn.toLowerCase().indexOf(q.toLowerCase()) >= 0 })
                         .map(function (c) { return {name: c.fn, email: c.email} })
    }
    function photoPathFor() { return "" }
    // "good.vcf" previews twelve contacts; anything else is refused.
    property int importsConfirmed: 0
    property int importsDiscarded: 0
    function previewVCardImport(url) {
        if (String(url).indexOf("good.vcf") < 0) return {ok: false, error: "That file isn't a valid vCard."}
        return {ok: true, count: 12, names: ["Ada", "Grace"], more: 10, skipped: 1}
    }
    function confirmVCardImport() { ++importsConfirmed; return true }
    function discardVCardImport() { ++importsDiscarded }
    // Owner decision Q3.
    property int contactsToCarry: 0
    signal carryChanged()
    property var carryAnswers: []
    function answerCarry(bring) { carryAnswers = carryAnswers.concat([bring]); contactsToCarry = 0; return true }
    property int localRemovals: 0
    function removeLocalContacts() { ++localRemovals; return true }
    function unsyncedChangeCount() { return 0 }
}
