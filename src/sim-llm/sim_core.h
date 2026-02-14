#ifndef SIM_LLM_SIM_CORE_H_
#define SIM_LLM_SIM_CORE_H_

#include <stdint.h>

#include "scheduler_iface.h"
#include "sim_config.h"

struct sim_run_result {
    char scheduler[32];

    uint32_t seed;
    uint16_t nodes;
    uint16_t channels;
    uint16_t bucket_streams;

    double offered_load;

    uint32_t controller_delay_slots;
    uint32_t controller_jitter_slots;

    uint32_t deadline_slots;

    double admitted_load;
    double utilization;

    double p50_delay_slots;
    double p95_delay_slots;
    double p99_delay_slots;
    double max_delay_slots;

    double deadline_miss_rate;
    double jain_fairness;

    double alloc_pkts_per_slot;
    double areq_pkts_per_slot;
    double offered_load_total;
    double admitted_load_per_node;
    double batch_compute_us_mean;
    double batch_compute_us_p99;
    double ops_per_batch_mean;
    double control_budget_util;
    double requeue_rate;
    double backlog_p95;
    double backlog_p99;
    double rtt_proxy_p99;
    int64_t convergence_slots;

    uint64_t total_requested;
    uint64_t total_served;
    uint64_t pending_backlog_end;

    int invariants_ok;
};

int sim_run_once(const struct sim_config *cfg,
        const struct scheduler_iface *scheduler,
        struct sim_run_result *result,
        int check_invariants);

int sim_append_result_csv(const char *path,
        const struct sim_run_result *result);

#endif /* SIM_LLM_SIM_CORE_H_ */
