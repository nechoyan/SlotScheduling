#ifndef SIM_LLM_TRACE_H_
#define SIM_LLM_TRACE_H_

#include <stdint.h>

struct sim_trace;

int sim_trace_init(struct sim_trace **out_trace, const char *path,
        uint16_t nodes, uint64_t window_slots);

void sim_trace_destroy(struct sim_trace *trace);

int sim_trace_record_slot(struct sim_trace *trace, uint64_t slot,
        uint64_t requested, uint64_t served, uint64_t requeued,
        uint64_t backlog, const uint32_t *served_by_src, uint16_t n_src);

int sim_trace_finalize(struct sim_trace *trace);

#endif /* SIM_LLM_TRACE_H_ */
