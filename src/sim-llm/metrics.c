#include "metrics.h"

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static int reserve_u64_samples(uint64_t **samples, size_t *cap, size_t need)
{
    uint64_t *new_samples;
    size_t new_cap;

    if (need <= *cap) {
        return 0;
    }

    new_cap = (*cap == 0) ? 1024 : *cap;
    while (new_cap < need) {
        if (new_cap > (SIZE_MAX / 2U)) {
            return -ENOMEM;
        }
        new_cap *= 2U;
    }

    new_samples = (uint64_t *)realloc(*samples,
            sizeof(*new_samples) * new_cap);
    if (new_samples == NULL) {
        return -ENOMEM;
    }

    *samples = new_samples;
    *cap = new_cap;
    return 0;
}

static int cmp_u64(const void *a, const void *b)
{
    const uint64_t aa = *(const uint64_t *)a;
    const uint64_t bb = *(const uint64_t *)b;
    if (aa < bb) {
        return -1;
    }
    if (aa > bb) {
        return 1;
    }
    return 0;
}

static double percentile_of_sorted(const uint64_t *sorted, size_t n, double p)
{
    double pos;
    size_t idx;

    if (n == 0) {
        return 0.0;
    }

    if (p <= 0.0) {
        return (double)sorted[0];
    }
    if (p >= 1.0) {
        return (double)sorted[n - 1U];
    }

    pos = p * (double)(n - 1U);
    idx = (size_t)pos;

    if (idx + 1U >= n) {
        return (double)sorted[n - 1U];
    }

    return (double)sorted[idx] +
            ((double)sorted[idx + 1U] - (double)sorted[idx]) * (pos - (double)idx);
}

int metrics_init(struct sim_metrics *metrics, uint16_t nodes)
{
    if (metrics == NULL || nodes == 0) {
        return -EINVAL;
    }

    memset(metrics, 0, sizeof(*metrics));

    metrics->per_src_served = (uint64_t *)calloc(nodes, sizeof(*metrics->per_src_served));
    if (metrics->per_src_served == NULL) {
        return -ENOMEM;
    }

    metrics->nodes = nodes;
    return 0;
}

void metrics_destroy(struct sim_metrics *metrics)
{
    if (metrics == NULL) {
        return;
    }

    free(metrics->per_src_served);
    free(metrics->delay_samples);
    free(metrics->backlog_samples);
    free(metrics->rtt_proxy_samples);
    memset(metrics, 0, sizeof(*metrics));
}

int metrics_record_request(struct sim_metrics *metrics, uint32_t amount)
{
    metrics->total_requested += amount;
    return 0;
}

int metrics_record_alloc_attempt(struct sim_metrics *metrics, uint32_t amount)
{
    metrics->total_alloc_attempts += amount;
    return 0;
}

int metrics_record_served(struct sim_metrics *metrics, uint16_t src,
        uint64_t delay_slots)
{
    int rc;

    if (src >= metrics->nodes) {
        return -EINVAL;
    }

    rc = reserve_u64_samples(&metrics->delay_samples, &metrics->delay_cap,
            metrics->n_delay_samples + 1U);
    if (rc != 0) {
        return rc;
    }

    metrics->delay_samples[metrics->n_delay_samples++] = delay_slots;
    metrics->per_src_served[src]++;
    metrics->total_served++;

    return 0;
}

int metrics_record_deadline_miss(struct sim_metrics *metrics, uint32_t amount)
{
    metrics->total_deadline_miss += amount;
    return 0;
}

int metrics_record_requeue(struct sim_metrics *metrics, uint32_t amount)
{
    metrics->total_requeued += amount;
    return 0;
}

int metrics_record_backlog(struct sim_metrics *metrics, uint64_t backlog)
{
    int rc;

    rc = reserve_u64_samples(&metrics->backlog_samples, &metrics->backlog_cap,
            metrics->n_backlog_samples + 1U);
    if (rc != 0) {
        return rc;
    }

    metrics->backlog_samples[metrics->n_backlog_samples++] = backlog;
    return 0;
}

int metrics_record_rtt_proxy(struct sim_metrics *metrics, uint64_t rtt_proxy_slots)
{
    int rc;

    rc = reserve_u64_samples(&metrics->rtt_proxy_samples,
            &metrics->rtt_proxy_cap, metrics->n_rtt_proxy_samples + 1U);
    if (rc != 0) {
        return rc;
    }

    metrics->rtt_proxy_samples[metrics->n_rtt_proxy_samples++] = rtt_proxy_slots;
    return 0;
}

int metrics_record_alloc_packets(struct sim_metrics *metrics, uint32_t packets)
{
    metrics->total_alloc_packets += packets;
    return 0;
}

int metrics_record_areq_packets(struct sim_metrics *metrics, uint32_t packets)
{
    metrics->total_areq_packets += packets;
    return 0;
}

int metrics_finalize(struct sim_metrics *metrics, uint64_t run_slots,
        uint16_t nodes, uint16_t capacity_per_node)
{
    uint64_t i;
    double fairness_num = 0.0;
    double fairness_den = 0.0;
    uint64_t *sorted;
    uint64_t *sorted_backlog;
    uint64_t *sorted_rtt;

    if (run_slots == 0 || nodes == 0 || capacity_per_node == 0) {
        return -EINVAL;
    }

    sorted = NULL;
    sorted_backlog = NULL;
    sorted_rtt = NULL;
    if (metrics->n_delay_samples > 0) {
        sorted = (uint64_t *)malloc(sizeof(*sorted) * metrics->n_delay_samples);
        if (sorted == NULL) {
            return -ENOMEM;
        }
        memcpy(sorted, metrics->delay_samples,
                sizeof(*sorted) * metrics->n_delay_samples);
        qsort(sorted, metrics->n_delay_samples, sizeof(*sorted), &cmp_u64);

        metrics->p50_delay_slots = percentile_of_sorted(sorted,
                metrics->n_delay_samples, 0.50);
        metrics->p95_delay_slots = percentile_of_sorted(sorted,
                metrics->n_delay_samples, 0.95);
        metrics->p99_delay_slots = percentile_of_sorted(sorted,
                metrics->n_delay_samples, 0.99);
        metrics->max_delay_slots = percentile_of_sorted(sorted,
                metrics->n_delay_samples, 1.00);
        free(sorted);
    } else {
        metrics->p50_delay_slots = 0.0;
        metrics->p95_delay_slots = 0.0;
        metrics->p99_delay_slots = 0.0;
        metrics->max_delay_slots = 0.0;
    }

    if (metrics->n_backlog_samples > 0) {
        sorted_backlog = (uint64_t *)malloc(sizeof(*sorted_backlog) *
                metrics->n_backlog_samples);
        if (sorted_backlog == NULL) {
            return -ENOMEM;
        }
        memcpy(sorted_backlog, metrics->backlog_samples,
                sizeof(*sorted_backlog) * metrics->n_backlog_samples);
        qsort(sorted_backlog, metrics->n_backlog_samples,
                sizeof(*sorted_backlog), &cmp_u64);

        metrics->backlog_p95 = percentile_of_sorted(sorted_backlog,
                metrics->n_backlog_samples, 0.95);
        metrics->backlog_p99 = percentile_of_sorted(sorted_backlog,
                metrics->n_backlog_samples, 0.99);
        free(sorted_backlog);
    } else {
        metrics->backlog_p95 = 0.0;
        metrics->backlog_p99 = 0.0;
    }

    if (metrics->n_rtt_proxy_samples > 0) {
        sorted_rtt = (uint64_t *)malloc(sizeof(*sorted_rtt) *
                metrics->n_rtt_proxy_samples);
        if (sorted_rtt == NULL) {
            return -ENOMEM;
        }
        memcpy(sorted_rtt, metrics->rtt_proxy_samples,
                sizeof(*sorted_rtt) * metrics->n_rtt_proxy_samples);
        qsort(sorted_rtt, metrics->n_rtt_proxy_samples,
                sizeof(*sorted_rtt), &cmp_u64);

        metrics->rtt_proxy_p99 = percentile_of_sorted(sorted_rtt,
                metrics->n_rtt_proxy_samples, 0.99);
        free(sorted_rtt);
    } else {
        metrics->rtt_proxy_p99 = 0.0;
    }

    metrics->admitted_load = (double)metrics->total_served / (double)run_slots;
    metrics->utilization = (double)metrics->total_served /
            ((double)run_slots * nodes * capacity_per_node);

    if (metrics->total_alloc_attempts > 0) {
        metrics->deadline_miss_rate =
                (double)metrics->total_deadline_miss /
                (double)metrics->total_alloc_attempts;
    } else {
        metrics->deadline_miss_rate = 0.0;
    }

    for (i = 0; i < nodes; i++) {
        fairness_num += (double)metrics->per_src_served[i];
        fairness_den += (double)metrics->per_src_served[i] *
                (double)metrics->per_src_served[i];
    }

    if (fairness_den > 0.0) {
        metrics->jain_fairness = (fairness_num * fairness_num) /
                ((double)nodes * fairness_den);
    } else {
        metrics->jain_fairness = 0.0;
    }

    metrics->alloc_pkts_per_slot =
            (double)metrics->total_alloc_packets / (double)run_slots;
    metrics->areq_pkts_per_slot =
            (double)metrics->total_areq_packets / (double)run_slots;

    if (metrics->total_requested > 0) {
        metrics->requeue_rate = (double)metrics->total_requeued /
                (double)metrics->total_requested;
    } else {
        metrics->requeue_rate = 0.0;
    }

    return 0;
}
