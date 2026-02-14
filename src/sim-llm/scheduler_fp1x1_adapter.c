#include "scheduler_iface.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>

#include "sim_config.h"
#include "../graph-algo/sched_bmatch4.h"

struct plugin_state {
    struct sched_bmatch4_state *inner;
};

static int fp1x1_init(void **state, const struct sim_config *cfg)
{
    struct plugin_state *plugin;
    int rc;

    if (state == NULL || cfg == NULL) {
        return -EINVAL;
    }

    plugin = (struct plugin_state *)calloc(1, sizeof(*plugin));
    if (plugin == NULL) {
        return -ENOMEM;
    }

    rc = sched_bmatch4_init(&plugin->inner, cfg->nodes, 1);
    if (rc != 0) {
        free(plugin);
        return rc;
    }

    *state = plugin;
    return 0;
}

static void fp1x1_destroy(void *state)
{
    struct plugin_state *plugin = (struct plugin_state *)state;

    if (plugin == NULL) {
        return;
    }

    sched_bmatch4_destroy(plugin->inner);
    free(plugin);
}

static int fp1x1_enqueue(void *state, uint16_t src, uint16_t dst,
        uint32_t amount, uint64_t request_slot)
{
    struct plugin_state *plugin = (struct plugin_state *)state;

    return sched_bmatch4_enqueue(plugin->inner, src, dst, amount, request_slot);
}

static int fp1x1_allocate_batch(void *state, uint64_t first_slot,
        uint16_t batch_size, struct sim_admission *out_allocs,
        uint32_t out_allocs_cap, uint32_t *out_allocs_count)
{
    struct plugin_state *plugin = (struct plugin_state *)state;

    return sched_bmatch4_allocate_batch(plugin->inner, first_slot, batch_size,
            (struct sched_bmatch4_allocation *)out_allocs,
            out_allocs_cap, out_allocs_count);
}

static void fp1x1_drain_spent(void *state)
{
    (void)state;
}

static uint64_t fp1x1_pending_backlog(void *state)
{
    struct plugin_state *plugin = (struct plugin_state *)state;
    return sched_bmatch4_pending(plugin->inner);
}

static uint16_t fp1x1_capacity_per_node(void *state)
{
    (void)state;
    return 1;
}

const struct scheduler_iface *scheduler_fp1x1_adapter(void)
{
    static const struct scheduler_iface iface = {
        .name = "fp1x1",
        .init = &fp1x1_init,
        .destroy = &fp1x1_destroy,
        .enqueue_demand = &fp1x1_enqueue,
        .allocate_batch = &fp1x1_allocate_batch,
        .drain_spent = &fp1x1_drain_spent,
        .pending_backlog = &fp1x1_pending_backlog,
        .capacity_per_node = &fp1x1_capacity_per_node,
    };

    return &iface;
}
