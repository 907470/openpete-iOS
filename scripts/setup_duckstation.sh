#!/usr/bin/env bash
# scripts/setup_duckstation.sh - build the DuckStation test binary that
# captures the oracle goldens.
#
# Refuses: openpete's changes to DuckStation are not distributed
# (third_party/duckstation-patches/README.md), and the capture needs them. A
# golden already on this machine stays usable by the oracle gate.
#
# Exit: 1.
echo "[setup-ds] refusing: openpete's changes to DuckStation are not distributed (third_party/duckstation-patches/README.md)" >&2
exit 1
