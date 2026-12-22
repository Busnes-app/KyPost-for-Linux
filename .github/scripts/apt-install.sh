#!/usr/bin/env bash
# Install apt packages with a time limit and one retry: a slow mirror otherwise
# holds the job until the job's own limit.
set -euo pipefail
limit=${APT_TRY_SECONDS:-300}

# Use-Pty=0 keeps dpkg in the process group that `timeout` stops, so the retry finds the lock free.
for try in 1 2; do
  if sudo timeout -k 10 "$limit" bash -c '
    dpkg --configure -a &&
    apt-get update &&
    apt-get install -y --no-install-recommends -o Dpkg::Use-Pty=0 "$@"' _ "$@"; then
    exit 0
  fi
  echo "::warning::Package install failed or took over ${limit}s (try $try of 2)"
  # The runner lists Azure's mirror first and Ubuntu's own second. Finished downloads are kept.
  if [ -f /etc/apt/apt-mirrors.txt ]; then sudo sed -i '/azure\./d' /etc/apt/apt-mirrors.txt; fi
done
exit 1
