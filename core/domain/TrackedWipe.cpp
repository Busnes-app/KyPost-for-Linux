#include "domain/TrackedWipe.h"

#include "pgp/GoPgpBackend.h"
#include "security/WipeTripwire.h"
#include "stores/StoreGate.h"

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

TrackedWipe::RecoveryOutcome TrackedWipe::recoverIfInterrupted(bool owed)
{
    RecoveryOutcome outcome;
    if (!owed && !m_tripwire.isArmed() && !goPgpEraseOwed() && !m_wipe.eraseUnfinished() && m_wipe.clearLateKeys()) {
        allowGoPgpKeys(); // looking for late keys closed the gate
        return outcome; // nothing was ever left half-done
    }

    outcome.wasInterrupted = true;

    // The next launch has to know too if this one fails. Already there in the
    // ordinary case. Failing is no reason to stop: what brought us here is still
    // there, and the caller refuses to pair while this session lasts.
    (void)m_tripwire.arm();
    outcome.result = m_wipe.wipeEverything();
    // While a record says that an erase is owed, the next launch erases again: whatever is
    // paired or imported until then would go. So neither is possible before it is gone.
    if (outcome.result.complete()) {
        if (!m_tripwire.disarm())
            outcome.recordLeft = m_tripwire.path();
        else if (m_wipe.eraseUnfinished())
            outcome.recordLeft = m_wipe.settingsPath();
        outcome.nowErased = outcome.recordLeft.isEmpty();
    }
    if (outcome.nowErased) {
        allowGoPgpKeys(); // this session goes on, so it may enroll again
        StoreGate::open(); // and pair, sync and save again
    }
    outcome.result.databaseReopenedAs = m_wipe.reopenDatabase();

    return outcome;
}
