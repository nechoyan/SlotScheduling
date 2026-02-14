#include "scheduler_iface.h"

#include <errno.h>
#include <stdint.h>
#include <stdlib.h>

#include "sim_config.h"
#include "../graph-algo/sched_bmatch4.h"

struct plugin_state {
    struct sched_bmatch4_state *inner;
    uint16_t capacity;
};

static int bmatch4_init(void **state, const struct sim_config *cfg)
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

    rc = sched_bmatch4_init(&plugin->inner, cfg->nodes, cfg->capacity_per_node);
    if (rc != 0) {
        free(plugin);
        return rc;
    }

    plugin->capacity = cfg->capacity_per_node;
    *state = plugin;
    return 0;
}

static void bmatch4_destroy(void *state)
{
    struct plugin_state *plugin = (struct plugin_state *)state;

    if (plugin == NULL) {
        return;
    }

    sched_bmatch4_destroy(plugin->inner);
    free(plugin);
}

static int bmatch4_enqueue(void *state, uint16_t src, uint16_t dst,
        uint32_t amount, uint64_t request_slot)
{
    struct plugin_state *plugin = (struct plugin_state *)state;

    return sched_bmatch4_enqueue(plugin->inner, src, dst, amount, request_slot);
}

static int bmatch4_allocate_batch(void *state, uint64_t first_slot,
        uint16_t batch_size, struct sim_admission *out_allocs,
        uint32_t out_allocs_cap, uint32_t *out_allocs_count)
{
    struct plugin_state *plugin = (struct plugin_state *)state;

    return sched_bmatch4_allocate_batch(plugin->inner, first_slot, batch_size,
            (struct sched_bmatch4_allocation *)out_allocs,
            out_allocs_cap, out_allocs_count);
}

static void bmatch4_drain_spent(void *state)
{
    (void)state;
}

static uint64_t bmatch4_pending_backlog(void *state)
{
    struct plugin_state *plugin = (struct plugin_state *)state;
    return sched_bmatch4_pending(plugin->inner);
}

static uint16_t bmatch4_capacity_per_node(void *state)
{
    struct plugin_state *plugin = (struct plugin_state *)state;
    return plugin->capacity;
}

const struct scheduler_iface *scheduler_bmatch4(void)
{
    static const struct scheduler_iface iface = {
        .name = "bmatch4",
        .init = &bmatch4_init,
        .destroy = &bmatch4_destroy,
        .enqueue_demand = &bmatch4_enqueue,
        .allocate_batch = &bmatch4_allocate_batch,
        .drain_spent = &bmatch4_drain_spent,
        .pending_backlog = &bmatch4_pending_backlog,
        .capacity_per_node = &bmatch4_capacity_per_node,
    };

    return &iface;
}
