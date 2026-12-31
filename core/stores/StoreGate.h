#pragma once

#include <atomic>

// Closed from the start of a full wipe until the app has started again: what a store took
// between two steps of the wipe would lie in a place that was cleared already. The wipe runs
// event loops, so an answer from the network or a click can arrive in the middle of it.
//
// Every store asks before it writes: SecureStore, SettingsStore, CursorStore, ContactPhotoCache,
// Database, the mail keys (MailKeyGate) and attachments. Removing is always possible, and so are
// the wipe's own marks (SecureStore::setWipeMark, SettingsStore::setDeviceErased).
class StoreGate
{
public:
    static void close() { s_closed = true; }
    // Only TrackedWipe, when it finished a wipe at the start, and a new start of the app.
    static void open() { s_closed = false; }
    static bool closed() { return s_closed; }

private:
    static inline std::atomic<bool> s_closed = false;
};
