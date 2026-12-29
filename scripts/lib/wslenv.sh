# wslenv.sh - forward environment knobs to a Windows .exe launched from WSL.
#
# WSL interop does not pass the Linux environment to a Windows child. Only the
# names listed in WSLENV cross, and a name that is missing produces no error:
# the exe starts, reads the variable as unset, and runs a DIFFERENT
# configuration from the one the harness asked for. Every result it then
# produces is real, self-consistent, and about the wrong thing.
#
# Usage:
#   . scripts/lib/wslenv.sh
#   wslenv_forward OPENPETE_FORCE_PACING=1 OPENPETE_PACE_INJECT_US=3000
#   env "${WSLENV_ARGS[@]}" ./build/windows-mingw/.../foo.exe ...
#
# WSLENV_ARGS holds the assignments plus the WSLENV entry that makes them
# actually arrive. OPENPETE_THREAD_ROLE_FATAL, OPENPETE_THREAD_ROLE_REPORT,
# OPENPETE_CARD_GUARD, OPENPETE_CARD_DIR and OPENPETE_SANDBOX (both translated
# to their Windows paths), when set in the caller's environment, are forwarded
# too, and so is OPENPETE_PIPELINE_CACHE_DIR, which names the directory the
# sandbox's pipeline-cache link leads to when the caller sets none. Safe on native Linux: WSLENV is simply ignored
# there.
#
# Under local load WSL can also refuse the launch itself: the program never
# starts, and its output holds WSL's own error alone. win_launch tries such a
# launch again and has a status of its own when none started:
#
#   win_launch LOG CMD [ARG...]     # CMD (often a function) writes LOG

# win_launch_refused LOG: true when LOG, the output of one Windows launch,
# says that WSL refused it: the accept timeout, and no line but WSL's errors.
# A program that printed anything had started, whatever WSL reported later.
win_launch_refused() {
  awk '/UtilAcceptVsock.*accept4 failed/ { refused = 1; next }
       /^(<[0-9]+>)?WSL .*ERROR: / { next }
       /[^[:space:]]/ { started = 1 }
       END { exit !(refused && !started) }' "$1" 2>/dev/null
}

# win_launch LOG CMD [ARG...]: runs CMD, which writes the program's output to
# LOG afresh, and again while WSL refuses the launch: WIN_LAUNCH_TRIES times in
# all, WIN_LAUNCH_WAIT_S seconds apart, a NOT STARTED line on stderr for each
# refusal. Returns CMD's status, or WIN_NOT_STARTED when no try started.
WIN_NOT_STARTED=69
win_launch() {
  local log="$1" tries="${WIN_LAUNCH_TRIES:-4}" n=1 rc
  shift
  while :; do
    rc=0
    "$@" || rc=$?
    win_launch_refused "$log" || return "$rc"
    echo "NOT STARTED: WSL refused the launch, try $n of $tries ($log)" >&2
    [ "$n" -lt "$tries" ] || return "$WIN_NOT_STARTED"
    n=$((n + 1))
    sleep "${WIN_LAUNCH_WAIT_S:-10}"
  done
}

wslenv_forward() {
  WSLENV_ARGS=()
  local names="" a
  for a in "$@"; do
    WSLENV_ARGS+=("$a")
    case "$a" in
      OPENPETE_PIPELINE_CACHE_DIR=/*) names="${names}${names:+:}OPENPETE_PIPELINE_CACHE_DIR/wp" ;;
      *) names="${names}${names:+:}${a%%=*}/w" ;;
    esac
  done
  # The thread-role knobs a gate harness exports cross with every forward:
  # the fatal flag as is, the report path translated (/p).
  [ -n "${OPENPETE_THREAD_ROLE_FATAL:-}" ] && [[ ":$names:" != *":OPENPETE_THREAD_ROLE_FATAL/"* ]] &&
    names="${names}${names:+:}OPENPETE_THREAD_ROLE_FATAL/w"
  [ -n "${OPENPETE_THREAD_ROLE_REPORT:-}" ] && [[ ":$names:" != *":OPENPETE_THREAD_ROLE_REPORT/"* ]] &&
    names="${names}${names:+:}OPENPETE_THREAD_ROLE_REPORT/wp"
  # The card guard and the card directory a harness or automation shell exports
  # cross too, so a Windows exe never falls back to the player's cards: the
  # guard as is, the directory translated (/p, the wslpath -w spelling, which
  # leaves the value a Linux child reads unchanged).
  [ -n "${OPENPETE_CARD_GUARD:-}" ] && [[ ":$names:" != *":OPENPETE_CARD_GUARD/"* ]] &&
    names="${names}${names:+:}OPENPETE_CARD_GUARD/w"
  [ -n "${OPENPETE_CARD_DIR:-}" ] && [[ ":$names:" != *":OPENPETE_CARD_DIR/"* ]] &&
    names="${names}${names:+:}OPENPETE_CARD_DIR/wp"
  # A harness that gives OpenAL its null device gives it to a Windows exe too.
  [ -n "${ALSOFT_DRIVERS:-}" ] && [[ ":$names:" != *":ALSOFT_DRIVERS/"* ]] &&
    names="${names}${names:+:}ALSOFT_DRIVERS/w"
  # The sandbox root crosses translated, so a Windows exe writes under it and
  # never into %APPDATA%, %LOCALAPPDATA% or its own directory.
  [ -n "${OPENPETE_SANDBOX:-}" ] && [[ ":$names:" != *":OPENPETE_SANDBOX/"* ]] &&
    names="${names}${names:+:}OPENPETE_SANDBOX/wp"
  # Windows does not follow the Linux link a sandbox root holds for its
  # pipeline cache, so every save under it fails: the exe is given the link's
  # target. A Linux child reads the directory the link already leads it to.
  # A directory the caller names or exports crosses instead, translated when
  # it is a Linux path.
  local cache="${OPENPETE_SANDBOX:-}/state/openpete/cache" own="${OPENPETE_PIPELINE_CACHE_DIR:-}"
  if [[ ":$names" != *":OPENPETE_PIPELINE_CACHE_DIR/"* ]]; then
    if [ -z "$own" ] && [ -n "${OPENPETE_SANDBOX:-}" ] && [ -L "$cache" ]; then
      own="$(readlink -f "$cache")"
      WSLENV_ARGS+=("OPENPETE_PIPELINE_CACHE_DIR=$own")
    fi
    case "$own" in
      "") ;;
      /*) names="${names}${names:+:}OPENPETE_PIPELINE_CACHE_DIR/wp" ;;
      *) names="${names}${names:+:}OPENPETE_PIPELINE_CACHE_DIR/w" ;;
    esac
  fi
  [ -n "$names" ] && WSLENV_ARGS+=("WSLENV=${WSLENV:+$WSLENV:}${names}")
}

# win_tree_exe BUILD GAME: the Windows executable that runs GAME (spyro-2) in
# the MinGW build tree BUILD. A shared-linkage tree builds one executable,
# openpete.exe at its root, whose disc argument selects the game; a static
# tree builds games/<game>/openpete-<tag>.exe. The file present decides; with
# neither built, the root name.
win_tree_exe() {
  local own="$1/games/$2/openpete-${2//-/}.exe"
  if [ ! -e "$1/openpete.exe" ] && [ -e "$own" ]; then echo "$own"; else echo "$1/openpete.exe"; fi
}
