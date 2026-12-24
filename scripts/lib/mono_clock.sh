#!/usr/bin/env bash
# mono_clock.sh - a clock for durations measured in shell.
#
# date, $EPOCHREALTIME and $SECONDS all read the wall clock, which the time
# service of a WSL guest steps back by up to seconds at a time: a duration
# taken from them can come out short or negative. /proc/uptime never steps.
# Its rate is the kernel's, which can be a few percent off while the time
# service steers it, so a duration of minutes that is compared between hosts
# stays on the wall clock, whose error is one step at any length.
#
#   t0="$(op_mono_now)"; ...; secs="$(op_mono_since "$t0")"

# Print the seconds since boot, two decimals.
op_mono_now() { local up _; read -r up _ </proc/uptime && echo "$up"; }

# Print the seconds since an op_mono_now reading, two decimals. args: t0
op_mono_since() { awk -v a="$1" '{ printf "%.2f\n", $1 - a; exit }' /proc/uptime; }
