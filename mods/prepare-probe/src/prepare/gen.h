/* gen.h - what the prepare step and the entry share. */
#ifndef GEN_H
#define GEN_H

#define GEN_NOTE "note-1"

#define SECTOR 2352u
/* The sectors the step stores as they are and the entry reads again. */
#define PROBE_LBA 1000u
#define PROBE_SECTORS 3u

/** @brief Hold the caller while a harness wants it held: write `<dir>/<point>-started-<pid>`, then wait up to 120 s for `<dir>/go`.
 * @param point The place that asks; it holds only when PREPARE_PROBE_HOLD is `<point>:<dir>`. */
void probe_hold(const char* point);

#endif
