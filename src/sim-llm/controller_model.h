#ifndef SIM_LLM_CONTROLLER_MODEL_H_
#define SIM_LLM_CONTROLLER_MODEL_H_

#include <stdint.h>

#include "scheduler_iface.h"

struct controller_model;

int controller_model_init(struct controller_model **out_model,
        uint16_t nodes, uint16_t batch_size, uint64_t max_slots,
        uint32_t delay_slots, uint32_t jitter_slots, uint32_t seed);

void controller_model_destroy(struct controller_model *model);

int controller_model_ingest_batch(struct controller_model *model,
        uint64_t send_slot, const struct sim_admission *allocs,
        uint32_t n_allocs, uint32_t *out_packet_count);

int controller_model_deliver_slot(struct controller_model *model,
        uint64_t slot, struct sim_admission *served_out,
        uint32_t served_cap, uint32_t *served_count,
        struct sim_admission *missed_out, uint32_t missed_cap,
        uint32_t *missed_count);

uint64_t controller_model_pending(const struct controller_model *model);

#endif /* SIM_LLM_CONTROLLER_MODEL_H_ */
