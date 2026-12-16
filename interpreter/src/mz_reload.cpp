/*
 * mz_reload.cpp — run generations, process-group teardown, reaping.
 *
 * The reaper runs on a dedicated thread blocked in waitpid; the
 * completion callback fires from there. Pipe fds are owned by the
 * manager between spawn and terminal state and closed exactly once
 * (double Ctrl+C cannot double-close: the state machine guards it).
 */
#include "mz_reload.h"

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

struct MzRunManager {
    pthread_mutex_t lock;
    pthread_t reaper;
    int reaper_created;
    int reaper_running;

    long long next_gen;
    MzRunInfo cur;

    pid_t child;
    pid_t child_pgid;
    int stdout_fd;
    int stderr_fd;
    int fds_open;

    long long origin_ms;
    long long (*clock_ms)(void);

    MzRunDoneFn done_fn;
    void* done_user;
};

/* ---------------- clock ---------------- */

static long long default_clock_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static long long mgr_now(MzRunManager* rm) {
    return rm->clock_ms ? rm->clock_ms() : default_clock_ms() - rm->origin_ms;
}

/* ---------------- reaper ---------------- */

static void close_child_fds(MzRunManager* rm) {
    pthread_mutex_lock(&rm->lock);
    if (rm->stdout_fd >= 0) { close(rm->stdout_fd); rm->stdout_fd = -1; }
    if (rm->stderr_fd >= 0) { close(rm->stderr_fd); rm->stderr_fd = -1; }
    rm->fds_open = 0;
    pthread_mutex_unlock(&rm->lock);
}

static void* reaper_main(void* raw) {
    MzRunManager* rm = (MzRunManager*)raw;
    for (;;) {
        pthread_mutex_lock(&rm->lock);
        pid_t child = rm->child;
        pthread_mutex_unlock(&rm->lock);
        if (child <= 0) {
            /* idle: wait for work signal */
            struct timespec ts = { 0, 20 * 1000 * 1000 };
            nanosleep(&ts, NULL);
            pthread_mutex_lock(&rm->lock);
            int running = rm->reaper_running;
            pthread_mutex_unlock(&rm->lock);
            if (!running) return NULL;
            continue;
        }
        int status = 0;
        pid_t r = waitpid(child, &status, 0);
        if (r < 0) {
            if (errno == EINTR) continue;
            /* child vanished: mark canceled */
            pthread_mutex_lock(&rm->lock);
            rm->child = -1;
            rm->cur.state = MZ_RUN_CANCELED;
            rm->cur.ended_ms = mgr_now(rm);
            MzRunInfo snap = rm->cur;
            MzRunDoneFn fn = rm->done_fn;
            void* user = rm->done_user;
            pthread_mutex_unlock(&rm->lock);
            close_child_fds(rm);
            if (fn) fn(user, &snap);
            continue;
        }
        pthread_mutex_lock(&rm->lock);
        rm->child = -1;
        if (WIFEXITED(status)) {
            int code = WEXITSTATUS(status);
            rm->cur.exit_code = code;
            rm->cur.state = code == 0 ? MZ_RUN_EXITED : MZ_RUN_FAILED;
        } else if (WIFSIGNALED(status)) {
            int sig = WTERMSIG(status);
            if (sig == SIGTERM || sig == SIGKILL) {
                rm->cur.state = MZ_RUN_CANCELED;
            } else {
                rm->cur.state = MZ_RUN_CRASHED;
                rm->cur.term_sig = sig;
            }
        } else {
            rm->cur.state = MZ_RUN_CANCELED;
        }
        rm->cur.ended_ms = mgr_now(rm);
        MzRunInfo snap = rm->cur;
        MzRunDoneFn fn = rm->done_fn;
        void* user = rm->done_user;
        pthread_mutex_unlock(&rm->lock);
        close_child_fds(rm);
        if (fn) fn(user, &snap);
    }
}

MzRunManager* mz_reload_create(void) {
    MzRunManager* rm = (MzRunManager*)calloc(1, sizeof(MzRunManager));
    if (!rm) return NULL;
    pthread_mutex_init(&rm->lock, NULL);
    rm->next_gen = 1;
    rm->child = -1;
    rm->child_pgid = -1;
    rm->stdout_fd = -1;
    rm->stderr_fd = -1;
    rm->origin_ms = default_clock_ms();
    rm->reaper_running = 1;
    if (pthread_create(&rm->reaper, NULL, reaper_main, rm) == 0) {
        rm->reaper_created = 1;
    } else {
        rm->reaper_running = 0;
    }
    return rm;
}

void mz_reload_free(MzRunManager* rm) {
    if (!rm) return;
    mz_reload_stop(rm, 500);
    pthread_mutex_lock(&rm->lock);
    rm->reaper_running = 0;
    pthread_mutex_unlock(&rm->lock);
    if (rm->reaper_created) pthread_join(rm->reaper, NULL);
    pthread_mutex_destroy(&rm->lock);
    free(rm);
}

void mz_reload_set_clock(MzRunManager* rm, long long (*clock_ms)(void)) {
    if (!rm) return;
    pthread_mutex_lock(&rm->lock);
    rm->clock_ms = clock_ms;
    rm->origin_ms = 0; /* injected clocks define their own timeline */
    pthread_mutex_unlock(&rm->lock);
}

void mz_reload_on_done(MzRunManager* rm, MzRunDoneFn fn, void* user) {
    if (!rm) return;
    pthread_mutex_lock(&rm->lock);
    rm->done_fn = fn;
    rm->done_user = user;
    pthread_mutex_unlock(&rm->lock);
}

long long mz_reload_generation(MzRunManager* rm) {
    return rm ? rm->next_gen - 1 : 0;
}

void mz_reload_last_info(const MzRunManager* rm, MzRunInfo* out) {
    if (!rm || !out) return;
    pthread_mutex_lock((pthread_mutex_t*)&rm->lock);
    *out = rm->cur;
    pthread_mutex_unlock((pthread_mutex_t*)&rm->lock);
}

/* ---------------- spawn / stop ---------------- */

int mz_reload_stop(MzRunManager* rm, int grace_ms) {
    if (!rm) return 0;
    pthread_mutex_lock(&rm->lock);
    pid_t child = rm->child;
    pid_t pgid = rm->child_pgid;
    pthread_mutex_unlock(&rm->lock);
    if (child <= 0) return 0;

    /* signal the whole process group so grandchildren die too */
    kill(-pgid, SIGTERM);
    if (grace_ms > 0) {
        long long deadline =
            (rm->clock_ms ? rm->clock_ms() : default_clock_ms()) + grace_ms;
        for (;;) {
            pid_t r = waitpid(child, NULL, WNOHANG);
            if (r == child || (r < 0 && errno == ECHILD)) break;
            long long now = rm->clock_ms ? rm->clock_ms() : default_clock_ms();
            if (now >= deadline) break;
            struct timespec ts = { 0, 5 * 1000 * 1000 };
            nanosleep(&ts, NULL);
        }
    }
    /* survivors (including children that ignored TERM) */
    kill(-pgid, SIGKILL);
    kill(pgid, SIGKILL);
    /* final reap happens on the reaper thread */
    return 1;
}

int mz_reload_spawn(MzRunManager* rm, char* const argv[], int argc,
                    MzRunInfo* info) {
    if (!rm || !argv || argc <= 0) return -1;

    /* never overlap: stop any active run first */
    mz_reload_stop(rm, 700);
    /* give the reaper a moment to finish the previous teardown */
    for (int i = 0; i < 100; i++) {
        pthread_mutex_lock(&rm->lock);
        int busy = rm->child > 0;
        pthread_mutex_unlock(&rm->lock);
        if (!busy) break;
        struct timespec ts = { 0, 5 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }

    int out_p[2], err_p[2];
    if (pipe(out_p) != 0) return -1;
    if (pipe(err_p) != 0) {
        close(out_p[0]); close(out_p[1]);
        return -1;
    }

    pthread_mutex_lock(&rm->lock);
    long long gen = rm->next_gen++;
    pthread_mutex_unlock(&rm->lock);

    pid_t pid = fork();
    if (pid < 0) {
        close(out_p[0]); close(out_p[1]);
        close(err_p[0]); close(err_p[1]);
        return -1;
    }
    if (pid == 0) {
        /* child: own process group, pipes wired to std streams */
        setpgid(0, 0);
        /* stdin may have been left non-blocking by a protocol-mode
           parent; the child must get blocking standard streams */
        {
            int fl = fcntl(STDIN_FILENO, F_GETFL, 0);
            if (fl >= 0) fcntl(STDIN_FILENO, F_SETFL, fl & ~O_NONBLOCK);
        }
        dup2(out_p[1], STDOUT_FILENO);
        dup2(err_p[1], STDERR_FILENO);
        close(out_p[0]); close(out_p[1]);
        close(err_p[0]); close(err_p[1]);
        execv(argv[0], (char* const*)argv);
        _exit(127);
    }
    close(out_p[1]);
    close(err_p[1]);
    /* pump threads own these fds and BLOCK in read(); EOF arrives when
       the child exits, which is exactly when the pumps must stop */
    /* close the setpgid race: the child also calls setpgid(0,0); the
       loser gets EACCES, which is fine — the group exists either way */
    setpgid(pid, pid);
    rm->child_pgid = pid;

    pthread_mutex_lock(&rm->lock);
    rm->child = pid;
    rm->child_pgid = pid;
    rm->stdout_fd = out_p[0];
    rm->stderr_fd = err_p[0];
    rm->fds_open = 1;
    rm->cur.generation = gen;
    rm->cur.pid = pid;
    rm->cur.state = MZ_RUN_RUNNING;
    rm->cur.exit_code = 0;
    rm->cur.term_sig = 0;
    rm->cur.started_ms = mgr_now(rm);
    rm->cur.ended_ms = 0;
    rm->cur.stdout_fd = out_p[0];
    rm->cur.stderr_fd = err_p[0];
    if (info) *info = rm->cur;
    pthread_mutex_unlock(&rm->lock);
    return 0;
}

int mz_reload_poll(MzRunManager* rm, MzRunInfo* info) {
    if (!rm) return 0;
    pthread_mutex_lock(&rm->lock);
    MzRunState st = rm->cur.state;
    if (info) *info = rm->cur;
    pthread_mutex_unlock(&rm->lock);
    return (st != MZ_RUN_RUNNING && st != MZ_RUN_STARTING && st != MZ_RUN_IDLE)
               ? 1
               : 0;
}

int mz_reload_wait(MzRunManager* rm, MzRunInfo* info) {
    if (!rm) return 0;
    for (;;) {
        if (mz_reload_poll(rm, info)) return 1;
        struct timespec ts = { 0, 5 * 1000 * 1000 };
        nanosleep(&ts, NULL);
    }
}

/* ---------------- helpers ---------------- */

int mz_reload_file_stable(const char* path, int stable_ms) {
    struct stat a, b;
    if (stat(path, &a) != 0) return 0;
    struct timespec ts;
    ts.tv_sec = stable_ms / 1000;
    ts.tv_nsec = (long)(stable_ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
    if (stat(path, &b) != 0) return 0;
    return a.st_size == b.st_size && a.st_mtime == b.st_mtime &&
           (long)a.st_ino == (long)b.st_ino;
}

unsigned long long mz_reload_content_hash(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return 0;
    unsigned long long h = 1469598103934665603ULL;
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        for (size_t i = 0; i < n; i++) {
            h ^= (unsigned long long)(unsigned char)buf[i];
            h *= 1099511628211ULL;
        }
    }
    fclose(f);
    return h;
}

int mz_reload_self_exe(char* buf, size_t cap, const char* argv0) {
#if defined(__linux__)
    ssize_t n = readlink("/proc/self/exe", buf, cap - 1);
    if (n > 0) {
        buf[n] = 0;
        return 1;
    }
#endif
    if (argv0 && argv0[0] && strchr(argv0, '/')) {
        char resolved[PATH_MAX];
        if (realpath(argv0, resolved)) {
            snprintf(buf, cap, "%s", resolved);
            return 1;
        }
    }
    return 0;
}
