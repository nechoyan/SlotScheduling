#ifndef SIM_LLM_METRICS_H_
#define SIM_LLM_METRICS_H_

#include <stddef.h>
#include <stdint.h>

struct sim_metrics {
    uint16_t nodes;

    uint64_t total_requested;
    uint64_t total_alloc_attempts;
    uint64_t total_served;
    uint64_t total_deadline_miss;
    uint64_t total_requeued;

    uint64_t total_alloc_packets;
    uint64_t total_areq_packets;

    uint64_t *per_src_served;

    uint64_t *delay_samples;
    size_t n_delay_samples;
    size_t delay_cap;

    uint64_t *backlog_samples;
    size_t n_backlog_samples;
    size_t backlog_cap;

    uint64_t *rtt_proxy_samples;
    size_t n_rtt_proxy_samples;
    size_t rtt_proxy_cap;

    double p50_delay_slots;
    double p95_delay_slots;
    double p99_delay_slots;
    double max_delay_slots;
    double backlog_p95;
    double backlog_p99;
    double rtt_proxy_p99;

    double admitted_load;
    double utilization;
    double deadline_miss_rate;
    double jain_fairness;
    double alloc_pkts_per_slot;
    double areq_pkts_per_slot;
    double requeue_rate;
};

int metrics_init(struct sim_metrics *metrics, uint16_t nodes);
void metrics_destroy(struct sim_metrics *metrics);

int metrics_record_request(struct sim_metrics *metrics, uint32_t amount);
int metrics_record_alloc_attempt(struct sim_metrics *metrics, uint32_t amount);
int metrics_record_served(struct sim_metrics *metrics, uint16_t src,
        uint64_t delay_slots);
int metrics_record_deadline_miss(struct sim_metrics *metrics, uint32_t amount);
int metrics_record_requeue(struct sim_metrics *metrics, uint32_t amount);
int metrics_record_backlog(struct sim_metrics *metrics, uint64_t backlog);
int metrics_record_rtt_proxy(struct sim_metrics *metrics, uint64_t rtt_proxy_slots);

int metrics_record_alloc_packets(struct sim_metrics *metrics, uint32_t packets);
int metrics_record_areq_packets(struct sim_metrics *metrics, uint32_t packets);

int metrics_finalize(struct sim_metrics *metrics, uint64_t run_slots,
        uint16_t nodes, uint16_t capacity_per_node);

#endif /* SIM_LLM_METRICS_H_ */
