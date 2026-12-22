#include "domain/TrackedWipe.h"

#include "pgp/GoPgpBackend.h"
#include "security/WipeTripwire.h"

TrackedWipe::TrackedWipe(WipeTripwire& tripwire, LocalDataWipe& wipe) : m_tripwire(tripwire), m_wipe(wipe)
{
}

TrackedWipe::Outcome TrackedWipe::wipeEverything()
{
    Outcome outcome;

    // Armed FIRST, before a single byte is erased. Arming afterwards would
    // leave the interruption this exists to catch -- power loss part-way
    // through -- recorded nowhere, because the code that would record it is
    // exactly the code that did not run.
    outcome.tripwireArmed = m_tripwire.arm();

    outcome.result = m_wipe.wipeEverything();

    // Disarmed only on a wipe that reported EVERY component erased. A
    // partial wipe keeps the marker, so the next launch tries again rather
    // than coming up clean-looking on top of whatever survived.
    if (outcome.result.complete())
        outcome.tripwireDisarmed = m_tripwire.disarm();
    else
        outcome.tripwireDisarmed = false;

    return outcome;
}

TrackedWipe::RecoveryOutcome TrackedWipe::recoverIfInterrupted()
{
    RecoveryOutcome outcome;
    if (!m_tripwire.isArmed() && m_wipe.clearLateKeys())
        return outcome; // nothing was ever left half-done

    outcome.wasInterrupted = true;

    // Deliberately NOT re-armed first: the marker is already there, which is
    // the state arm() would produce anyway, and a failed re-arm would then
    // be indistinguishable from success. Without the marker, a late key is what
    // stays, and SettingsStore::deviceErased() brings the next launch back here.
    outcome.result = m_wipe.wipeEverything();
    outcome.nowErased = outcome.result.complete();
    if (outcome.nowErased) {
        m_tripwire.disarm();
        // This session goes on, so it may enroll again. Not after an unfinished
        // recovery: the next launch would delete that key.
        allowGoPgpKeys();
    }

    return outcome;
}
