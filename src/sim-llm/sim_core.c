#include "sim_core.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#include "controller_model.h"
#include "metrics.h"
#include "trace.h"
#include "workload_ring.h"
#include "../graph-algo/sched_bmatch4.h"

#define CONVERGENCE_COV_THRESHOLD 0.05
#define CONVERGENCE_STABLE_WINDOWS 3U

struct run_state {
    void *scheduler_state;
    struct controller_model *controller;
    struct workload_ring_state *workload;
    struct sim_trace *trace;
    struct sim_metrics metrics;

    struct sim_admission *batch_allocs;
    struct sim_admission *slot_served;
    struct sim_admission *slot_missed;
    struct ring_demand *slot_demands;

    uint8_t *slot_seen_dst;
    uint32_t *slot_src_served;
    uint64_t *window_src_served;
    double *batch_compute_us_samples;
    uint32_t n_batch_compute_us_samples;
    uint32_t batch_compute_us_cap;
    double ops_per_batch_sum;
    uint32_t n_ops_per_batch;

    uint32_t max_allocs_per_batch;
    uint32_t max_allocs_per_slot;
    uint32_t max_demands_per_slot;

    uint64_t window_slots_seen;
    uint32_t convergence_stable_windows;
    int64_t convergence_slots;
};

static double percentile_sorted_double(const double *sorted, uint32_t n, double p)
{
    double pos;
    uint32_t idx;

    if (n == 0) {
        return 0.0;
    }
    if (p <= 0.0) {
        return sorted[0];
    }
    if (p >= 1.0) {
        return sorted[n - 1U];
    }

    pos = p * (double)(n - 1U);
    idx = (uint32_t)pos;
    if (idx + 1U >= n) {
        return sorted[n - 1U];
    }

    return sorted[idx] + (sorted[idx + 1U] - sorted[idx]) * (pos - (double)idx);
}

static int cmp_double(const void *a, const void *b)
{
    const double aa = *(const double *)a;
    const double bb = *(const double *)b;
    if (aa < bb) {
        return -1;
    }
    if (aa > bb) {
        return 1;
    }
    return 0;
}

static int reserve_batch_samples(struct run_state *st, uint32_t need)
{
    double *new_samples;
    uint32_t new_cap;

    if (need <= st->batch_compute_us_cap) {
        return 0;
    }

    new_cap = (st->batch_compute_us_cap == 0) ? 64U : st->batch_compute_us_cap;
    while (new_cap < need) {
        if (new_cap > UINT32_MAX / 2U) {
            return -ENOMEM;
        }
        new_cap *= 2U;
    }

    new_samples = (double *)realloc(st->batch_compute_us_samples,
            sizeof(*new_samples) * new_cap);
    if (new_samples == NULL) {
        return -ENOMEM;
    }

    st->batch_compute_us_samples = new_samples;
    st->batch_compute_us_cap = new_cap;
    return 0;
}

static int record_batch_compute_sample(struct run_state *st, double sample_us)
{
    int rc;

    rc = reserve_batch_samples(st, st->n_batch_compute_us_samples + 1U);
    if (rc != 0) {
        return rc;
    }

    st->batch_compute_us_samples[st->n_batch_compute_us_samples++] = sample_us;
    return 0;
}

static double window_share_cov(const uint64_t *per_src, uint16_t nodes)
{
    uint16_t i;
    double mean = 0.0;
    double var = 0.0;

    for (i = 0; i < nodes; i++) {
        mean += (double)per_src[i];
    }
    mean /= (double)nodes;
    if (mean <= 0.0) {
        return 0.0;
    }

    for (i = 0; i < nodes; i++) {
        double dv = (double)per_src[i] - mean;
        var += dv * dv;
    }
    var /= (double)nodes;
    return sqrt(var) / mean;
}

static void update_convergence_window(struct run_state *st,
        const struct sim_config *cfg, uint64_t slot)
{
    double cov;

    if (st->window_slots_seen < cfg->trace_window_slots) {
        return;
    }

    cov = window_share_cov(st->window_src_served, cfg->nodes);
    if (cov < CONVERGENCE_COV_THRESHOLD) {
        st->convergence_stable_windows++;
    } else {
        st->convergence_stable_windows = 0;
    }

    if (st->convergence_slots < 0 &&
            st->convergence_stable_windows >= CONVERGENCE_STABLE_WINDOWS) {
        st->convergence_slots = (int64_t)slot;
    }

    memset(st->window_src_served, 0,
            sizeof(*st->window_src_served) * cfg->nodes);
    st->window_slots_seen = 0;
}

static int validate_areq_packets(const struct ring_demand *demands,
        uint32_t n_demands, uint16_t nodes, uint32_t *areq_packets)
{
    uint8_t *seen;
    uint16_t src;
    uint32_t i;
    uint32_t packets = 0;

    seen = (uint8_t *)calloc((size_t)nodes * nodes, sizeof(*seen));
    if (seen == NULL) {
        return -ENOMEM;
    }

    for (i = 0; i < n_demands; i++) {
        seen[(size_t)demands[i].src * nodes + demands[i].dst] = 1;
    }

    for (src = 0; src < nodes; src++) {
        uint32_t dst_count = 0;
        uint16_t dst;
        for (dst = 0; dst < nodes; dst++) {
            if (seen[(size_t)src * nodes + dst]) {
                dst_count++;
            }
        }
        if (dst_count > 0) {
            packets += (dst_count + 9U) / 10U;
        }
    }

    free(seen);
    *areq_packets = packets;
    return 0;
}

static int init_run_state(const struct sim_config *cfg,
        const struct scheduler_iface *scheduler,
        struct run_state *st)
{
    int rc;

    memset(st, 0, sizeof(*st));

    st->max_allocs_per_batch =
            (uint32_t)cfg->batch_size * cfg->nodes * cfg->capacity_per_node;
    st->max_allocs_per_slot = (uint32_t)cfg->nodes * cfg->capacity_per_node;
    st->max_demands_per_slot =
            (uint32_t)cfg->nodes * cfg->channels * cfg->bucket_streams;

    st->batch_allocs = (struct sim_admission *)malloc(
            sizeof(*st->batch_allocs) * st->max_allocs_per_batch);
    st->slot_served = (struct sim_admission *)malloc(
            sizeof(*st->slot_served) * st->max_allocs_per_slot);
    st->slot_missed = (struct sim_admission *)malloc(
            sizeof(*st->slot_missed) * st->max_allocs_per_slot);
    st->slot_demands = (struct ring_demand *)malloc(
            sizeof(*st->slot_demands) * st->max_demands_per_slot);
    st->slot_seen_dst = (uint8_t *)calloc((size_t)cfg->nodes * cfg->nodes,
            sizeof(*st->slot_seen_dst));
    st->slot_src_served = (uint32_t *)calloc(cfg->nodes,
            sizeof(*st->slot_src_served));
    st->window_src_served = (uint64_t *)calloc(cfg->nodes,
            sizeof(*st->window_src_served));

    if (st->batch_allocs == NULL || st->slot_served == NULL ||
            st->slot_missed == NULL || st->slot_demands == NULL ||
            st->slot_seen_dst == NULL || st->slot_src_served == NULL ||
            st->window_src_served == NULL) {
        return -ENOMEM;
    }

    st->batch_compute_us_samples = NULL;
    st->n_batch_compute_us_samples = 0;
    st->batch_compute_us_cap = 0;
    st->ops_per_batch_sum = 0.0;
    st->n_ops_per_batch = 0;
    st->window_slots_seen = 0;
    st->convergence_stable_windows = 0;
    st->convergence_slots = -1;

    rc = scheduler->init(&st->scheduler_state, cfg);
    if (rc != 0) {
        return rc;
    }

    rc = controller_model_init(&st->controller, cfg->nodes, cfg->batch_size,
            cfg->warmup_slots + cfg->run_slots + cfg->batch_size +
            cfg->controller_delay_slots + cfg->controller_jitter_slots + 8U,
            cfg->controller_delay_slots, cfg->controller_jitter_slots,
            cfg->seed ^ 0xA5A5A5A5U);
    if (rc != 0) {
        return rc;
    }

    rc = workload_ring_init(&st->workload, cfg->nodes, cfg->channels,
            cfg->bucket_streams, cfg->offered_load, cfg->seed);
    if (rc != 0) {
        return rc;
    }

    rc = metrics_init(&st->metrics, cfg->nodes);
    if (rc != 0) {
        return rc;
    }

    if (cfg->emit_trace) {
        rc = sim_trace_init(&st->trace, cfg->trace_path,
                cfg->nodes, cfg->trace_window_slots);
        if (rc != 0) {
            return rc;
        }
    }

    return 0;
}

static void destroy_run_state(const struct scheduler_iface *scheduler,
        struct run_state *st)
{
    if (scheduler != NULL && scheduler->destroy != NULL &&
            st->scheduler_state != NULL) {
        scheduler->destroy(st->scheduler_state);
    }

    controller_model_destroy(st->controller);
    workload_ring_destroy(st->workload);
    sim_trace_destroy(st->trace);
    metrics_destroy(&st->metrics);

    free(st->batch_allocs);
    free(st->slot_served);
    free(st->slot_missed);
    free(st->slot_demands);
    free(st->slot_seen_dst);
    free(st->slot_src_served);
    free(st->window_src_served);
    free(st->batch_compute_us_samples);
}

static int run_simulation(const struct sim_config *cfg,
        const struct scheduler_iface *scheduler, struct run_state *st,
        int check_invariants, int *out_invariants_ok,
        uint64_t *out_global_requested, uint64_t *out_global_served)
{
    uint64_t slot;
    uint64_t active_end = cfg->warmup_slots + cfg->run_slots;
    uint64_t total_slots = active_end + cfg->batch_size +
            cfg->controller_delay_slots + cfg->controller_jitter_slots + 2U;
    uint64_t global_requested = 0;
    uint64_t global_served = 0;
    int invariants_ok = 1;

    for (slot = 0; slot < total_slots; slot++) {
        uint32_t n_demands = 0;
        uint64_t requested_in_slot = 0;
        uint64_t requeued_in_slot = 0;
        uint32_t i;

        if (slot >= cfg->warmup_slots && slot < active_end) {
            memset(st->slot_src_served, 0,
                    sizeof(*st->slot_src_served) * cfg->nodes);
        }

        if (slot < active_end) {
            uint32_t areq_packets = 0;
            int rc;

            rc = workload_ring_generate(st->workload, slot,
                    st->slot_demands, st->max_demands_per_slot, &n_demands);
            if (rc != 0 && rc != -ENOBUFS) {
                return rc;
            }

            memset(st->slot_seen_dst, 0, (size_t)cfg->nodes * cfg->nodes);

            for (i = 0; i < n_demands; i++) {
                const struct ring_demand *d = &st->slot_demands[i];
                int enr;

                enr = scheduler->enqueue_demand(st->scheduler_state,
                        d->src, d->dst, d->amount, slot);
                if (enr != 0) {
                    return enr;
                }

                global_requested += d->amount;
                requested_in_slot += d->amount;

                if (slot >= cfg->warmup_slots) {
                    metrics_record_request(&st->metrics, d->amount);
                }
                st->slot_seen_dst[(size_t)d->src * cfg->nodes + d->dst] = 1;
            }

            rc = validate_areq_packets(st->slot_demands, n_demands,
                    cfg->nodes, &areq_packets);
            if (rc != 0) {
                return rc;
            }

            if (slot >= cfg->warmup_slots) {
                metrics_record_areq_packets(&st->metrics, areq_packets);
            }
        }

        if (slot < active_end && (slot % cfg->batch_size == 0)) {
            uint32_t n_allocs = 0;
            uint32_t packet_count = 0;
            uint64_t alloc_first_slot = slot + cfg->controller_delay_slots +
                    cfg->controller_jitter_slots;
            struct timeval tv_start;
            struct timeval tv_end;
            double batch_us = 0.0;
            int rc;

            gettimeofday(&tv_start, NULL);
            rc = scheduler->allocate_batch(st->scheduler_state, alloc_first_slot,
                    cfg->batch_size, st->batch_allocs,
                    st->max_allocs_per_batch, &n_allocs);
            if (rc != 0) {
                return rc;
            }

            if (check_invariants) {
                int valid = sched_bmatch4_validate_batch(
                        (const struct sched_bmatch4_allocation *)st->batch_allocs,
                        n_allocs, cfg->nodes,
                        scheduler->capacity_per_node(st->scheduler_state));
                if (valid != 0) {
                    invariants_ok = 0;
                }
            }

            rc = controller_model_ingest_batch(st->controller, slot,
                    st->batch_allocs, n_allocs, &packet_count);
            if (rc != 0) {
                return rc;
            }
            gettimeofday(&tv_end, NULL);
            batch_us = (double)(tv_end.tv_sec - tv_start.tv_sec) * 1e6 +
                    (double)(tv_end.tv_usec - tv_start.tv_usec);

            if (slot >= cfg->warmup_slots) {
                double ops_proxy = (double)cfg->batch_size *
                        (double)cfg->nodes * (double)cfg->nodes;

                metrics_record_alloc_packets(&st->metrics, packet_count);
                rc = record_batch_compute_sample(st, batch_us);
                if (rc != 0) {
                    return rc;
                }
                st->ops_per_batch_sum += ops_proxy;
                st->n_ops_per_batch++;
            }
        }

        {
            uint32_t n_served = 0;
            uint32_t n_missed = 0;
            int rc;

            rc = controller_model_deliver_slot(st->controller, slot,
                    st->slot_served, st->max_allocs_per_slot, &n_served,
                    st->slot_missed, st->max_allocs_per_slot, &n_missed);
            if (rc != 0) {
                return rc;
            }

            global_served += n_served;

            if (slot >= cfg->warmup_slots && slot < active_end) {
                metrics_record_alloc_attempt(&st->metrics, n_served + n_missed);
            }

            for (i = 0; i < n_served; i++) {
                if (slot >= cfg->warmup_slots && slot < active_end) {
                    uint64_t delay = st->slot_served[i].admit_slot -
                            st->slot_served[i].request_slot;
                    int mrc;
                    mrc = metrics_record_served(&st->metrics,
                            st->slot_served[i].src, delay);
                    if (mrc != 0) {
                        return mrc;
                    }
                    mrc = metrics_record_rtt_proxy(&st->metrics, 2U *
                            (cfg->controller_delay_slots + delay));
                    if (mrc != 0) {
                        return mrc;
                    }
                    st->slot_src_served[st->slot_served[i].src]++;
                }
            }

            for (i = 0; i < n_missed; i++) {
                int enr;

                if (slot >= cfg->warmup_slots && slot < active_end) {
                    metrics_record_deadline_miss(&st->metrics, 1);
                    metrics_record_requeue(&st->metrics, 1);
                    requeued_in_slot++;
                }

                enr = scheduler->enqueue_demand(st->scheduler_state,
                        st->slot_missed[i].src, st->slot_missed[i].dst,
                        1, slot);
                if (enr != 0) {
                    return enr;
                }
            }

            if (slot >= cfg->warmup_slots && slot < active_end) {
                uint64_t backlog = scheduler->pending_backlog(st->scheduler_state) +
                        controller_model_pending(st->controller);
                int trc;
                int mrc;

                mrc = metrics_record_backlog(&st->metrics, backlog);
                if (mrc != 0) {
                    return mrc;
                }

                for (i = 0; i < cfg->nodes; i++) {
                    st->window_src_served[i] += st->slot_src_served[i];
                }
                st->window_slots_seen++;
                update_convergence_window(st, cfg, slot);

                if (st->trace != NULL) {
                    trc = sim_trace_record_slot(st->trace, slot,
                            requested_in_slot, n_served, requeued_in_slot,
                            backlog, st->slot_src_served, cfg->nodes);
                    if (trc != 0) {
                        return trc;
                    }
                }
            }
        }

        if (scheduler->drain_spent != NULL) {
            scheduler->drain_spent(st->scheduler_state);
        }
    }

    if (st->window_slots_seen > 0) {
        update_convergence_window(st, cfg, total_slots - 1U);
    }
    if (st->trace != NULL) {
        int trc = sim_trace_finalize(st->trace);
        if (trc != 0) {
            return trc;
        }
    }

    *out_invariants_ok = invariants_ok;
    *out_global_requested = global_requested;
    *out_global_served = global_served;
    return 0;
}

int sim_run_once(const struct sim_config *cfg,
        const struct scheduler_iface *scheduler,
        struct sim_run_result *result,
        int check_invariants)
{
    struct run_state st;
    uint64_t global_requested = 0;
    uint64_t global_served = 0;
    uint64_t pending_end;
    int invariants_ok = 1;
    double batch_compute_us_mean = 0.0;
    double batch_compute_us_p99 = 0.0;
    int rc;

    if (cfg == NULL || scheduler == NULL || result == NULL) {
        return -EINVAL;
    }

    memset(result, 0, sizeof(*result));

    rc = init_run_state(cfg, scheduler, &st);
    if (rc != 0) {
        destroy_run_state(scheduler, &st);
        return rc;
    }

    rc = run_simulation(cfg, scheduler, &st, check_invariants,
            &invariants_ok, &global_requested, &global_served);
    if (rc != 0) {
        destroy_run_state(scheduler, &st);
        return rc;
    }

    pending_end = scheduler->pending_backlog(st.scheduler_state) +
            controller_model_pending(st.controller);

    if (check_invariants &&
            global_requested != (global_served + pending_end)) {
        invariants_ok = 0;
    }

    rc = metrics_finalize(&st.metrics, cfg->run_slots,
            cfg->nodes, scheduler->capacity_per_node(st.scheduler_state));
    if (rc != 0) {
        destroy_run_state(scheduler, &st);
        return rc;
    }

    snprintf(result->scheduler, sizeof(result->scheduler), "%s", scheduler->name);
    result->seed = cfg->seed;
    result->nodes = cfg->nodes;
    result->channels = cfg->channels;
    result->bucket_streams = cfg->bucket_streams;
    result->offered_load = cfg->offered_load;
    result->controller_delay_slots = cfg->controller_delay_slots;
    result->controller_jitter_slots = cfg->controller_jitter_slots;
    result->deadline_slots = cfg->deadline_slots;

    result->admitted_load = st.metrics.admitted_load;
    result->utilization = st.metrics.utilization;
    result->p50_delay_slots = st.metrics.p50_delay_slots;
    result->p95_delay_slots = st.metrics.p95_delay_slots;
    result->p99_delay_slots = st.metrics.p99_delay_slots;
    result->max_delay_slots = st.metrics.max_delay_slots;
    result->deadline_miss_rate = st.metrics.deadline_miss_rate;
    result->jain_fairness = st.metrics.jain_fairness;
    result->alloc_pkts_per_slot = st.metrics.alloc_pkts_per_slot;
    result->areq_pkts_per_slot = st.metrics.areq_pkts_per_slot;
    result->requeue_rate = st.metrics.requeue_rate;
    result->backlog_p95 = st.metrics.backlog_p95;
    result->backlog_p99 = st.metrics.backlog_p99;
    result->rtt_proxy_p99 = st.metrics.rtt_proxy_p99;
    result->offered_load_total = cfg->offered_load *
            (double)cfg->nodes * cfg->channels * cfg->bucket_streams;
    result->admitted_load_per_node = (cfg->nodes > 0) ?
            (result->admitted_load / (double)cfg->nodes) : 0.0;

    if (st.n_batch_compute_us_samples > 0) {
        uint32_t i;
        double *sorted;

        for (i = 0; i < st.n_batch_compute_us_samples; i++) {
            batch_compute_us_mean += st.batch_compute_us_samples[i];
        }
        batch_compute_us_mean /= (double)st.n_batch_compute_us_samples;

        sorted = (double *)malloc(sizeof(*sorted) * st.n_batch_compute_us_samples);
        if (sorted == NULL) {
            destroy_run_state(scheduler, &st);
            return -ENOMEM;
        }
        memcpy(sorted, st.batch_compute_us_samples,
                sizeof(*sorted) * st.n_batch_compute_us_samples);
        qsort(sorted, st.n_batch_compute_us_samples, sizeof(*sorted), &cmp_double);
        batch_compute_us_p99 = percentile_sorted_double(sorted,
                st.n_batch_compute_us_samples, 0.99);
        free(sorted);
    }

    result->batch_compute_us_mean = batch_compute_us_mean;
    result->batch_compute_us_p99 = batch_compute_us_p99;
    result->ops_per_batch_mean = (st.n_ops_per_batch > 0) ?
            (st.ops_per_batch_sum / (double)st.n_ops_per_batch) : 0.0;
    if (cfg->timeslot_ns > 0) {
        double batch_budget_us = ((double)cfg->batch_size *
                (double)cfg->timeslot_ns) / 1000.0;
        result->control_budget_util = (batch_budget_us > 0.0) ?
                (result->batch_compute_us_mean / batch_budget_us) : 0.0;
    } else {
        result->control_budget_util = 0.0;
    }
    result->convergence_slots = st.convergence_slots;

    result->total_requested = st.metrics.total_requested;
    result->total_served = st.metrics.total_served;
    result->pending_backlog_end = pending_end;

    result->invariants_ok = invariants_ok;

    destroy_run_state(scheduler, &st);
    return 0;
}

int sim_append_result_csv(const char *path,
        const struct sim_run_result *result)
{
    FILE *f;
    FILE *rf;
    int exists;
    int legacy_mode = 0;
    char header_line[2048];

    if (path == NULL || result == NULL) {
        return -EINVAL;
    }

    exists = (access(path, F_OK) == 0);

    if (exists) {
        rf = fopen(path, "r");
        if (rf != NULL) {
            if (fgets(header_line, sizeof(header_line), rf) != NULL) {
                if (strstr(header_line, "offered_load_total") == NULL) {
                    legacy_mode = 1; /* pre-v2 */
                } else if (strstr(header_line, "control_budget_util") == NULL) {
                    legacy_mode = 2; /* v2 pre-paper */
                }
            }
            fclose(rf);
        }
    }

    f = fopen(path, exists ? "a" : "w");
    if (f == NULL) {
        return -errno;
    }

    if (!exists) {
        fprintf(f,
                "scheduler,seed,nodes,channels,bucket_streams,offered_load,"
                "controller_delay_slots,controller_jitter_slots,"
                "admitted_load,utilization,p50_delay_slots,p95_delay_slots,"
                "p99_delay_slots,max_delay_slots,deadline_slots,"
                "deadline_miss_rate,jain_fairness,alloc_pkts_per_slot,"
                "areq_pkts_per_slot,total_requested,total_served,"
                "pending_backlog_end,invariants_ok,offered_load_total,"
                "admitted_load_per_node,batch_compute_us_mean,"
                "batch_compute_us_p99,ops_per_batch_mean,"
                "control_budget_util,requeue_rate,backlog_p95,backlog_p99,"
                "rtt_proxy_p99,convergence_slots\n");
    }

    if (legacy_mode) {
        fprintf(f,
                "%s,%u,%u,%u,%u,%.6f,%u,%u,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%u,"
                "%.8f,%.8f,%.6f,%.6f,%llu,%llu,%llu,%d\n",
                result->scheduler,
                result->seed,
                result->nodes,
                result->channels,
                result->bucket_streams,
                result->offered_load,
                result->controller_delay_slots,
                result->controller_jitter_slots,
                result->admitted_load,
                result->utilization,
                result->p50_delay_slots,
                result->p95_delay_slots,
                result->p99_delay_slots,
                result->max_delay_slots,
                result->deadline_slots,
                result->deadline_miss_rate,
                result->jain_fairness,
                result->alloc_pkts_per_slot,
                result->areq_pkts_per_slot,
                (unsigned long long)result->total_requested,
                (unsigned long long)result->total_served,
                (unsigned long long)result->pending_backlog_end,
                result->invariants_ok);
    } else if (legacy_mode == 2) {
        fprintf(f,
                "%s,%u,%u,%u,%u,%.6f,%u,%u,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%u,"
                "%.8f,%.8f,%.6f,%.6f,%llu,%llu,%llu,%d,%.6f,%.6f,%.6f,%.6f,%.2f\n",
                result->scheduler,
                result->seed,
                result->nodes,
                result->channels,
                result->bucket_streams,
                result->offered_load,
                result->controller_delay_slots,
                result->controller_jitter_slots,
                result->admitted_load,
                result->utilization,
                result->p50_delay_slots,
                result->p95_delay_slots,
                result->p99_delay_slots,
                result->max_delay_slots,
                result->deadline_slots,
                result->deadline_miss_rate,
                result->jain_fairness,
                result->alloc_pkts_per_slot,
                result->areq_pkts_per_slot,
                (unsigned long long)result->total_requested,
                (unsigned long long)result->total_served,
                (unsigned long long)result->pending_backlog_end,
                result->invariants_ok,
                result->offered_load_total,
                result->admitted_load_per_node,
                result->batch_compute_us_mean,
                result->batch_compute_us_p99,
                result->ops_per_batch_mean);
    } else {
        fprintf(f,
                "%s,%u,%u,%u,%u,%.6f,%u,%u,%.6f,%.6f,%.6f,%.6f,%.6f,%.6f,%u,"
                "%.8f,%.8f,%.6f,%.6f,%llu,%llu,%llu,%d,%.6f,%.6f,%.6f,%.6f,%.2f,"
                "%.6f,%.8f,%.6f,%.6f,%.6f,%lld\n",
                result->scheduler,
                result->seed,
                result->nodes,
                result->channels,
                result->bucket_streams,
                result->offered_load,
                result->controller_delay_slots,
                result->controller_jitter_slots,
                result->admitted_load,
                result->utilization,
                result->p50_delay_slots,
                result->p95_delay_slots,
                result->p99_delay_slots,
                result->max_delay_slots,
                result->deadline_slots,
                result->deadline_miss_rate,
                result->jain_fairness,
                result->alloc_pkts_per_slot,
                result->areq_pkts_per_slot,
                (unsigned long long)result->total_requested,
                (unsigned long long)result->total_served,
                (unsigned long long)result->pending_backlog_end,
                result->invariants_ok,
                result->offered_load_total,
                result->admitted_load_per_node,
                result->batch_compute_us_mean,
                result->batch_compute_us_p99,
                result->ops_per_batch_mean,
                result->control_budget_util,
                result->requeue_rate,
                result->backlog_p95,
                result->backlog_p99,
                result->rtt_proxy_p99,
                (long long)result->convergence_slots);
    }

    fclose(f);
    return 0;
}
