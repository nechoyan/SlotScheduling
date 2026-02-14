#include "trace.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

struct sim_trace {
    FILE *f;
    uint16_t nodes;
    uint64_t window_slots;
    uint64_t window_index;

    uint64_t window_start_slot;
    uint64_t window_observed_slots;
    uint64_t window_requested;
    uint64_t window_served;
    uint64_t window_requeued;
    uint64_t window_backlog_sum;
    uint64_t window_backlog_max;
    uint64_t *window_src_served;
};

static int ensure_parent_dirs(const char *path)
{
    char *copy;
    char *p;

    copy = (char *)malloc(strlen(path) + 1U);
    if (copy == NULL) {
        return -ENOMEM;
    }
    strcpy(copy, path);

    for (p = copy + 1; *p != '\0'; p++) {
        if (*p != '/') {
            continue;
        }
        *p = '\0';
        if (mkdir(copy, 0755) != 0 && errno != EEXIST) {
            int rc = -errno;
            free(copy);
            return rc;
        }
        *p = '/';
    }

    free(copy);
    return 0;
}

static int write_header(struct sim_trace *trace)
{
    uint16_t src;

    fprintf(trace->f,
            "window_idx,slot_start,slot_end,window_slots,requested,served,"
            "requeued,backlog_mean,backlog_max,jain_fairness,share_stddev,"
            "share_cov");
    for (src = 0; src < trace->nodes; src++) {
        fprintf(trace->f, ",src%u_served", src);
    }
    fprintf(trace->f, "\n");
    return 0;
}

static int flush_window(struct sim_trace *trace, uint64_t slot_end)
{
    uint16_t src;
    double fairness_num = 0.0;
    double fairness_den = 0.0;
    double mean = 0.0;
    double var = 0.0;
    double stddev = 0.0;
    double cov = 0.0;
    double backlog_mean = 0.0;

    if (trace->window_observed_slots == 0) {
        return 0;
    }

    for (src = 0; src < trace->nodes; src++) {
        double v = (double)trace->window_src_served[src];
        fairness_num += v;
        fairness_den += v * v;
        mean += v;
    }
    mean /= (double)trace->nodes;

    for (src = 0; src < trace->nodes; src++) {
        double dv = (double)trace->window_src_served[src] - mean;
        var += dv * dv;
    }
    var /= (double)trace->nodes;
    stddev = sqrt(var);
    if (mean > 0.0) {
        cov = stddev / mean;
    }

    backlog_mean = (double)trace->window_backlog_sum /
            (double)trace->window_observed_slots;

    fprintf(trace->f,
            "%llu,%llu,%llu,%llu,%llu,%llu,%llu,%.6f,%llu,%.8f,%.8f,%.8f",
            (unsigned long long)trace->window_index,
            (unsigned long long)trace->window_start_slot,
            (unsigned long long)slot_end,
            (unsigned long long)trace->window_observed_slots,
            (unsigned long long)trace->window_requested,
            (unsigned long long)trace->window_served,
            (unsigned long long)trace->window_requeued,
            backlog_mean,
            (unsigned long long)trace->window_backlog_max,
            (fairness_den > 0.0) ?
                    ((fairness_num * fairness_num) /
                    ((double)trace->nodes * fairness_den)) : 0.0,
            stddev, cov);

    for (src = 0; src < trace->nodes; src++) {
        fprintf(trace->f, ",%llu",
                (unsigned long long)trace->window_src_served[src]);
    }
    fprintf(trace->f, "\n");

    trace->window_index++;
    trace->window_observed_slots = 0;
    trace->window_requested = 0;
    trace->window_served = 0;
    trace->window_requeued = 0;
    trace->window_backlog_sum = 0;
    trace->window_backlog_max = 0;
    memset(trace->window_src_served, 0,
            sizeof(*trace->window_src_served) * trace->nodes);
    trace->window_start_slot = slot_end + 1U;

    return 0;
}

int sim_trace_init(struct sim_trace **out_trace, const char *path,
        uint16_t nodes, uint64_t window_slots)
{
    struct sim_trace *trace;
    int rc;

    if (out_trace == NULL || path == NULL || nodes == 0 || window_slots == 0) {
        return -EINVAL;
    }

    rc = ensure_parent_dirs(path);
    if (rc != 0) {
        return rc;
    }

    trace = (struct sim_trace *)calloc(1, sizeof(*trace));
    if (trace == NULL) {
        return -ENOMEM;
    }

    trace->window_src_served = (uint64_t *)calloc(nodes,
            sizeof(*trace->window_src_served));
    if (trace->window_src_served == NULL) {
        free(trace);
        return -ENOMEM;
    }

    trace->f = fopen(path, "w");
    if (trace->f == NULL) {
        rc = -errno;
        free(trace->window_src_served);
        free(trace);
        return rc;
    }

    trace->nodes = nodes;
    trace->window_slots = window_slots;
    trace->window_start_slot = 0;

    write_header(trace);
    *out_trace = trace;
    return 0;
}

void sim_trace_destroy(struct sim_trace *trace)
{
    if (trace == NULL) {
        return;
    }
    if (trace->f != NULL) {
        fclose(trace->f);
    }
    free(trace->window_src_served);
    free(trace);
}

int sim_trace_record_slot(struct sim_trace *trace, uint64_t slot,
        uint64_t requested, uint64_t served, uint64_t requeued,
        uint64_t backlog, const uint32_t *served_by_src, uint16_t n_src)
{
    uint16_t src;

    if (trace == NULL || served_by_src == NULL || n_src != trace->nodes) {
        return -EINVAL;
    }

    if (trace->window_observed_slots == 0) {
        trace->window_start_slot = slot;
    }

    trace->window_observed_slots++;
    trace->window_requested += requested;
    trace->window_served += served;
    trace->window_requeued += requeued;
    trace->window_backlog_sum += backlog;
    if (backlog > trace->window_backlog_max) {
        trace->window_backlog_max = backlog;
    }

    for (src = 0; src < n_src; src++) {
        trace->window_src_served[src] += served_by_src[src];
    }

    if (trace->window_observed_slots >= trace->window_slots) {
        return flush_window(trace, slot);
    }

    return 0;
}

int sim_trace_finalize(struct sim_trace *trace)
{
    if (trace == NULL) {
        return -EINVAL;
    }

    if (trace->window_observed_slots > 0) {
        int rc = flush_window(trace, trace->window_start_slot +
                trace->window_observed_slots - 1U);
        if (rc != 0) {
            return rc;
        }
    }

    fflush(trace->f);
    return 0;
}
