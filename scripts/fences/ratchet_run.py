#!/usr/bin/env python3
"""The two steps of a pre-commit run that its ratchets share.

githooks/pre-commit runs the ratchets side by side. What they decide does not
depend on which of them runs first, because everything one could change under
another happens here, alone:

  prepare   before them. Configures the linux-release and, where a mingw
            toolchain exists, the windows-mingw database (again, when a staged
            CMake file is newer), builds the generated headers and the mod
            SDK that either lacks, and keeps the -M results of each for them
            (ratchet_lib.save_deps). Nothing happens when no staged path is
            one for which a ratchet reads a database.
  stage     after them. Writes and stages the baselines they left
            (ratchet_lib.write_staged), in one `git add`; one that is
            missing, or whose working copy holds an unstaged change, refuses.

The hook names the directory of the run in OPENPETE_RATCHET_RUN and sets
OPENPETE_FENCE_NO_BUILD=1 for the ratchets, so one that still misses an input
refuses rather than building beside the others.

Exit: 0 done, 1 refused (an input cannot be built, the build directory's lock
is held past its limit, a baseline is missing or edited, git cannot stage),
2 usage.
"""
import os
import sys

import doc_ratchet as dr
import ratchet_lib as lib
import thread_roles as roles
import tidy_ratchet as tr
import warning_ratchet as wr

FENCE = lib.Fence("ratchet-run", "ratchet_run.py", "", (), wr.FENCE.db_env)


def needs_a_database(root, paths):
    """Whether a ratchet's hook reads a compile database for these staged
    paths. The warning ratchet's scope holds the scopes of the others, but
    for the headers the documentation ratchet finds elsewhere, and it alone
    measures for a baseline staged by itself."""
    return any(wr.in_scope(p) or p in tr.FENCE_FILES or p in roles.FENCE_SCRIPTS or p.startswith(wr.TSV_DIR + "/")
               or (wr.CMAKE_FILE.search(p) and not p.startswith("third_party/"))
               for p in paths) or bool(dr.candidate_headers(root, paths))


def prepare(root):
    lib.refuse_temporary_index()
    open(os.path.join(os.environ[lib.RUN_ENV], lib.LEFT), "w").close()
    changes, _ = lib.staged_changes(root)
    if not needs_a_database(root, {p for _, a, b in changes for p in (a, b) if p}):
        return 0
    staged_cmake = [b or a for s, a, b in changes if s != "D" and wr.CMAKE_FILE.search(b or a)
                    and not (b or a).startswith("third_party/")]
    jobs = lib.jobs("OPENPETE_WARNING_JOBS", wr.JOBS)
    mingw, _ = wr.mingw_database(root)
    for name, path in (("linux-release", lib.linux_db(root, wr.FENCE)), ("windows-mingw", mingw)):
        if path is None:
            continue
        wr.reconfigure_stale(root, name, path, staged_cmake)
        c, note = wr.ready_corpus(root, name, path, True, jobs, True)
        lib.save_deps(path, {wr.dep_key(e): (e.deps, e.dep_error) for e in c.entries})
        lib.say("ratchet-run: %s: %d entries, -M pass %.1f s%s"
                % (name, len(c.entries), c.t_dep, "; " + note if note else ""))
    return 0


def stage(root):
    lib.stage(root, lib.left_baselines())
    return 0


def dispatch(root, mode, argv):
    if mode not in ("prepare", "stage") or not os.environ.get(lib.RUN_ENV):
        return None
    return prepare(root) if mode == "prepare" else stage(root)


if __name__ == "__main__":
    sys.exit(lib.run(FENCE, dispatch, __doc__))
