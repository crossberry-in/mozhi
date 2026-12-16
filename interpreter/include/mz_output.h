/*
 * mz_output.h — live output system for the Mozhi live development
 * runtime (spec section 5).
 *
 * One pump thread per child pipe assembles lines, keeps a bounded
 * history ring and forwards raw bytes to a sink (the real stdout/stderr
 * in transparent mode, nothing in panel mode). Every line is tagged
 * with the run generation that produced it, so late bytes from a killed
 * run are never attributed to the next run and never reach the sink
 * after the run ends.
 */
#ifndef MZ_OUTPUT_H
#define MZ_OUTPUT_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stddef.h>
#include <stdio.h>

typedef struct MzRunOutput MzRunOutput;

/* History cap: lines kept per run (the ring is bounded; memory is not
 * proportional to how long a server program runs). */
#define MZ_OUTPUT_MAX_LINES 2000

typedef struct {
    long long ms;        /* monotonic ms since output-object creation */
    long long run;       /* generation that produced it               */
    int is_stderr;
    char* text;          /* malloc'd, no trailing newline             */
} MzOutLine;

MzRunOutput* mz_output_create(void);
void mz_output_free(MzRunOutput* ro);

/* Start pumping one pipe fd (ownership stays with the caller, which
 * closes it). is_stderr selects the channel tag. */
int mz_output_pump_start(MzRunOutput* ro, int fd, int is_stderr, long long run);

/* Stop all pumps and join their threads. Bytes still in flight are
 * drained into history only. */
void mz_output_pumps_stop(MzRunOutput* ro);

/* Declare the given generation finished: late bytes from it go to
 * history only, never to the sink. */
void mz_output_close_run(MzRunOutput* ro, long long run);

/* Sink forwarding: forward==1 sends non-final bytes live to the given
 * streams (either may be NULL to drop). forward==0 keeps collecting. */
void mz_output_set_sink(MzRunOutput* ro, FILE* out, FILE* err, int forward);

/* Snapshot history into caller arrays (pointers borrowed until the next
 * call; newest last). Returns the number of visible lines. */
int  mz_output_history(const MzRunOutput* ro, const MzOutLine** items);

/* Total lines ever recorded (may exceed the visible window when the
 * ring wrapped). Used by the protocol layer to track emission. */
long long mz_output_total_lines(const MzRunOutput* ro);

/* Drop the whole history ("clear output" action). */
void mz_output_clear(MzRunOutput* ro);

/* Totals (bytes seen per channel). */
unsigned long long mz_output_bytes_out(const MzRunOutput* ro);
unsigned long long mz_output_bytes_err(const MzRunOutput* ro);

/* First output latency (ms from pump start of run `run` to first line
 * of that run; -1 when nothing was produced yet). */
long long mz_output_first_line_ms(const MzRunOutput* ro, long long run);

#ifdef __cplusplus
}
#endif
#endif /* MZ_OUTPUT_H */
