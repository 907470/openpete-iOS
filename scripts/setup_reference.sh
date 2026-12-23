#!/usr/bin/env bash
# scripts/setup_reference.sh - build the reference emulator that captures the
# oracle goldens.
#
# Refuses: the reference build is not part of this repository. A golden
# already on this machine stays usable by the oracle gate.
#
# Exit: 1.
echo "[setup-ref] refusing: the reference build is not part of this repository" >&2
exit 1
