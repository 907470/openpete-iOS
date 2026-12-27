/* input_pattern.h - the numbered input the host-input harness feeds: every
 * device read the stubs answer is a function of the calling thread's sample
 * number, so a consumer can tell which publish each byte came from. */
#ifndef OPENPETE_SCHED_INPUT_PATTERN_H
#define OPENPETE_SCHED_INPUT_PATTERN_H

/** The sample number the calling thread's device reads answer with, 1 .. 30. */
extern __thread unsigned hi_sample;

/** Nonzero: the synthetic pad source is on (OPENPETE_INPUT_SYNTH); set before the schedule's first sample. */
extern int hi_synth;

/** @brief Return the active-low pad bits of a pad slot in sample n: the number in the low byte, the slot above it.
 * @param n Sample number.
 * @param slot Pad slot.
 * @return The bits. */
static inline unsigned short hi_bits(unsigned n, int slot) { return (unsigned short)(0xFFFFu ^ (n | (unsigned)slot << 8)); }

/** @brief Return a pad axis byte of sample n.
 * @param n Sample number.
 * @param axis Axis index, 0 .. 3.
 * @return The byte. */
static inline unsigned char hi_axis(unsigned n, int axis) { return (unsigned char)(n * 8u + (unsigned)axis); }

/** @brief Return the raw SDL gamepad axis value of sample n.
 * @param n Sample number.
 * @param axis SDL axis index.
 * @return The value. */
static inline short hi_raw_axis(unsigned n, int axis) { return (short)(n * 256u + (unsigned)axis); }

#endif
