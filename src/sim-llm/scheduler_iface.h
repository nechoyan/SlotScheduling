#ifndef SIM_LLM_SCHEDULER_IFACE_H_
#define SIM_LLM_SCHEDULER_IFACE_H_

#include <stdint.h>

struct sim_config;

struct sim_admission {
    uint16_t src;
    uint16_t dst;
    uint64_t request_slot;
    uint64_t admit_slot;
};

struct scheduler_iface {
    const char *name;

    int (*init)(void **state, const struct sim_config *cfg);
    void (*destroy)(void *state);

    int (*enqueue_demand)(void *state, uint16_t src, uint16_t dst,
            uint32_t amount, uint64_t request_slot);

    int (*allocate_batch)(void *state, uint64_t first_slot,
            uint16_t batch_size, struct sim_admission *out_allocs,
            uint32_t out_allocs_cap, uint32_t *out_allocs_count);

    void (*drain_spent)(void *state);

    uint64_t (*pending_backlog)(void *state);

    uint16_t (*capacity_per_node)(void *state);
};

const struct scheduler_iface *scheduler_bmatch4(void);
const struct scheduler_iface *scheduler_fp1x1_adapter(void);
const struct scheduler_iface *scheduler_random(void);

#endif /* SIM_LLM_SCHEDULER_IFACE_H_ */
