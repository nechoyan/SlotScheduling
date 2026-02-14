#ifndef SCHED_BMATCH4_H_
#define SCHED_BMATCH4_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct sched_bmatch4_state;

struct sched_bmatch4_allocation {
    uint16_t src;
    uint16_t dst;
    uint64_t request_slot;
    uint64_t admit_slot;
};

int sched_bmatch4_init(struct sched_bmatch4_state **out_state,
        uint16_t nodes, uint16_t capacity_per_node);

void sched_bmatch4_destroy(struct sched_bmatch4_state *state);

int sched_bmatch4_enqueue(struct sched_bmatch4_state *state,
        uint16_t src, uint16_t dst, uint32_t amount, uint64_t request_slot);

uint64_t sched_bmatch4_pending(const struct sched_bmatch4_state *state);

int sched_bmatch4_allocate_batch(struct sched_bmatch4_state *state,
        uint64_t first_slot, uint16_t batch_size,
        struct sched_bmatch4_allocation *out_allocs,
        uint32_t out_allocs_cap, uint32_t *out_allocs_count);

int sched_bmatch4_validate_batch(const struct sched_bmatch4_allocation *allocs,
        uint32_t n_allocs, uint16_t nodes, uint16_t capacity_per_node);

#ifdef __cplusplus
}
#endif

#endif /* SCHED_BMATCH4_H_ */
