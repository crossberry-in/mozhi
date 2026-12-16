/*
 * mz_output.cpp — pump threads, bounded history ring, run-tagged sinks.
 *
 * One pump per child pipe. A pump reads chunks, forwards them live to
 * the sink while its run is active, assembles complete lines into the
 * bounded history ring (oldest entries drop off) and records the
 * time-to-first-output for its run. Once the orchestrator ends a run
 * (close_run), late bytes from that run only reach history — they can
 * never be attributed to, or streamed during, the next run.
 */
#include "mz_output.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct PumpThread {
    MzRunOutput* ro;
    int fd;
    int is_stderr;
    long long run;
    pthread_t tid;
    int active;
    int first_seen;       /* 0 until the first byte of this run */
    long long first_ms;
};

struct MzRunOutput {
    pthread_mutex_t lock;

    MzOutLine* lines;
    int  line_cap;
    int  line_head;
    int  line_total;

    FILE* sink_out;
    FILE* sink_err;
    int   forward;

    long long origin_ms;
    unsigned long long bytes_out;
    unsigned long long bytes_err;

    PumpThread pumps[4];
    int pump_count;
    /* live generation: pumps with run < live_run forward nothing */
    long long live_run;
};

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

MzRunOutput* mz_output_create(void) {
    MzRunOutput* ro = (MzRunOutput*)calloc(1, sizeof(MzRunOutput));
    if (!ro) return NULL;
    pthread_mutex_init(&ro->lock, NULL);
    ro->line_cap = MZ_OUTPUT_MAX_LINES;
    ro->lines = (MzOutLine*)calloc((size_t)ro->line_cap, sizeof(MzOutLine));
    if (!ro->lines) {
        pthread_mutex_destroy(&ro->lock);
        free(ro);
        return NULL;
    }
    ro->origin_ms = now_ms();
    ro->live_run = 1; /* generations start at 1 */
    return ro;
}

void mz_output_free(MzRunOutput* ro) {
    if (!ro) return;
    mz_output_pumps_stop(ro);
    int n = ro->line_total < ro->line_cap ? ro->line_total : ro->line_cap;
    for (int i = 0; i < n; i++) free(ro->lines[i].text);
    free(ro->lines);
    pthread_mutex_destroy(&ro->lock);
    free(ro);
}

static void history_push(MzRunOutput* ro, long long run, int is_stderr,
                         const char* data, size_t len) {
    MzOutLine* slot = &ro->lines[ro->line_head];
    free(slot->text);
    slot->ms = now_ms() - ro->origin_ms;
    slot->run = run;
    slot->is_stderr = is_stderr;
    slot->text = (char*)malloc(len + 1);
    if (slot->text) {
        memcpy(slot->text, data, len);
        slot->text[len] = 0;
    }
    ro->line_head = (ro->line_head + 1) % ro->line_cap;
    ro->line_total++;
    if (is_stderr) ro->bytes_err += len;
    else ro->bytes_out += len;
}

int mz_output_history(const MzRunOutput* ro, const MzOutLine** items) {
    pthread_mutex_lock((pthread_mutex_t*)&ro->lock);
    int n = ro->line_total < ro->line_cap ? ro->line_total : ro->line_cap;
    int start = (ro->line_total < ro->line_cap) ? 0 : ro->line_head;
    for (int i = 0; i < n; i++)
        items[i] = &ro->lines[(start + i) % ro->line_cap];
    pthread_mutex_unlock((pthread_mutex_t*)&ro->lock);
    return n;
}

long long mz_output_total_lines(const MzRunOutput* ro) {
    if (!ro) return 0;
    pthread_mutex_lock((pthread_mutex_t*)&ro->lock);
    long long t = ro->line_total;
    pthread_mutex_unlock((pthread_mutex_t*)&ro->lock);
    return t;
}

void mz_output_clear(MzRunOutput* ro) {
    if (!ro) return;
    pthread_mutex_lock(&ro->lock);
    int n = ro->line_total < ro->line_cap ? ro->line_total : ro->line_cap;
    for (int i = 0; i < n; i++) {
        free(ro->lines[i].text);
        ro->lines[i].text = NULL;
    }
    ro->line_head = 0;
    ro->line_total = 0;
    pthread_mutex_unlock(&ro->lock);
}

void* pump_main(void* raw) {
    PumpThread* p = (PumpThread*)raw;
    MzRunOutput* ro = p->ro;
    char buf[4096];
    char line[8192];
    size_t line_len = 0;
    for (;;) {
        ssize_t n = read(p->fd, buf, sizeof(buf));
        if (n <= 0) break; /* EOF: pipe closed by the run teardown */
        pthread_mutex_lock(&ro->lock);
        if (!p->first_seen) {
            p->first_seen = 1;
            p->first_ms = now_ms() - ro->origin_ms;
        }
        if (p->is_stderr) ro->bytes_err += (unsigned long long)n;
        else ro->bytes_out += (unsigned long long)n;
        int forward_now = (ro->forward && p->run == ro->live_run) ? 1 : 0;
        FILE* sink = p->is_stderr ? ro->sink_err : ro->sink_out;
        pthread_mutex_unlock(&ro->lock);
        if (forward_now && sink) {
            fwrite(buf, 1, (size_t)n, sink);
            fflush(sink);
        }
        size_t off = 0;
        while (off < (size_t)n) {
            const char* nl =
                (const char*)memchr(buf + off, '\n', (size_t)n - off);
            size_t take = nl ? (size_t)(nl - (buf + off)) + 1
                             : (size_t)n - off;
            size_t space = sizeof(line) - line_len - 1;
            if (take > space) take = space;
            memcpy(line + line_len, buf + off, take);
            line_len += take;
            off += take;
            if (line_len >= sizeof(line) - 1 ||
                (line_len > 0 && line[line_len - 1] == '\n')) {
                pthread_mutex_lock(&ro->lock);
                history_push(ro, p->run, p->is_stderr, line, line_len);
                pthread_mutex_unlock(&ro->lock);
                line_len = 0;
            }
        }
    }
    if (line_len) {
        pthread_mutex_lock(&ro->lock);
        history_push(ro, p->run, p->is_stderr, line, line_len);
        pthread_mutex_unlock(&ro->lock);
        line_len = 0;
    }
    p->active = 0;
    return NULL;
}

int mz_output_pump_start(MzRunOutput* ro, int fd, int is_stderr, long long run) {
    if (!ro) return -1;
    /* recycle a finished pump slot (each generation spawns two pumps;
       without recycling the table would run out after two restarts) */
    int slot = -1;
    for (int i = 0; i < ro->pump_count; i++) {
        if (!ro->pumps[i].active) {
            pthread_join(ro->pumps[i].tid, NULL);
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        if (ro->pump_count >= 4) return -1;
        slot = ro->pump_count++;
    }
    PumpThread* p = &ro->pumps[slot];
    p->ro = ro;
    p->fd = fd;
    p->is_stderr = is_stderr ? 1 : 0;
    p->run = run;
    p->active = 1;
    p->first_seen = 0;
    p->first_ms = -1;
    if (pthread_create(&p->tid, NULL, pump_main, p) != 0) {
        p->active = 0;
        return -1;
    }
    return 0;
}

void mz_output_pumps_stop(MzRunOutput* ro) {
    if (!ro) return;
    /* pumps end on pipe EOF; recycled slots were already joined when
       reused, so only live threads are joined here */
    for (int i = 0; i < ro->pump_count; i++) {
        if (ro->pumps[i].active) {
            pthread_join(ro->pumps[i].tid, NULL);
            ro->pumps[i].active = 0;
        }
    }
    ro->pump_count = 0;
}

void mz_output_close_run(MzRunOutput* ro, long long run) {
    if (!ro) return;
    pthread_mutex_lock(&ro->lock);
    if (ro->live_run == run) ro->live_run = run + 1;
    pthread_mutex_unlock(&ro->lock);
}

void mz_output_set_sink(MzRunOutput* ro, FILE* out, FILE* err, int forward) {
    if (!ro) return;
    pthread_mutex_lock(&ro->lock);
    ro->sink_out = out;
    ro->sink_err = err;
    ro->forward = forward ? 1 : 0;
    pthread_mutex_unlock(&ro->lock);
}

long long mz_output_first_line_ms(const MzRunOutput* ro, long long run) {
    if (!ro) return -1;
    for (int i = 0; i < ro->pump_count; i++) {
        if (ro->pumps[i].run == run && ro->pumps[i].first_seen)
            return ro->pumps[i].first_ms;
    }
    return -1;
}

unsigned long long mz_output_bytes_out(const MzRunOutput* ro) {
    return ro ? ro->bytes_out : 0;
}

unsigned long long mz_output_bytes_err(const MzRunOutput* ro) {
    return ro ? ro->bytes_err : 0;
}
