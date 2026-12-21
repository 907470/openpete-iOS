"""Paths shared by the texfilter Python tools.

DIR is this directory (tools/texfilter), REPO the checkout holding it, OUT
the root for captures, census dumps and scores ($TEXFILTER_OUT, else
${TMPDIR:-/tmp}/openpete-texfilter, as lib.sh), BENCH the cost legs' result directory
($TEXFILTER_BENCH, else $XDG_DATA_HOME/openpete/bench/texfilter/res).
"""
import os

DIR = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(DIR))
_DATA = os.environ.get("XDG_DATA_HOME") or os.path.expanduser("~/.local/share")
OUT = os.environ.get("TEXFILTER_OUT") or os.path.join(os.environ.get("TMPDIR") or "/tmp", "openpete-texfilter")
BENCH = os.environ.get("TEXFILTER_BENCH") or os.path.join(_DATA, "openpete", "bench", "texfilter", "res")
