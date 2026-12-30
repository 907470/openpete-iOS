#!/usr/bin/env bash
# tools/reference/reference_id.sh [--inputs] - print the reference id: 40 hex
# digits over everything that decides what a capture contains.
#
# The inputs are the emulator's commit, the patch, the host, the recorder,
# the build script and the developer image's recipe. tools/reference/build.sh
# compiles the id into the recorder, which writes it into every file of a
# golden; the oracle gate computes it again from the tree, so a golden made
# by other code is refused. --inputs prints each input's hash and path.
set -euo pipefail
cd "$(dirname "$0")/../.."
INPUTS=(tools/reference/ares/COMMIT tools/reference/ares/ares.patch tools/reference/ares/host.cpp
        tools/reference/recorder.hpp tools/reference/movie.hpp tools/reference/build.sh
        packaging/dev-image.Dockerfile packaging/dev-image.sh packaging/dev-image-packages.txt)
list="$(sha1sum "${INPUTS[@]}")"
if [[ "${1:-}" == --inputs ]]; then echo "$list"; exit 0; fi
sha1sum <<<"$list" | cut -c1-40
