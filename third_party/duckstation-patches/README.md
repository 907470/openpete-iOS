# DuckStation reference

The oracle gate (`tests/harness/check_psx_oracle.sh`) replays a trace
captured from DuckStation. The changes openpete made to DuckStation for that
capture are not distributed: the revision they applied to is licensed
CC BY-NC-ND 4.0, which does not permit sharing adapted material.

`applied-head.txt` names the commit of the build that captured the existing
goldens, which are generated and not committed. The gate compares it with
the build hash each golden carries. No golden can be captured from this
revision of openpete.
