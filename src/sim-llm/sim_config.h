#ifndef SIM_LLM_SIM_CONFIG_H_
#define SIM_LLM_SIM_CONFIG_H_

#include <stdbool.h>
#include <stdint.h>

#define SIM_TIMESLOT_MUL 419U
#define SIM_TIMESLOT_SHIFT 19U

struct sim_config {
    uint16_t nodes;
    uint16_t batch_size;
    uint16_t capacity_per_node;

    uint16_t channels;
    uint16_t bucket_streams;
    double offered_load;

    uint64_t warmup_slots;
    uint64_t run_slots;

    uint32_t seed;
    uint32_t deadline_slots;

    uint32_t controller_delay_slots;
    uint32_t controller_jitter_slots;

    uint64_t timeslot_ns;

    const char *scheduler_name;
    const char *csv_path;
    const char *trace_path;

    uint64_t trace_window_slots;

    bool matrix_mode;
    bool matrix_scale_mode;
    bool emit_trace;
    bool paper_profile;
    bool self_test;
};

static inline uint64_t sim_default_timeslot_ns(void)
{
    return (((uint64_t)1U << SIM_TIMESLOT_SHIFT) + (SIM_TIMESLOT_MUL / 2U)) /
            SIM_TIMESLOT_MUL;
}

static inline void sim_config_set_defaults(struct sim_config *cfg)
{
    cfg->nodes = 16;
    cfg->batch_size = 16;
    cfg->capacity_per_node = 4;

    cfg->channels = 4;
    cfg->bucket_streams = 1;
    cfg->offered_load = 0.85;

    cfg->warmup_slots = 2048;
    cfg->run_slots = 4096;

    cfg->seed = 1;
    cfg->deadline_slots = 32;

    cfg->controller_delay_slots = 2;
    cfg->controller_jitter_slots = 0;

    cfg->timeslot_ns = sim_default_timeslot_ns();

    cfg->scheduler_name = "bmatch4";
    cfg->csv_path = "results/llm_sim/results.csv";
    cfg->trace_path = "results/llm_sim/traces/default_trace.csv";
    cfg->trace_window_slots = 64;

    cfg->matrix_mode = false;
    cfg->matrix_scale_mode = false;
    cfg->emit_trace = false;
    cfg->paper_profile = false;
    cfg->self_test = false;
}

#endif /* SIM_LLM_SIM_CONFIG_H_ */
