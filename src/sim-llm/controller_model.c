#include "controller_model.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define CTRL_MAX_ALLOC_TDESC 64U
#define CTRL_MAX_DST_PER_PKT 15U

struct ctrl_alloc_entry {
    struct sim_admission admission;
    uint64_t arrival_slot;
};

struct slot_bucket {
    struct ctrl_alloc_entry *entries;
    uint32_t len;
    uint32_t cap;
};

struct controller_model {
    uint16_t nodes;
    uint16_t batch_size;
    uint64_t max_slots;

    uint32_t delay_slots;
    uint32_t jitter_slots;
    uint32_t rng_state;

    struct slot_bucket *buckets;
    uint64_t pending_allocs;
};

static uint32_t lcg_next(uint32_t *state)
{
    *state = (*state * 1664525U) + 1013904223U;
    return *state;
}

static uint32_t bounded_jitter(struct controller_model *model)
{
    if (model->jitter_slots == 0) {
        return 0;
    }
    return lcg_next(&model->rng_state) % (model->jitter_slots + 1U);
}

static int bucket_reserve(struct slot_bucket *bucket, uint32_t need)
{
    struct ctrl_alloc_entry *new_entries;
    uint32_t new_cap;

    if (need <= bucket->cap) {
        return 0;
    }

    new_cap = (bucket->cap == 0) ? 8 : bucket->cap;
    while (new_cap < need) {
        if (new_cap > (UINT32_MAX / 2U)) {
            return -ENOMEM;
        }
        new_cap *= 2;
    }

    new_entries = (struct ctrl_alloc_entry *)realloc(bucket->entries,
            sizeof(*new_entries) * new_cap);
    if (new_entries == NULL) {
        return -ENOMEM;
    }

    bucket->entries = new_entries;
    bucket->cap = new_cap;
    return 0;
}

static int bucket_push(struct slot_bucket *bucket,
        const struct ctrl_alloc_entry *entry)
{
    int rc;

    rc = bucket_reserve(bucket, bucket->len + 1U);
    if (rc != 0) {
        return rc;
    }

    bucket->entries[bucket->len++] = *entry;
    return 0;
}

static int cmp_admission_src_slot_dst(const void *a, const void *b)
{
    const struct sim_admission *aa = (const struct sim_admission *)a;
    const struct sim_admission *bb = (const struct sim_admission *)b;

    if (aa->src != bb->src) {
        return (aa->src < bb->src) ? -1 : 1;
    }
    if (aa->admit_slot != bb->admit_slot) {
        return (aa->admit_slot < bb->admit_slot) ? -1 : 1;
    }
    if (aa->dst != bb->dst) {
        return (aa->dst < bb->dst) ? -1 : 1;
    }
    return 0;
}

int controller_model_init(struct controller_model **out_model,
        uint16_t nodes, uint16_t batch_size, uint64_t max_slots,
        uint32_t delay_slots, uint32_t jitter_slots, uint32_t seed)
{
    struct controller_model *model;

    if (out_model == NULL || nodes == 0 || batch_size == 0 || max_slots == 0) {
        return -EINVAL;
    }

    model = (struct controller_model *)calloc(1, sizeof(*model));
    if (model == NULL) {
        return -ENOMEM;
    }

    model->buckets = (struct slot_bucket *)calloc((size_t)max_slots,
            sizeof(*model->buckets));
    if (model->buckets == NULL) {
        free(model);
        return -ENOMEM;
    }

    model->nodes = nodes;
    model->batch_size = batch_size;
    model->max_slots = max_slots;
    model->delay_slots = delay_slots;
    model->jitter_slots = jitter_slots;
    model->rng_state = seed;
    model->pending_allocs = 0;

    *out_model = model;
    return 0;
}

void controller_model_destroy(struct controller_model *model)
{
    uint64_t i;

    if (model == NULL) {
        return;
    }

    for (i = 0; i < model->max_slots; i++) {
        free(model->buckets[i].entries);
    }

    free(model->buckets);
    free(model);
}

int controller_model_ingest_batch(struct controller_model *model,
        uint64_t send_slot, const struct sim_admission *allocs,
        uint32_t n_allocs, uint32_t *out_packet_count)
{
    struct sim_admission *sorted;
    uint32_t i;
    uint32_t packet_count = 0;

    if (model == NULL || allocs == NULL || out_packet_count == NULL) {
        return -EINVAL;
    }

    if (n_allocs == 0) {
        *out_packet_count = 0;
        return 0;
    }

    sorted = (struct sim_admission *)malloc(sizeof(*sorted) * n_allocs);
    if (sorted == NULL) {
        return -ENOMEM;
    }

    memcpy(sorted, allocs, sizeof(*sorted) * n_allocs);
    qsort(sorted, n_allocs, sizeof(*sorted), &cmp_admission_src_slot_dst);

    i = 0;
    while (i < n_allocs) {
        uint16_t src = sorted[i].src;
        uint32_t j = i;

        while (j < n_allocs && sorted[j].src == src) {
            uint32_t pkt_desc = 0;
            uint8_t dst_seen[256];
            uint32_t pkt_begin = j;
            uint32_t dst_count = 0;
            uint32_t k;
            uint64_t arrival_slot;

            memset(dst_seen, 0, sizeof(dst_seen));

            while (j < n_allocs && sorted[j].src == src) {
                uint16_t dst = sorted[j].dst;
                uint32_t new_dst = dst_seen[dst] ? 0U : 1U;

                if (pkt_desc >= CTRL_MAX_ALLOC_TDESC) {
                    break;
                }
                if (new_dst && dst_count >= CTRL_MAX_DST_PER_PKT) {
                    break;
                }

                dst_seen[dst] = 1;
                dst_count += new_dst;
                pkt_desc++;
                j++;
            }

            arrival_slot = send_slot + model->delay_slots + bounded_jitter(model);
            packet_count++;

            for (k = pkt_begin; k < j; k++) {
                struct ctrl_alloc_entry entry;
                uint64_t slot_idx = sorted[k].admit_slot;
                int rc;

                if (slot_idx >= model->max_slots) {
                    continue;
                }

                entry.admission = sorted[k];
                entry.arrival_slot = arrival_slot;

                rc = bucket_push(&model->buckets[slot_idx], &entry);
                if (rc != 0) {
                    free(sorted);
                    return rc;
                }
                model->pending_allocs++;
            }
        }

        i = j;
    }

    free(sorted);
    *out_packet_count = packet_count;
    return 0;
}

int controller_model_deliver_slot(struct controller_model *model,
        uint64_t slot, struct sim_admission *served_out,
        uint32_t served_cap, uint32_t *served_count,
        struct sim_admission *missed_out, uint32_t missed_cap,
        uint32_t *missed_count)
{
    struct slot_bucket *bucket;
    uint32_t i;
    uint32_t n_served = 0;
    uint32_t n_missed = 0;

    if (model == NULL || served_out == NULL || served_count == NULL ||
            missed_out == NULL || missed_count == NULL) {
        return -EINVAL;
    }

    if (slot >= model->max_slots) {
        *served_count = 0;
        *missed_count = 0;
        return 0;
    }

    bucket = &model->buckets[slot];

    for (i = 0; i < bucket->len; i++) {
        const struct ctrl_alloc_entry *entry = &bucket->entries[i];

        if (entry->arrival_slot <= slot) {
            if (n_served >= served_cap) {
                return -ENOBUFS;
            }
            served_out[n_served++] = entry->admission;
        } else {
            if (n_missed >= missed_cap) {
                return -ENOBUFS;
            }
            missed_out[n_missed++] = entry->admission;
        }

        model->pending_allocs--;
    }

    bucket->len = 0;

    *served_count = n_served;
    *missed_count = n_missed;
    return 0;
}

uint64_t controller_model_pending(const struct controller_model *model)
{
    if (model == NULL) {
        return 0;
    }
    return model->pending_allocs;
}
