#!/usr/bin/env bash
# winlib.sh - Windows-exe settings shared by win_shot.sh and cost.sh. SOURCED.
# Launches nothing itself.
# wslenv-guard: no-launch
#
# tf_win_init sets:
#   TF_WT     Windows %TEMP% (Windows spelling), resolved through cmd.exe
#   TF_V      Linux path of the staging root, $TEXFILTER_WIN_ROOT, else
#             %TEMP%\texfilter; app\ holds the exe and DLLs, out\ the leg
#             files, sbx\ and bsbx\ the sandbox roots
#   TF_VW     the same root in Windows spelling
#   TF_WINLEG the leg runner, $TEXFILTER_WIN_LEG (required, no default; it
#             adds --input-lock, --vibration 0, --no-card and --fullscreen 0,
#             and forwards --env through WSLENV); tf_win_init returns 1 with
#             a message when it is unset or names no file
# tf_win_disc GAME prints the Windows path of the game's disc cue:
# $TEXFILTER_DISC_SPYRO_1 / _2 / _3, else a launcher library copy,
# %TEMP%\pe-e2e-N\app\library\<disc id>\disc.cue.
tf_win_init() {
    local tmp
    tmp="$(cmd.exe /c 'echo %TEMP%' 2>/dev/null | tr -d '\r')" || return 1
    [[ -n "$tmp" ]] || { echo "winlib: cannot resolve %TEMP%" >&2; return 1; }
    TF_WT="$tmp"
    if [[ -n "${TEXFILTER_WIN_ROOT:-}" ]]; then
        TF_V="$TEXFILTER_WIN_ROOT"
    else
        TF_V="$(wslpath -u "$TF_WT")/texfilter"
    fi
    TF_VW="$(wslpath -w "$TF_V")" || return 1
    TF_WINLEG="${TEXFILTER_WIN_LEG:-}"
    [[ -n "$TF_WINLEG" ]] || { echo "winlib: TEXFILTER_WIN_LEG is unset; set it to the Windows leg runner script" >&2; return 1; }
    [[ -f "$TF_WINLEG" ]] || { echo "winlib: TEXFILTER_WIN_LEG names no file: $TF_WINLEG" >&2; return 1; }
}

tf_win_disc() {
    case "$1" in
        spyro-1) echo "${TEXFILTER_DISC_SPYRO_1:-$TF_WT\\pe-e2e-1\\app\\library\\b29c2a3c41e2af13\\disc.cue}" ;;
        spyro-2) echo "${TEXFILTER_DISC_SPYRO_2:-$TF_WT\\pe-e2e-2\\app\\library\\b3fd9fdb24b115fe\\disc.cue}" ;;
        spyro-3) echo "${TEXFILTER_DISC_SPYRO_3:-$TF_WT\\pe-e2e-3\\app\\library\\a313c9b1306a08e9\\disc.cue}" ;;
        *) echo "winlib: no game $1" >&2; return 64 ;;
    esac
}
