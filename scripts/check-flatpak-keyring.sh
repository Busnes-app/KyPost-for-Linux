#!/usr/bin/env bash
# What an installed Flatpak does with the GnuPG keys an enrollment imports.
#
# Usage: check-flatpak-keyring.sh   (the app is installed for this user)
#
# 1. A key imported in the sandbox still decrypts after every process of the app has
#    ended, with and without a GnuPG agent on the computer. Without --persist=.gnupg
#    in the manifest the second launch has no keys. The secret key is where the
#    documentation says, and the folder the caller's GNUPGHOME names stays as it is.
# 2. The app closes its key folder to other users when it starts.
# 3. A wipe that is owed, by its marker or by the word of the process before, and
#    memory-only mode, erase the secret keys at the start, and
#    the next import works.
# Uses a throwaway key and a home of its own; the caller's keyring is never touched.
# Ends every process of the app several times, so it refuses to start while the app runs.
# This is GnuPG's side: `gpg` imports here, not the app. That the app itself imports
# nothing into an open folder or after an erase is for its unit tests
# (AppKeyFolderTest, OpenPgpKeyringTest).
set -euo pipefail

app=com.kysecurity.mail
# The installation belongs to the caller; everything below runs in another home.
export FLATPAK_USER_DIR="${FLATPAK_USER_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/flatpak}"
if grep -qx "$app" <<< "$(flatpak ps --columns=application)"; then
  echo "$app is running; close it first, this check would end it" >&2
  exit 1
fi
work=$(mktemp -d "${RUNNER_TEMP:-$HOME}/kyfp.XXXX")
export HOME="$work/home" GNUPGHOME="$work/host"
unset XDG_DATA_HOME XDG_CONFIG_HOME XDG_CACHE_HOME
folder="$HOME/.var/app/$app/.gnupg"

fail() {
  echo "::error::$*" >&2
  [ ! -s "$work/app.log" ] || tail -n 40 "$work/app.log" >&2
  exit 1
}
end_app() {
  flatpak kill "$app" 2>/dev/null || true
  for _ in $(seq 50); do
    grep -qx "$app" <<< "$(flatpak ps --columns=application)" || return 0
    sleep 0.1
  done
  echo "the app's processes did not end" >&2
  return 1
}
cleanup() { end_app || true; gpgconf --kill all || true; rm -rf "$work"; }
trap cleanup EXIT

in_app() { # <flatpak run options> -- <script>
  local options=()
  while [ "$1" != -- ]; do options+=("$1"); shift; done
  timeout 30 flatpak --user run "${options[@]}" --filesystem="$work/in:ro" --command=sh "$app" -c "$2"
}
secret_keys() { find "$1" -name '*.key' -type f 2>/dev/null | wc -l; }
contents() { (cd "$1" && find . -type f -exec sha256sum {} + | sort); }

mkdir -p "$HOME" "$work/in"
mkdir -m 700 "$GNUPGHOME" "$work/donor"
donor() { GNUPGHOME="$work/donor" gpg --batch --quiet --pinentry-mode loopback --passphrase '' "$@"; }
donor --quick-generate-key 'Test <test@example.com>' default default never
donor --armor --export-secret-keys > "$work/in/key.asc"
echo 'still readable' | donor --trust-model always --armor -e -r test@example.com > "$work/in/mail.asc"
GNUPGHOME="$work/donor" gpgconf --kill all

# gpg's helpers outlive it and would hold the sandbox open, so they end inside:
# all of them, or only the key list's when the agent is the computer's.
enroll_and_restart() { # <name> <helpers to end> <flatpak run options>
  local name=$1 last="rc=\$?; gpgconf --kill $2 || true; exit \$rc" out; shift 2
  in_app "$@" -- "gpg --batch --quiet --import '$work/in/key.asc'; $last" || fail "$name: the import failed"
  end_app
  out=$(in_app "$@" -- "gpg --batch --quiet --decrypt '$work/in/mail.asc'; $last") \
    || fail "$name: the imported key is gone after a restart; is --persist=.gnupg still in the manifest?"
  end_app
  [ "$out" = 'still readable' ] || fail "$name: decrypted to something else"
  echo "ok: $name: the key is there after a restart"
}

# GNUPGHOME stays set on purpose: it names a folder outside the sandbox, and the
# manifest must drop it or the keys go to a place that is not kept.
gpgconf --launch gpg-agent
[ "$(secret_keys "$GNUPGHOME")" -eq 0 ] || fail "the computer's agent has a key already"
enroll_and_restart "with a GnuPG agent on the computer" keyboxd
[ "$(secret_keys "$GNUPGHOME")" -gt 0 ] || fail "the computer's agent did not get the key"
[ "$(secret_keys "$folder")" -eq 0 ] || fail "a secret key is in the app's folder although the computer has an agent"
echo "ok: the secret key is with the computer's agent only"

gpgconf --kill all
rm -rf "$folder"
before=$(contents "$GNUPGHOME")
enroll_and_restart "without a GnuPG agent on the computer" all --nosocket=gpg-agent
[ "$(secret_keys "$folder")" -gt 0 ] || fail "the secret key is not in the app's folder"
echo "ok: the secret key is in the app's folder"

# Runs the app until <condition> holds. It must still be running then: an app that
# ended has done something else than what is checked here.
app_options=()
start_until() { # <what> <condition, a command>
  local pid
  dbus-run-session -- flatpak --user run --nosocket=gpg-agent "${app_options[@]}" "$app" --platform offscreen > "$work/app.log" 2>&1 &
  pid=$!
  for _ in $(seq 240); do
    if "$2"; then
      kill -0 "$pid" 2>/dev/null || fail "$1: the app ended"
      end_app
      wait "$pid" || true
      echo "ok: $1"
      return 0
    fi
    kill -0 "$pid" 2>/dev/null || fail "$1: the app ended before it happened"
    sleep 0.5
  done
  fail "$1: it did not happen"
}

folder_is_closed() { [ "$(stat -c %a "$folder")" = 700 ]; }
no_secret_key() { [ "$(secret_keys "$folder")" -eq 0 ]; }

# A folder from before, open to others. The sandbox alone leaves it so: only the app
# closes it.
chmod 755 "$folder"
in_app --nosocket=gpg-agent -- true
end_app
[ "$(stat -c %a "$folder")" = 755 ] || fail "something else than the app closes the key folder"
start_until "the app closes its key folder" folder_is_closed
! no_secret_key || fail "an ordinary start erased the key"

erases_the_key() { # <what>
  start_until "$1 erases the secret key" no_secret_key
  [ -d "$folder" ] || fail "$1 removed the folder"
}
data="$HOME/.var/app/$app/data/mail" config="$HOME/.var/app/$app/config/mail"
[ -d "$data" ] && [ -d "$config" ] || fail "the app keeps its files somewhere else now"

touch "$data/wipe-pending" # core/security/WipeTripwire.h
erases_the_key "a wipe that is owed"
rm -f "$data/wipe-pending"
enroll_and_restart "after a wipe" all --nosocket=gpg-agent

# Neither a marker nor a flag on the disk: only the process that relaunched the app says it.
rm -f "$config/settings.ini"
app_options=(--env=KYPOST_ERASE_OWED=1)
erases_the_key "an erase the last process did not finish"
app_options=()
rm -f "$data/wipe-pending"
enroll_and_restart "after that erase" all --nosocket=gpg-agent

printf '[security]\nhostileLocationProtection=true\n' > "$config/settings.ini"
erases_the_key "memory-only mode"
enroll_and_restart "after memory-only mode" all --nosocket=gpg-agent

[ "$(contents "$GNUPGHOME")" = "$before" ] || fail "the app changed the folder GNUPGHOME names"
echo "ok: the folder GNUPGHOME names is unchanged"
