#ifndef SIM_LLM_WORKLOAD_RING_H_
#define SIM_LLM_WORKLOAD_RING_H_

#include <stdint.h>

struct ring_demand {
    uint16_t src;
    uint16_t dst;
    uint32_t amount;
};

struct workload_ring_state;

int workload_ring_init(struct workload_ring_state **out_state,
        uint16_t nodes, uint16_t channels, uint16_t bucket_streams,
        double offered_load, uint32_t seed);

void workload_ring_destroy(struct workload_ring_state *state);

int workload_ring_generate(struct workload_ring_state *state, uint64_t slot,
        struct ring_demand *out_demands, uint32_t out_cap,
        uint32_t *out_count);

#endif /* SIM_LLM_WORKLOAD_RING_H_ */
