#include "sched_bmatch4.h"

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct demand_chunk {
    uint64_t request_slot;
    uint32_t amount;
};

struct flow_state {
    struct demand_chunk *chunks;
    uint32_t head;
    uint32_t len;
    uint32_t cap;
    uint64_t backlog;
};

struct sched_bmatch4_state {
    uint16_t nodes;
    uint16_t capacity_per_node;
    struct flow_state *flows;
    uint64_t total_backlog;
};

static inline uint32_t flow_index(const struct sched_bmatch4_state *state,
        uint16_t src, uint16_t dst)
{
    return ((uint32_t)src * state->nodes) + dst;
}

static inline struct flow_state *get_flow(struct sched_bmatch4_state *state,
        uint16_t src, uint16_t dst)
{
    return &state->flows[flow_index(state, src, dst)];
}

static void flow_compact(struct flow_state *flow)
{
    uint32_t i;

    if (flow->head == 0) {
        return;
    }
    if (flow->len == 0) {
        flow->head = 0;
        return;
    }

    for (i = 0; i < flow->len; i++) {
        flow->chunks[i] = flow->chunks[flow->head + i];
    }
    flow->head = 0;
}

static int flow_reserve(struct flow_state *flow, uint32_t need)
{
    struct demand_chunk *new_chunks;
    uint32_t new_cap;

    if (need <= flow->cap) {
        return 0;
    }

    new_cap = (flow->cap == 0) ? 4 : flow->cap;
    while (new_cap < need) {
        if (new_cap > (UINT32_MAX / 2)) {
            return -ENOMEM;
        }
        new_cap *= 2;
    }

    new_chunks = (struct demand_chunk *)realloc(flow->chunks,
            sizeof(struct demand_chunk) * new_cap);
    if (new_chunks == NULL) {
        return -ENOMEM;
    }

    flow->chunks = new_chunks;
    flow->cap = new_cap;
    return 0;
}

static int flow_push(struct flow_state *flow, uint32_t amount, uint64_t request_slot)
{
    uint32_t need;
    uint32_t tail;

    if (amount == 0) {
        return 0;
    }

    if (flow->len != 0) {
        tail = flow->head + flow->len - 1;
        if (flow->chunks[tail].request_slot == request_slot) {
            flow->chunks[tail].amount += amount;
            flow->backlog += amount;
            return 0;
        }
    }

    if (flow->head + flow->len == flow->cap && flow->head != 0) {
        flow_compact(flow);
    }

    need = flow->head + flow->len + 1;
    if (flow_reserve(flow, need) != 0) {
        return -ENOMEM;
    }

    flow->chunks[flow->head + flow->len].request_slot = request_slot;
    flow->chunks[flow->head + flow->len].amount = amount;
    flow->len++;
    flow->backlog += amount;

    return 0;
}

static inline uint64_t flow_peek_request_slot(const struct flow_state *flow)
{
    return flow->chunks[flow->head].request_slot;
}

static inline void flow_pop_one(struct flow_state *flow)
{
    flow->chunks[flow->head].amount--;
    flow->backlog--;

    if (flow->chunks[flow->head].amount == 0) {
        flow->head++;
        flow->len--;

        if (flow->len == 0) {
            flow->head = 0;
        }
    }
}

int sched_bmatch4_init(struct sched_bmatch4_state **out_state,
        uint16_t nodes, uint16_t capacity_per_node)
{
    struct sched_bmatch4_state *state;

    if (out_state == NULL || nodes == 0 || capacity_per_node == 0) {
        return -EINVAL;
    }

    state = (struct sched_bmatch4_state *)calloc(1, sizeof(*state));
    if (state == NULL) {
        return -ENOMEM;
    }

    state->flows = (struct flow_state *)calloc((size_t)nodes * nodes,
            sizeof(*state->flows));
    if (state->flows == NULL) {
        free(state);
        return -ENOMEM;
    }

    state->nodes = nodes;
    state->capacity_per_node = capacity_per_node;
    state->total_backlog = 0;

    *out_state = state;
    return 0;
}

void sched_bmatch4_destroy(struct sched_bmatch4_state *state)
{
    uint32_t i;
    uint32_t n_flows;

    if (state == NULL) {
        return;
    }

    n_flows = (uint32_t)state->nodes * state->nodes;
    for (i = 0; i < n_flows; i++) {
        free(state->flows[i].chunks);
    }

    free(state->flows);
    free(state);
}

int sched_bmatch4_enqueue(struct sched_bmatch4_state *state,
        uint16_t src, uint16_t dst, uint32_t amount, uint64_t request_slot)
{
    struct flow_state *flow;
    int rc;

    if (state == NULL) {
        return -EINVAL;
    }
    if (src >= state->nodes || dst >= state->nodes || src == dst) {
        return -EINVAL;
    }

    flow = get_flow(state, src, dst);
    rc = flow_push(flow, amount, request_slot);
    if (rc == 0) {
        state->total_backlog += amount;
    }

    return rc;
}

uint64_t sched_bmatch4_pending(const struct sched_bmatch4_state *state)
{
    if (state == NULL) {
        return 0;
    }
    return state->total_backlog;
}

int sched_bmatch4_allocate_batch(struct sched_bmatch4_state *state,
        uint64_t first_slot, uint16_t batch_size,
        struct sched_bmatch4_allocation *out_allocs,
        uint32_t out_allocs_cap, uint32_t *out_allocs_count)
{
    uint16_t *src_rem;
    uint16_t *dst_rem;
    uint8_t *pair_used;
    uint32_t out_count = 0;
    uint16_t slot;

    if (state == NULL || out_allocs == NULL || out_allocs_count == NULL ||
            batch_size == 0) {
        return -EINVAL;
    }

    src_rem = (uint16_t *)malloc(sizeof(*src_rem) * (size_t)batch_size * state->nodes);
    dst_rem = (uint16_t *)malloc(sizeof(*dst_rem) * (size_t)batch_size * state->nodes);
    pair_used = (uint8_t *)calloc((size_t)batch_size * state->nodes * state->nodes,
            sizeof(*pair_used));

    if (src_rem == NULL || dst_rem == NULL || pair_used == NULL) {
        free(src_rem);
        free(dst_rem);
        free(pair_used);
        return -ENOMEM;
    }

    for (slot = 0; slot < batch_size; slot++) {
        uint16_t node;
        for (node = 0; node < state->nodes; node++) {
            src_rem[(size_t)slot * state->nodes + node] = state->capacity_per_node;
            dst_rem[(size_t)slot * state->nodes + node] = state->capacity_per_node;
        }
    }

    for (slot = 0; slot < batch_size; slot++) {
        while (1) {
            uint16_t best_src = state->nodes;
            uint16_t best_dst = state->nodes;
            uint64_t best_request_slot = UINT64_MAX;
            uint16_t src;
            uint16_t dst;

            for (src = 0; src < state->nodes; src++) {
                if (src_rem[(size_t)slot * state->nodes + src] == 0) {
                    continue;
                }

                for (dst = 0; dst < state->nodes; dst++) {
                    struct flow_state *flow;
                    uint64_t req_slot;
                    size_t pair_idx;

                    if (src == dst) {
                        continue;
                    }
                    if (dst_rem[(size_t)slot * state->nodes + dst] == 0) {
                        continue;
                    }

                    pair_idx = (size_t)slot * state->nodes * state->nodes +
                            (size_t)src * state->nodes + dst;
                    if (pair_used[pair_idx]) {
                        continue;
                    }

                    flow = get_flow(state, src, dst);
                    if (flow->backlog == 0 || flow->len == 0) {
                        continue;
                    }

                    req_slot = flow_peek_request_slot(flow);
                    if (req_slot < best_request_slot ||
                            (req_slot == best_request_slot &&
                             (src < best_src ||
                              (src == best_src && dst < best_dst)))) {
                        best_request_slot = req_slot;
                        best_src = src;
                        best_dst = dst;
                    }
                }
            }

            if (best_src >= state->nodes) {
                break;
            }

            if (out_count >= out_allocs_cap) {
                free(src_rem);
                free(dst_rem);
                free(pair_used);
                return -ENOBUFS;
            }

            out_allocs[out_count].src = best_src;
            out_allocs[out_count].dst = best_dst;
            out_allocs[out_count].request_slot = best_request_slot;
            out_allocs[out_count].admit_slot = first_slot + slot;
            out_count++;

            src_rem[(size_t)slot * state->nodes + best_src]--;
            dst_rem[(size_t)slot * state->nodes + best_dst]--;
            pair_used[(size_t)slot * state->nodes * state->nodes +
                    (size_t)best_src * state->nodes + best_dst] = 1;

            flow_pop_one(get_flow(state, best_src, best_dst));
            state->total_backlog--;
        }
    }

    free(src_rem);
    free(dst_rem);
    free(pair_used);

    *out_allocs_count = out_count;
    return 0;
}

int sched_bmatch4_validate_batch(const struct sched_bmatch4_allocation *allocs,
        uint32_t n_allocs, uint16_t nodes, uint16_t capacity_per_node)
{
    uint64_t *slots;
    uint32_t n_slots = 0;
    uint32_t i;
    uint16_t *src_cnt;
    uint16_t *dst_cnt;
    uint8_t *pair_seen;

    if (allocs == NULL || nodes == 0 || capacity_per_node == 0) {
        return -EINVAL;
    }

    if (n_allocs == 0) {
        return 0;
    }

    slots = (uint64_t *)malloc(sizeof(*slots) * n_allocs);
    src_cnt = (uint16_t *)calloc((size_t)n_allocs * nodes, sizeof(*src_cnt));
    dst_cnt = (uint16_t *)calloc((size_t)n_allocs * nodes, sizeof(*dst_cnt));
    pair_seen = (uint8_t *)calloc((size_t)n_allocs * nodes * nodes, sizeof(*pair_seen));

    if (slots == NULL || src_cnt == NULL || dst_cnt == NULL || pair_seen == NULL) {
        free(slots);
        free(src_cnt);
        free(dst_cnt);
        free(pair_seen);
        return -ENOMEM;
    }

    for (i = 0; i < n_allocs; i++) {
        uint32_t slot_idx = n_slots;
        uint32_t j;
        size_t pair_idx;

        if (allocs[i].src >= nodes || allocs[i].dst >= nodes ||
                allocs[i].src == allocs[i].dst) {
            free(slots);
            free(src_cnt);
            free(dst_cnt);
            free(pair_seen);
            return -1;
        }

        for (j = 0; j < n_slots; j++) {
            if (slots[j] == allocs[i].admit_slot) {
                slot_idx = j;
                break;
            }
        }

        if (slot_idx == n_slots) {
            slots[n_slots++] = allocs[i].admit_slot;
        }

        src_cnt[(size_t)slot_idx * nodes + allocs[i].src]++;
        dst_cnt[(size_t)slot_idx * nodes + allocs[i].dst]++;

        if (src_cnt[(size_t)slot_idx * nodes + allocs[i].src] > capacity_per_node ||
                dst_cnt[(size_t)slot_idx * nodes + allocs[i].dst] > capacity_per_node) {
            free(slots);
            free(src_cnt);
            free(dst_cnt);
            free(pair_seen);
            return -1;
        }

        pair_idx = (size_t)slot_idx * nodes * nodes +
                (size_t)allocs[i].src * nodes + allocs[i].dst;
        if (pair_seen[pair_idx]) {
            free(slots);
            free(src_cnt);
            free(dst_cnt);
            free(pair_seen);
            return -1;
        }
        pair_seen[pair_idx] = 1;
    }

    free(slots);
    free(src_cnt);
    free(dst_cnt);
    free(pair_seen);
    return 0;
}
