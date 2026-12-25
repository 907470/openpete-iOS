/* explore.c - the explorer: forks one child per schedule and enumerates
 * choice strings.
 *
 * DFS mode is stateless search over choice prefixes. A child runs its
 * prefix, then takes the default at every later choice and reports each
 * such choice's alternatives with their preemption and deviation costs.
 * Every alternative at a reported position becomes a new prefix (the
 * prefix, the defaults up to that position, the alternative), so each
 * complete choice string is run exactly once. The bound pairs (p, d) are
 * visited in order of p + d, then p; a prefix whose cost exceeds the pair
 * under exploration but fits the configured limits is deferred to the
 * first later pair that covers it, so no schedule runs twice and a failure
 * is found at the smallest pair that covers its cost.
 *
 * With a sample configured, only the pairs of cost p + d <= 1 run whole; the
 * sample is then drawn from the costlier prefixes. A sampled child does not
 * take the defaults after its prefix: it walks on at random within what the
 * bound leaves it. A pending prefix stands for every schedule that begins
 * with it; the alternatives the walk did not take, at each position after the
 * prefix, name the rest of those, so a sample never repeats a schedule and,
 * run to the end, is the exhaustive search.
 *
 * DFS runs its schedules through fork servers: worker processes forked once
 * from the explorer, each of which forks one child per schedule it is sent
 * and forwards the child's report, framed with the child's pid and wait
 * status. The explorer's memory (a created device, say) is copied once per
 * worker, and the per-schedule forks run in parallel. Reports are expanded in
 * the order their prefixes were drawn, and a prefix is drawn only when the
 * draws DRAW_LAG before it have been expanded or nothing else is pending:
 * which schedules run, and which failure is the first, depends on the
 * configuration and the seed, not on the number of workers or their speed. */
#define _GNU_SOURCE
#include "op_sched_internal.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/** Most draws whose reports have not been expanded yet; at least the most workers. */
enum { DRAW_LAG = 64, MAX_WORKERS = 64 };

/** A choice prefix waiting to run, with its accumulated cost. */
typedef struct prefix {
    uint16_t *ch;
    int len;
    int p, d;
} prefix;

/** A growable stack of prefixes. */
typedef struct pstack { prefix *v; long n, cap; } pstack;

/** A running child and the report it has sent so far. */
typedef struct child {
    pid_t pid;
    int fd;
    prefix pre;
    uint8_t *buf;
    size_t len, cap;
} child;

/** @brief Push a prefix onto a stack, growing it; exits on allocation failure.
 * @param st The stack.
 * @param p The prefix (ownership moves to the stack). */
static void ps_push(pstack *st, prefix p)
{
    if (st->n == st->cap) {
        const long cap = st->cap ? st->cap * 2 : 1024;
        prefix *v = realloc(st->v, (size_t)cap * sizeof *st->v);
        if (!v) { perror("sched: realloc"); exit(2); }
        st->v = v;
        st->cap = cap;
    }
    st->v[st->n++] = p;
}

/** @brief Free every prefix a stack holds and the stack's array, leaving it empty.
 * @param st The stack. */
static void ps_free(pstack *st)
{
    for (long i = 0; i < st->n; i++) free(st->v[i].ch);
    free(st->v);
    *st = (pstack){0};
}

/** @brief Build the prefix of a path followed by an alternative.
 * @param path The choices taken so far, with their cost.
 * @param alt The alternative.
 * @param dp Its preemption cost.
 * @param dd Its deviation cost.
 * @return The new prefix. */
static prefix prefix_extend(const prefix *path, int alt, int dp, int dd)
{
    prefix p = { malloc(((size_t)path->len + 1) * sizeof(uint16_t)), path->len + 1, path->p + dp, path->d + dd };
    if (!p.ch) { perror("sched: malloc"); exit(2); }
    memcpy(p.ch, path->ch, (size_t)path->len * sizeof(uint16_t));
    p.ch[path->len] = (uint16_t)alt;
    return p;
}

/** @brief Parse a choice string ("-" or comma-separated indices) into a prefix.
 * @param s The string.
 * @param out The prefix; on failure it is zeroed and holds no allocation.
 * @return 0 on success, -1 on a malformed string or an allocation failure. */
static int prefix_parse(const char *s, prefix *out)
{
    memset(out, 0, sizeof *out);
    out->ch = calloc(SCHED_MAX_CHOICES, sizeof(uint16_t));
    if (!out->ch) return -1;
    if (!s || !strcmp(s, "-") || !*s) return 0;
    while (*s) {
        char *end;
        const long v = strtol(s, &end, 10);
        if (end == s || v < 0 || v >= SCHED_MAX_ALTS || out->len >= SCHED_MAX_CHOICES) break;
        out->ch[out->len++] = (uint16_t)v;
        s = end;
        if (*s == ',') s++;
        else if (*s) break;
    }
    if (!*s) return 0;
    free(out->ch);
    memset(out, 0, sizeof *out);
    return -1;
}

/** @brief Fork a child that runs one schedule; the parent keeps the read end of its report pipe.
 * @param cfg The configuration.
 * @param pre Its prefix.
 * @param how How it chooses after the prefix (rule, seed, walk) and whether it writes its trace on a pass too; the rest is filled in here.
 * @param c Receives the child.
 * @return 0, or -1 when fork or pipe failed. */
static int child_spawn(const sched_config *cfg, prefix pre, sched_child_plan how, child *c)
{
    int fds[2];
    if (pipe(fds) != 0) return -1;
    fflush(NULL);
    const pid_t pid = fork();
    if (pid < 0) { close(fds[0]); close(fds[1]); return -1; }
    if (pid == 0) {
        close(fds[0]);
        how.cfg = cfg;
        how.prefix = pre.ch; how.prefix_len = pre.len;
        how.report_fd = fds[1];
        how.trace_path = cfg->trace_path;
        sched_child_run(&how);
    }
    close(fds[1]);
    memset(c, 0, sizeof *c);
    c->pid = pid; c->fd = fds[0]; c->pre = pre;
    return 0;
}

/** @brief Read what a child's pipe holds into its buffer.
 * @param c The child.
 * @return 1 at end of file, 0 when more may come, -1 on error. */
static int child_read(child *c)
{
    if (c->cap - c->len < 65536) {
        const size_t cap = c->cap ? c->cap * 2 : 131072;
        uint8_t *buf = realloc(c->buf, cap);
        if (!buf) return -1;
        c->buf = buf;
        c->cap = cap;
    }
    const ssize_t r = read(c->fd, c->buf + c->len, c->cap - c->len);
    if (r < 0) return errno == EINTR ? 0 : -1;
    if (r == 0) return 1;
    c->len += (size_t)r;
    return 0;
}

/** What one finished child reported. */
typedef struct child_report {
    int status;           /* SCHED_CHILD_*, or -1 when the child died without an end record */
    long steps;
    int nchoices;
    char msg[512];
    char choices[4096];
} child_report;

/** @brief Decode a child's end record at buf[at..len).
 * @param b The buffer.
 * @param at Offset of the record's first byte after the tag.
 * @param len Buffer length.
 * @param rep Receives the record.
 * @return 0, or -1 when truncated. */
static int decode_end(const uint8_t *b, size_t at, size_t len, child_report *rep)
{
    int32_t st, nc; int64_t steps; uint16_t ml, cl;
    if (at + 18 > len) return -1;
    memcpy(&st, b + at, 4); memcpy(&steps, b + at + 4, 8); memcpy(&nc, b + at + 12, 4); memcpy(&ml, b + at + 16, 2);
    at += 18;
    if (at + ml + 2 > len) return -1;
    memcpy(rep->msg, b + at, ml < 511 ? ml : 511); rep->msg[ml < 511 ? ml : 511] = 0;
    at += ml;
    memcpy(&cl, b + at, 2); at += 2;
    if (at + cl > len) return -1;
    memcpy(rep->choices, b + at, cl < 4095 ? cl : 4095); rep->choices[cl < 4095 ? cl : 4095] = 0;
    rep->status = st; rep->steps = (long)steps; rep->nchoices = nc;
    return 0;
}

/** Bounds of a DFS exploration: the pair under exploration and the configured limits. */
typedef struct bounds { int p, d, max_p, max_d; } bounds;

/** One draw: a prefix, and its child's report once that has arrived. */
typedef struct draw {
    enum { DRAW_WAITING, DRAW_RUNNING, DRAW_DONE } state;
    sched_walk walk;
    child c;
    int ws;               /* the child's wait status, -1 when its report could not be read */
} draw;

/** A fork server and the draw it is running. */
typedef struct worker {
    pid_t pid;
    int cmd_fd, rep_fd;
    draw *job;            /* NULL when idle */
    uint8_t *raw; size_t rlen, rcap;
} worker;

/** A DFS exploration. */
typedef struct explorer {
    const sched_config *cfg;
    sched_result *r;
    worker w[MAX_WORKERS];
    int nw;
    draw q[DRAW_LAG];     /* draw i is q[i % DRAW_LAG] while applied <= i < drawn */
    long drawn, applied;
    long limit;           /* draws allowed, 0 = no limit */
    bounds bd;
    pstack now, later;    /* prefixes within the pair under exploration, and beyond it */
    int sampling;
    int walk_len;         /* choices a sampled schedule is expected to make */
    uint64_t rng;         /* order of the picks; 0 = the last pushed */
} explorer;

/** @brief Fold a finished schedule's choice string, trailing defaults dropped, into the result's digest.
 *
 * The digest is a sum over the schedules, so it names the set and not the order.
 * @param r The result.
 * @param path The choices. */
static void digest_add(sched_result *r, const prefix *path)
{
    int n = path->len;
    while (n > 0 && path->ch[n - 1] == 0) n--;
    uint64_t h = 0xcbf29ce484222325ull;
    for (int i = 0; i < n; i++) h = (h ^ path->ch[i]) * 0x100000001b3ull;
    h = (h ^ (uint64_t)n) * 0x9e3779b97f4a7c15ull;
    r->set_digest += h ^ (h >> 32);
}

/** @brief Expand a finished child's choice records into new prefixes: run now, deferred, or pruned.
 * @param x The exploration.
 * @param c The child.
 * @param path Receives the schedule's choices and cost; its array holds SCHED_MAX_CHOICES.
 * @param rep Receives the end record.
 * @return 0, or -1 on a malformed report. */
static int child_expand(explorer *x, const child *c, prefix *path, child_report *rep)
{
    const bounds *bd = &x->bd;
    size_t at = 0;
    if (c->pre.len) memcpy(path->ch, c->pre.ch, (size_t)c->pre.len * sizeof(uint16_t));
    path->len = c->pre.len; path->p = c->pre.p; path->d = c->pre.d;
    rep->status = -1;
    while (at < c->len) {
        const uint8_t tag = c->buf[at++];
        if (tag == SCHED_REC_END) return decode_end(c->buf, at, c->len, rep);
        if (tag != SCHED_REC_CHOICE || at + 4 > c->len) return -1;
        uint16_t n, taken;
        memcpy(&n, c->buf + at, 2); memcpy(&taken, c->buf + at + 2, 2); at += 4;
        if (at + 2u * n > c->len || taken >= n || path->len >= SCHED_MAX_CHOICES) return -1;
        const uint8_t *cost = c->buf + at;
        for (int k = 0; k < n; k++) {
            if (k == taken) continue;
            const int dp = cost[2 * k], dd = cost[2 * k + 1];
            const int p = path->p + dp, d = path->d + dd;
            if (p > bd->max_p || d > bd->max_d) { x->r->pruned++; continue; }
            ps_push(p <= bd->p && d <= bd->d ? &x->now : &x->later, prefix_extend(path, k, dp, dd));
        }
        path->ch[path->len++] = taken;
        path->p += cost[2 * taken]; path->d += cost[2 * taken + 1];
        at += 2u * n;
    }
    return 0;
}

/** @brief Rename a failing child's trace file to the configured path, or delete a later one.
 * @param cfg The configuration.
 * @param pid The child.
 * @param keep Nonzero for the first failure. */
static void collect_trace(const sched_config *cfg, pid_t pid, int keep)
{
    if (!cfg->trace_path) return;
    char part[1024];
    snprintf(part, sizeof part, "%s.%ld.part", cfg->trace_path, (long)pid);
    if (keep) {
        if (rename(part, cfg->trace_path) != 0)
            fprintf(stderr, "sched: cannot rename %s to %s: %s\n", part, cfg->trace_path, strerror(errno));
    } else {
        unlink(part);
    }
}

/** @brief Account a finished child's end record in the result.
 * @param cfg The configuration.
 * @param c The child.
 * @param rep Its end record.
 * @param path The schedule's cost.
 * @param r The result. */
static void account(const sched_config *cfg, const child *c, const child_report *rep,
                    const prefix *path, sched_result *r)
{
    r->schedules++;
    r->steps_total += rep->steps;
    if (rep->steps > r->steps_max) r->steps_max = rep->steps;
    r->choices_total += rep->nchoices;
    if (rep->nchoices > r->choices_max) r->choices_max = rep->nchoices;
    if (rep->status == SCHED_CHILD_PASS) return;
    r->failures++;
    const int first = !r->found;
    collect_trace(cfg, c->pid, first);
    if (!first) return;
    r->found = 1;
    r->found_at = r->schedules;
    r->found_p = path->p; r->found_d = path->d;
    snprintf(r->choices, sizeof r->choices, "%s", rep->choices);
    snprintf(r->message, sizeof r->message, "%s",
             rep->status < 0 ? "child ended without a report (crash or abort)" : rep->msg);
}

/** @brief Report whether exploration must stop: a failure under stop_on_fail, or the schedule cap.
 * @param cfg The configuration.
 * @param r The result so far.
 * @return 1 to stop. */
static int must_stop(const sched_config *cfg, const sched_result *r)
{
    if (cfg->stop_on_fail && r->found) return 1;
    return cfg->max_schedules > 0 && r->schedules >= cfg->max_schedules;
}

/** @brief Read exactly n bytes, retrying short reads.
 * @param fd Descriptor.
 * @param buf Destination.
 * @param n Length.
 * @return 0, or -1 at end of file or on error. */
static int read_all(int fd, void *buf, size_t n)
{
    char *p = buf;
    while (n) {
        const ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r; n -= (size_t)r;
    }
    return 0;
}

/** @brief Body of a fork server: for each prefix received, run it in a child (child_spawn), collect its report, and send the report framed with the child's pid and wait status.
 * @param cfg The configuration.
 * @param cmd_fd Prefixes arrive here (int32 length, the walk, then the choices; length -1 ends the server).
 * @param rep_fd Frames go here (int32 pid, int32 wait status, uint64 length, report bytes). */
static void worker_main(const sched_config *cfg, int cmd_fd, int rep_fd) __attribute__((noreturn));
static void worker_main(const sched_config *cfg, int cmd_fd, int rep_fd)
{
    prefix pre = { .ch = calloc(SCHED_MAX_CHOICES, sizeof(uint16_t)) };
    if (!pre.ch) _exit(2);
    for (;;) {
        int32_t n;
        if (read_all(cmd_fd, &n, 4) != 0 || n < 0 || n > SCHED_MAX_CHOICES) _exit(0);
        sched_child_plan how = {0};
        if (read_all(cmd_fd, &how.walk, sizeof how.walk) != 0) _exit(0);
        if (n && read_all(cmd_fd, pre.ch, (size_t)n * sizeof(uint16_t)) != 0) _exit(0);
        pre.len = n;
        child c;
        if (child_spawn(cfg, pre, how, &c) != 0) _exit(2);
        int e;
        while ((e = child_read(&c)) == 0) {}
        close(c.fd);
        int ws = 0;
        while (waitpid(c.pid, &ws, 0) < 0 && errno == EINTR) {}
        const int32_t hdr[2] = { (int32_t)c.pid, e < 0 ? -1 : (int32_t)ws };
        const uint64_t len = c.len;
        if (sched_write_all(rep_fd, hdr, sizeof hdr) || sched_write_all(rep_fd, &len, 8) ||
            sched_write_all(rep_fd, c.buf, c.len))
            _exit(2);
        free(c.buf);
    }
}

/** @brief Start the fork servers.
 * @param cfg The configuration.
 * @param w The servers.
 * @param n How many.
 * @return 0, or -1 when a fork or pipe failed. */
static int workers_start(const sched_config *cfg, worker *w, int n)
{
    for (int i = 0; i < n; i++) {
        int cmd[2], rep[2];
        if (pipe(cmd) != 0) return -1;
        if (pipe(rep) != 0) return -1;
        fflush(NULL);
        const pid_t pid = fork();
        if (pid < 0) return -1;
        if (pid == 0) {
            close(cmd[1]); close(rep[0]);
            for (int k = 0; k < i; k++) { close(w[k].cmd_fd); close(w[k].rep_fd); }
            worker_main(cfg, cmd[0], rep[1]);
        }
        close(cmd[0]); close(rep[1]);
        memset(&w[i], 0, sizeof w[i]);
        w[i].pid = pid; w[i].cmd_fd = cmd[1]; w[i].rep_fd = rep[0];
    }
    return 0;
}

/** @brief End the fork servers and reap them.
 * @param w The servers.
 * @param n How many. */
static void workers_stop(worker *w, int n)
{
    for (int i = 0; i < n; i++) {
        const int32_t q = -1;
        (void)sched_write_all(w[i].cmd_fd, &q, 4);
        close(w[i].cmd_fd);
    }
    for (int i = 0; i < n; i++) {
        int ws;
        while (waitpid(w[i].pid, &ws, 0) < 0 && errno == EINTR) {}
        close(w[i].rep_fd);
        free(w[i].raw);
    }
}

/** @brief Send a draw to an idle fork server.
 * @param w The server.
 * @param job The draw.
 * @return 0, or -1 on a write error. */
static int worker_send(worker *w, draw *job)
{
    const prefix *pre = &job->c.pre;
    const int32_t n = pre->len;
    if (sched_write_all(w->cmd_fd, &n, 4) || sched_write_all(w->cmd_fd, &job->walk, sizeof job->walk) ||
        (n && sched_write_all(w->cmd_fd, pre->ch, (size_t)n * sizeof(uint16_t))))
        return -1;
    job->state = DRAW_RUNNING;
    w->job = job;
    w->rlen = 0;
    return 0;
}

/** @brief Read what a busy server sent; when a whole frame is in, store the report in its draw and leave the server idle.
 * @param w The server.
 * @return 0, or -1 on an explorer error. */
static int worker_read(worker *w)
{
    if (w->rcap - w->rlen < 65536) {
        const size_t cap = w->rcap ? w->rcap * 2 : 131072;
        uint8_t *raw = realloc(w->raw, cap);
        if (!raw) return -1;
        w->raw = raw;
        w->rcap = cap;
    }
    const ssize_t got = read(w->rep_fd, w->raw + w->rlen, w->rcap - w->rlen);
    if (got < 0) return errno == EINTR ? 0 : -1;
    if (got == 0) return -1;
    w->rlen += (size_t)got;
    if (w->rlen < 16) return 0;
    int32_t hdr[2]; uint64_t len;
    memcpy(hdr, w->raw, 8); memcpy(&len, w->raw + 8, 8);
    if (w->rlen < 16 + len) return 0;
    child *c = &w->job->c;
    c->buf = malloc(len ? len : 1);
    if (!c->buf) return -1;
    memcpy(c->buf, w->raw + 16, len);
    c->len = (size_t)len;
    c->pid = hdr[0];
    w->job->ws = hdr[1];
    w->job->state = DRAW_DONE;
    w->job = NULL;
    return 0;
}

/** @brief Advance the exploration's random state and return a number below n.
 * @param x The exploration, its state not 0.
 * @param n The limit, positive.
 * @return The number. */
static long pick_below(explorer *x, long n)
{
    /* xorshift64*: never reaches 0 from a nonzero state. */
    x->rng ^= x->rng >> 12; x->rng ^= x->rng << 25; x->rng ^= x->rng >> 27;
    return (long)((x->rng * 0x2545f4914f6cdd1dull >> 16) % (uint64_t)n);
}

/** @brief Take a prefix off the current-pair stack: the last pushed, or with a random state a uniformly drawn one.
 * @param x The exploration, the stack not empty.
 * @return The prefix. */
static prefix ps_take(explorer *x)
{
    pstack *st = &x->now;
    if (x->rng) {
        const long k = pick_below(x, st->n);
        const prefix t = st->v[k];
        st->v[k] = st->v[st->n - 1];
        st->v[st->n - 1] = t;
    }
    return st->v[--st->n];
}

/** @brief Draw the next prefix into the queue when the draw's turn has come.
 * @param x The exploration.
 * @return 1 when one was drawn; 0 when the lag, the limit, a failure or an empty stack forbids it. */
static int draw_next(explorer *x)
{
    if (x->now.n == 0 || x->drawn - x->applied >= DRAW_LAG) return 0;
    if ((x->cfg->stop_on_fail && x->r->found) || (x->limit && x->drawn >= x->limit)) return 0;
    draw *q = &x->q[x->drawn % DRAW_LAG];
    memset(q, 0, sizeof *q);
    q->c.pre = ps_take(x);
    if (x->sampling) {
        q->walk.seed = (uint64_t)pick_below(x, INT64_MAX) + 1;
        q->walk.p = x->bd.max_p - q->c.pre.p;
        q->walk.d = x->bd.max_d - q->c.pre.d;
        q->walk.len = x->walk_len;
    }
    x->drawn++;
    return 1;
}

/** @brief Expand and account the oldest draw not yet applied, whose report is in.
 * @param x The exploration.
 * @param path Scratch path of SCHED_MAX_CHOICES choices. */
static void draw_apply(explorer *x, prefix *path)
{
    draw *q = &x->q[x->applied % DRAW_LAG];
    child_report rep;
    memset(&rep, 0, sizeof rep);
    if (child_expand(x, &q->c, path, &rep) != 0) rep.status = -1;
    if (rep.status == SCHED_CHILD_PASS && !(WIFEXITED(q->ws) && WEXITSTATUS(q->ws) == 0)) rep.status = -1;
    account(x->cfg, &q->c, &rep, path, x->r);
    digest_add(x->r, path);
    free(q->c.pre.ch);
    free(q->c.buf);
    x->applied++;
}

/** @brief Hand waiting draws to idle servers, oldest first.
 * @param x The exploration.
 * @return 0, or -1 on a write error. */
static int servers_feed(explorer *x)
{
    int k = 0;
    for (long i = x->applied; i < x->drawn; i++) {
        draw *q = &x->q[i % DRAW_LAG];
        if (q->state != DRAW_WAITING) continue;
        while (k < x->nw && x->w[k].job) k++;
        if (k == x->nw) return 0;
        if (worker_send(&x->w[k], q) != 0) return -1;
    }
    return 0;
}

/** @brief Wait until a busy server has sent data, and read it from every server that has.
 * @param x The exploration, with a busy server.
 * @return 0, or -1 on an explorer error. */
static int servers_collect(explorer *x)
{
    struct pollfd pf[MAX_WORKERS];
    int np = 0, idx[MAX_WORKERS];
    for (int i = 0; i < x->nw; i++)
        if (x->w[i].job) { pf[np] = (struct pollfd){ x->w[i].rep_fd, POLLIN, 0 }; idx[np++] = i; }
    if (poll(pf, (nfds_t)np, -1) < 0) return errno == EINTR ? 0 : -1;
    for (int k = 0; k < np; k++)
        if (pf[k].revents && worker_read(&x->w[idx[k]]) != 0) return -1;
    return 0;
}

/** @brief Run the pending prefixes (and the prefixes they spawn) until none may be drawn, and expand every report.
 *
 * Drawing goes before expanding, so the sequence of the two is fixed by the
 * counts alone and never by which report is in.
 * @param x The exploration.
 * @return 0, 1 when prefixes are left because of a failure or the limit, -1 on an explorer error. */
static int run_pending(explorer *x)
{
    prefix path = { .ch = malloc(SCHED_MAX_CHOICES * sizeof(uint16_t)) };
    if (!path.ch) return -1;
    int e = 0;
    for (;;) {
        while (draw_next(x)) {}
        if (x->applied == x->drawn) break;
        if ((e = servers_feed(x)) != 0) break;
        if (x->q[x->applied % DRAW_LAG].state == DRAW_DONE) draw_apply(x, &path);
        else if ((e = servers_collect(x)) != 0) break;
    }
    free(path.ch);
    if (e != 0) return -1;
    return x->now.n > 0 || (x->cfg->stop_on_fail && x->r->found);
}

/** @brief Move every deferred prefix the pair covers onto the current-pair stack.
 * @param x The exploration. */
static void undefer(explorer *x)
{
    pstack *later = &x->later;
    long keep = 0;
    for (long i = 0; i < later->n; i++) {
        if (later->v[i].p <= x->bd.p && later->v[i].d <= x->bd.d) ps_push(&x->now, later->v[i]);
        else later->v[keep++] = later->v[i];
    }
    later->n = keep;
}

/** @brief Run the random sample of the schedules costlier than the pairs run whole, under the full bound.
 * @param x The exploration (its configuration has a sample), every prefix not yet run deferred.
 * @return As run_pending. */
static int run_sample(explorer *x)
{
    sched_result *r = x->r;
    x->bd.p = x->bd.max_p; x->bd.d = x->bd.max_d;
    r->whole = r->schedules;
    if (!x->limit || x->limit > x->drawn + x->cfg->sample) x->limit = x->drawn + x->cfg->sample;
    if (!x->rng) x->rng = 1;
    x->sampling = 1;
    x->walk_len = r->schedules ? (int)(r->choices_total / r->schedules) : 0;
    undefer(x);
    return run_pending(x);
}

/** @brief Run the bound pairs up to a cost whole, in order of p + d, then p.
 * @param x The exploration, the root prefix pending.
 * @param cost Highest p + d.
 * @return As run_pending. */
static int run_whole(explorer *x, int cost)
{
    for (int sum = 0; sum <= cost; sum++) {
        for (int p = 0; p <= sum && p <= x->bd.max_p; p++) {
            const int d = sum - p;
            if (d > x->bd.max_d) continue;
            x->bd.p = p; x->bd.d = d;
            undefer(x);
            const int e = run_pending(x);
            if (e != 0) return e;
            x->r->reached_p = p; x->r->reached_d = d;
        }
    }
    return 0;
}

/** @brief DFS over the joint bound: whole, or with a sample whole up to cost 1.
 * @param cfg The configuration.
 * @param r The result.
 * @return 0, or -1 on an explorer error. */
static int explore_dfs(const sched_config *cfg, sched_result *r)
{
    explorer *x = calloc(1, sizeof *x);
    if (!x) return -1;
    x->cfg = cfg; x->r = r;
    x->limit = cfg->max_schedules; x->rng = cfg->seed;
    x->bd = (bounds){ 0, 0, cfg->max_preemptions, cfg->max_deviations };
    x->nw = cfg->jobs > 1 ? (cfg->jobs < MAX_WORKERS ? cfg->jobs : MAX_WORKERS) : 1;
    if (workers_start(cfg, x->w, x->nw) != 0) { free(x); return -1; }
    ps_push(&x->now, (prefix){0});
    r->reached_p = r->reached_d = -1;
    const int full = cfg->max_preemptions + cfg->max_deviations;
    const int whole = cfg->sample > 0 && full > 1 ? 1 : full;
    int e = run_whole(x, whole);
    if (e == 0 && whole < full) e = run_sample(x);
    workers_stop(x->w, x->nw);
    r->complete = e == 0;
    ps_free(&x->now);
    ps_free(&x->later);
    free(x);
    return e < 0 ? -1 : 0;
}

/** @brief Run one child to completion and decode its end record (PCT and replay).
 * @param cfg The configuration.
 * @param pre Its prefix.
 * @param how As child_spawn's.
 * @param r Result.
 * @return 0, or -1 on an explorer error. */
static int run_single(const sched_config *cfg, prefix pre, sched_child_plan how, sched_result *r)
{
    child c;
    if (child_spawn(cfg, pre, how, &c) != 0) return -1;
    int e;
    while ((e = child_read(&c)) == 0) {}
    close(c.fd);
    int ws = 0;
    waitpid(c.pid, &ws, 0);
    if (e < 0) return -1;
    child_report rep;
    memset(&rep, 0, sizeof rep);
    rep.status = -1;
    size_t at = 0;
    while (at < c.len) {
        const uint8_t tag = c.buf[at++];
        if (tag == SCHED_REC_END) { if (decode_end(c.buf, at, c.len, &rep) != 0) rep.status = -1; break; }
        if (tag != SCHED_REC_CHOICE || at + 4 > c.len) return -1;
        uint16_t n; memcpy(&n, c.buf + at, 2);
        at += 4 + 2u * n;   /* a replay reports the choices past its string; nothing to expand */
    }
    if (how.trace_always && rep.status == SCHED_CHILD_PASS && cfg->trace_path) collect_trace(cfg, c.pid, 1);
    account(cfg, &c, &rep, &pre, r);
    free(c.buf);
    return 0;
}

/** @brief PCT sampling: pct_runs schedules, run i seeded from seed and i.
 * @param cfg The configuration.
 * @param r The result.
 * @return 0, or -1 on an explorer error. */
static int explore_pct(const sched_config *cfg, sched_result *r)
{
    uint64_t st = cfg->seed;
    for (long i = 0; i < cfg->pct_runs; i++) {
        st += 0x9e3779b97f4a7c15ull;
        uint64_t z = st;
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        if (run_single(cfg, (prefix){0}, (sched_child_plan){ .pct = 1, .pct_seed = z ^ (z >> 31) }, r) != 0) return -1;
        if (must_stop(cfg, r)) break;
    }
    r->complete = 0;
    return 0;
}

int sched_explore(const sched_config *cfg, sched_result *out)
{
    memset(out, 0, sizeof *out);
    if (cfg->trace_path) unlink(cfg->trace_path);
    int e = -1;
    if (cfg->mode == SCHED_MODE_DFS) e = explore_dfs(cfg, out);
    else if (cfg->mode == SCHED_MODE_PCT) e = explore_pct(cfg, out);
    else {
        prefix pre;
        if (prefix_parse(cfg->replay, &pre) != 0) { fprintf(stderr, "sched: malformed choice string\n"); return 2; }
        e = run_single(cfg, pre, (sched_child_plan){ .trace_always = 1 }, out);
        free(pre.ch);
    }
    if (e < 0) { perror("sched: explorer"); return 2; }
    return out->found ? 1 : 0;
}

void sched_print_result(const char *label, const sched_result *r)
{
    printf("sched: %s: schedules=%ld failures=%ld pruned=%ld steps/schedule max=%ld mean=%.1f "
           "choices max=%ld bound reached=(%d,%d)%s",
           label, r->schedules, r->failures, r->pruned, r->steps_max,
           r->schedules ? (double)r->steps_total / (double)r->schedules : 0.0, r->choices_max,
           r->reached_p, r->reached_d, r->complete ? " complete" : "");
    if (r->whole) printf(" whole=%ld sampled=%ld", r->whole, r->schedules - r->whole);
    if (r->found)
        printf(" FOUND at (%d,%d), schedule %ld: %s; choices %s", r->found_p, r->found_d, r->found_at, r->message, r->choices);
    else if (r->set_digest) printf(" set=%016llx", (unsigned long long)r->set_digest);
    printf("\n");
    fflush(stdout);
}
