#include "scheduler_iface.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "sim_config.h"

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

struct random_state {
    uint16_t nodes;
    uint16_t capacity;
    uint32_t rng;
    struct flow_state *flows;
    uint64_t total_backlog;
};

static uint32_t lcg_next(uint32_t *state)
{
    *state = (*state * 1664525U) + 1013904223U;
    return *state;
}

static inline uint32_t flow_index(const struct random_state *state,
        uint16_t src, uint16_t dst)
{
    return ((uint32_t)src * state->nodes) + dst;
}

static inline struct flow_state *get_flow(struct random_state *state,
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
        if (new_cap > (UINT32_MAX / 2U)) {
            return -ENOMEM;
        }
        new_cap *= 2U;
    }

    new_chunks = (struct demand_chunk *)realloc(flow->chunks,
            sizeof(*new_chunks) * new_cap);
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
        tail = flow->head + flow->len - 1U;
        if (flow->chunks[tail].request_slot == request_slot) {
            flow->chunks[tail].amount += amount;
            flow->backlog += amount;
            return 0;
        }
    }

    if (flow->head + flow->len == flow->cap && flow->head != 0) {
        flow_compact(flow);
    }

    need = flow->head + flow->len + 1U;
    if (flow_reserve(flow, need) != 0) {
        return -ENOMEM;
    }

    flow->chunks[flow->head + flow->len].request_slot = request_slot;
    flow->chunks[flow->head + flow->len].amount = amount;
    flow->len++;
    flow->backlog += amount;
    return 0;
}

static inline uint64_t flow_peek_slot(const struct flow_state *flow)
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

static int random_init(void **state, const struct sim_config *cfg)
{
    struct random_state *st;

    if (state == NULL || cfg == NULL) {
        return -EINVAL;
    }

    st = (struct random_state *)calloc(1, sizeof(*st));
    if (st == NULL) {
        return -ENOMEM;
    }

    st->nodes = cfg->nodes;
    st->capacity = cfg->capacity_per_node;
    st->rng = cfg->seed ^ 0x9e3779b9U;
    st->flows = (struct flow_state *)calloc((size_t)cfg->nodes * cfg->nodes,
            sizeof(*st->flows));

    if (st->flows == NULL) {
        free(st);
        return -ENOMEM;
    }

    *state = st;
    return 0;
}

static void random_destroy(void *state)
{
    struct random_state *st = (struct random_state *)state;
    uint32_t i;
    uint32_t n_flows;

    if (st == NULL) {
        return;
    }

    n_flows = (uint32_t)st->nodes * st->nodes;
    for (i = 0; i < n_flows; i++) {
        free(st->flows[i].chunks);
    }

    free(st->flows);
    free(st);
}

static int random_enqueue(void *state, uint16_t src, uint16_t dst,
        uint32_t amount, uint64_t request_slot)
{
    struct random_state *st = (struct random_state *)state;
    struct flow_state *flow;
    int rc;

    if (src >= st->nodes || dst >= st->nodes || src == dst) {
        return -EINVAL;
    }

    flow = get_flow(st, src, dst);
    rc = flow_push(flow, amount, request_slot);
    if (rc == 0) {
        st->total_backlog += amount;
    }

    return rc;
}

static int random_allocate_batch(void *state, uint64_t first_slot,
        uint16_t batch_size, struct sim_admission *out_allocs,
        uint32_t out_allocs_cap, uint32_t *out_allocs_count)
{
    struct random_state *st = (struct random_state *)state;
    uint16_t *src_rem;
    uint16_t *dst_rem;
    uint8_t *pair_used;
    uint32_t *eligible;
    uint32_t out_count = 0;
    uint16_t slot;

    if (out_allocs_count == NULL || out_allocs == NULL || batch_size == 0) {
        return -EINVAL;
    }

    src_rem = (uint16_t *)malloc(sizeof(*src_rem) * (size_t)batch_size * st->nodes);
    dst_rem = (uint16_t *)malloc(sizeof(*dst_rem) * (size_t)batch_size * st->nodes);
    pair_used = (uint8_t *)calloc((size_t)batch_size * st->nodes * st->nodes,
            sizeof(*pair_used));
    eligible = (uint32_t *)malloc(sizeof(*eligible) * (size_t)st->nodes * st->nodes);

    if (src_rem == NULL || dst_rem == NULL || pair_used == NULL || eligible == NULL) {
        free(src_rem);
        free(dst_rem);
        free(pair_used);
        free(eligible);
        return -ENOMEM;
    }

    for (slot = 0; slot < batch_size; slot++) {
        uint16_t node;
        for (node = 0; node < st->nodes; node++) {
            src_rem[(size_t)slot * st->nodes + node] = st->capacity;
            dst_rem[(size_t)slot * st->nodes + node] = st->capacity;
        }

        while (1) {
            uint32_t n_eligible = 0;
            uint16_t src;
            uint16_t dst;
            uint32_t selected;
            struct flow_state *flow;

            for (src = 0; src < st->nodes; src++) {
                if (src_rem[(size_t)slot * st->nodes + src] == 0) {
                    continue;
                }
                for (dst = 0; dst < st->nodes; dst++) {
                    size_t pair_idx;

                    if (src == dst) {
                        continue;
                    }
                    if (dst_rem[(size_t)slot * st->nodes + dst] == 0) {
                        continue;
                    }

                    pair_idx = (size_t)slot * st->nodes * st->nodes +
                            (size_t)src * st->nodes + dst;
                    if (pair_used[pair_idx]) {
                        continue;
                    }

                    flow = get_flow(st, src, dst);
                    if (flow->backlog == 0 || flow->len == 0) {
                        continue;
                    }

                    eligible[n_eligible++] = flow_index(st, src, dst);
                }
            }

            if (n_eligible == 0) {
                break;
            }
            if (out_count >= out_allocs_cap) {
                free(src_rem);
                free(dst_rem);
                free(pair_used);
                free(eligible);
                return -ENOBUFS;
            }

            selected = eligible[lcg_next(&st->rng) % n_eligible];
            src = (uint16_t)(selected / st->nodes);
            dst = (uint16_t)(selected % st->nodes);
            flow = get_flow(st, src, dst);

            out_allocs[out_count].src = src;
            out_allocs[out_count].dst = dst;
            out_allocs[out_count].request_slot = flow_peek_slot(flow);
            out_allocs[out_count].admit_slot = first_slot + slot;
            out_count++;

            src_rem[(size_t)slot * st->nodes + src]--;
            dst_rem[(size_t)slot * st->nodes + dst]--;
            pair_used[(size_t)slot * st->nodes * st->nodes +
                    (size_t)src * st->nodes + dst] = 1;

            flow_pop_one(flow);
            st->total_backlog--;
        }
    }

    free(src_rem);
    free(dst_rem);
    free(pair_used);
    free(eligible);

    *out_allocs_count = out_count;
    return 0;
}

static void random_drain_spent(void *state)
{
    (void)state;
}

static uint64_t random_pending(void *state)
{
    struct random_state *st = (struct random_state *)state;
    return st->total_backlog;
}

static uint16_t random_capacity(void *state)
{
    struct random_state *st = (struct random_state *)state;
    return st->capacity;
}

const struct scheduler_iface *scheduler_random(void)
{
    static const struct scheduler_iface iface = {
        .name = "random",
        .init = &random_init,
        .destroy = &random_destroy,
        .enqueue_demand = &random_enqueue,
        .allocate_batch = &random_allocate_batch,
        .drain_spent = &random_drain_spent,
        .pending_backlog = &random_pending,
        .capacity_per_node = &random_capacity,
    };

    return &iface;
}
