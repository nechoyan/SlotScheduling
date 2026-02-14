#include "workload_ring.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

struct workload_ring_state {
    uint16_t nodes;
    uint16_t channels;
    uint16_t bucket_streams;
    double offered_load;

    uint32_t rng;
    double *tokens;
    uint16_t *strides;
};

static uint32_t lcg_next(uint32_t *state)
{
    *state = (*state * 1664525U) + 1013904223U;
    return *state;
}

static double lcg_uniform_01(uint32_t *state)
{
    return (double)(lcg_next(state) & 0xFFFFFFU) / (double)0x1000000U;
}

static uint16_t gcd_u16(uint16_t a, uint16_t b)
{
    while (b != 0) {
        uint16_t t = a % b;
        a = b;
        b = t;
    }
    return a;
}

int workload_ring_init(struct workload_ring_state **out_state,
        uint16_t nodes, uint16_t channels, uint16_t bucket_streams,
        double offered_load, uint32_t seed)
{
    struct workload_ring_state *state;
    uint32_t i;
    uint32_t n_streams;

    if (out_state == NULL || nodes < 2 || channels == 0 || channels > 4 ||
            bucket_streams == 0 || offered_load < 0.0 || offered_load > 1.0) {
        return -EINVAL;
    }

    state = (struct workload_ring_state *)calloc(1, sizeof(*state));
    if (state == NULL) {
        return -ENOMEM;
    }

    n_streams = (uint32_t)nodes * channels * bucket_streams;

    state->tokens = (double *)calloc(n_streams, sizeof(*state->tokens));
    state->strides = (uint16_t *)calloc(channels, sizeof(*state->strides));

    if (state->tokens == NULL || state->strides == NULL) {
        free(state->tokens);
        free(state->strides);
        free(state);
        return -ENOMEM;
    }

    state->nodes = nodes;
    state->channels = channels;
    state->bucket_streams = bucket_streams;
    state->offered_load = offered_load;
    state->rng = seed;

    for (i = 0; i < channels; i++) {
        uint16_t stride = (uint16_t)(1 + (2 * i));

        if (stride >= nodes) {
            stride = (uint16_t)(1 + (i % (nodes - 1)));
        }
        if (gcd_u16(stride, nodes) != 1) {
            uint16_t candidate;
            for (candidate = 1; candidate < nodes; candidate++) {
                if (gcd_u16(candidate, nodes) == 1) {
                    stride = candidate;
                    break;
                }
            }
        }

        state->strides[i] = stride;
    }

    for (i = 0; i < n_streams; i++) {
        state->tokens[i] = lcg_uniform_01(&state->rng);
    }

    *out_state = state;
    return 0;
}

void workload_ring_destroy(struct workload_ring_state *state)
{
    if (state == NULL) {
        return;
    }

    free(state->tokens);
    free(state->strides);
    free(state);
}

int workload_ring_generate(struct workload_ring_state *state, uint64_t slot,
        struct ring_demand *out_demands, uint32_t out_cap,
        uint32_t *out_count)
{
    uint32_t count = 0;
    uint16_t src;
    uint16_t ch;
    uint16_t stream;

    (void)slot;

    if (state == NULL || out_demands == NULL || out_count == NULL) {
        return -EINVAL;
    }

    for (src = 0; src < state->nodes; src++) {
        for (ch = 0; ch < state->channels; ch++) {
            for (stream = 0; stream < state->bucket_streams; stream++) {
                uint32_t token_idx =
                        ((uint32_t)src * state->channels * state->bucket_streams) +
                        ((uint32_t)ch * state->bucket_streams) + stream;

                state->tokens[token_idx] += state->offered_load;

                while (state->tokens[token_idx] >= 1.0) {
                    uint16_t dst;

                    if (count >= out_cap) {
                        *out_count = count;
                        return -ENOBUFS;
                    }

                    dst = (uint16_t)((src + state->strides[ch] + stream) % state->nodes);
                    if (dst == src) {
                        dst = (uint16_t)((dst + 1U) % state->nodes);
                    }

                    out_demands[count].src = src;
                    out_demands[count].dst = dst;
                    out_demands[count].amount = 1;
                    count++;

                    state->tokens[token_idx] -= 1.0;
                }
            }
        }
    }

    *out_count = count;
    return 0;
}
