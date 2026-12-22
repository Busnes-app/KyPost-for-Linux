#!/usr/bin/env bash
# An installed Flatpak must keep the GnuPG keys an enrollment imports.
#
# Usage: check-flatpak-keyring.sh   (the app is installed for this user)
#
# Imports a throwaway key inside the sandbox, ends every process of the app, and
# decrypts in a new one, with and without a GnuPG agent on the computer. Without
# --persist=.gnupg in the manifest the second launch has no keys. Then starts the
# app and checks that its key folder is closed to other users before any import.
# Uses a home of its own; the caller's keyring is never touched.
set -euo pipefail

app=com.kysecurity.mail
# The installation belongs to the caller; everything below runs in another home.
export FLATPAK_USER_DIR="${FLATPAK_USER_DIR:-${XDG_DATA_HOME:-$HOME/.local/share}/flatpak}"
work=$(mktemp -d "${RUNNER_TEMP:-$HOME}/kyfp.XXXX")
export HOME="$work/home" GNUPGHOME="$work/host"
unset XDG_DATA_HOME XDG_CONFIG_HOME XDG_CACHE_HOME
folder="$HOME/.var/app/$app/.gnupg"

end_app() {
  flatpak kill "$app" 2>/dev/null || true
  for _ in $(seq 50); do
    flatpak ps --columns=application | grep -qx "$app" || return 0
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
  timeout 20 flatpak --user run "${options[@]}" --filesystem="$work/in:ro" --command=sh "$app" -c "$2"
}

mkdir -p "$HOME" "$work/in"
mkdir -m 700 "$GNUPGHOME" "$work/donor"
donor() { GNUPGHOME="$work/donor" gpg --batch --quiet --pinentry-mode loopback --passphrase '' "$@"; }
donor --quick-generate-key 'Test <test@example.com>' default default never
donor --armor --export-secret-keys > "$work/in/key.asc"
echo 'still readable' | donor --trust-model always --armor -e -r test@example.com > "$work/in/mail.asc"
GNUPGHOME="$work/donor" gpgconf --kill all

# gpg's helpers outlive it and would hold the sandbox open, so they end inside:
# all of them, or only the key list's when the agent is the computer's.
check() { # <name> <helpers to end> <flatpak run options>
  local name=$1 last="gpgconf --kill $2" out; shift 2
  in_app "$@" -- "gpg --batch --quiet --import '$work/in/key.asc'; $last" || true
  end_app
  out=$(in_app "$@" -- "gpg --batch --quiet --decrypt '$work/in/mail.asc'; $last") || true
  end_app
  if [ "$out" != 'still readable' ]; then
    echo "::error::$name: the imported key is gone after a restart; is --persist=.gnupg still in the manifest?"
    exit 1
  fi
  echo "ok: $name"
}

# GNUPGHOME stays set on purpose: it names a folder outside the sandbox, and the
# manifest must drop it or the keys go to a place that is not kept.
gpgconf --launch gpg-agent
check "with a GnuPG agent on the computer" keyboxd
gpgconf --kill all
rm -rf "$folder"
check "without a GnuPG agent on the computer" all --nosocket=gpg-agent

# 124 is `timeout` ending an app that was still running.
rm -rf "$folder"
rc=0
timeout 15 dbus-run-session -- flatpak --user run "$app" --platform offscreen || rc=$?
end_app
mode=$(stat -c %a "$folder")
if [ "$rc" -ne 124 ] || [ "$mode" != 700 ]; then
  echo "::error::the app left its key folder at mode $mode (exit $rc), wanted 700"
  exit 1
fi
echo "ok: the key folder is private from the first start"
