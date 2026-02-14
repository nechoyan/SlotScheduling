#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "controller_model.h"
#include "scheduler_iface.h"
#include "sim_config.h"
#include "sim_core.h"

#define MAX_SCALE_NODES 32U

struct stat_acc {
    uint32_t n;
    double mean;
    double m2;
};

struct summary_group {
    char scheduler[32];
    uint16_t channels;
    uint32_t delay_slots;
    double offered_load;

    struct stat_acc util;
    struct stat_acc p99;
    struct stat_acc miss;
};

static void usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [options]\n"
            "  --matrix                     Run experiment matrix\n"
            "  --matrix-scale               Run scalability matrix (4x4 focus)\n"
            "  --nodes-list LIST            Comma-separated nodes for --matrix-scale\n"
            "  --self-test                  Run built-in tests\n"
            "  --scheduler NAME             bmatch4|fp1x1|random\n"
            "  --seed N\n"
            "  --nodes N\n"
            "  --channels N\n"
            "  --bucket-streams N\n"
            "  --capacity N\n"
            "  --offered-load X\n"
            "  --delay N\n"
            "  --jitter N\n"
            "  --warmup N\n"
            "  --run N\n"
            "  --deadline N\n"
            "  --csv PATH\n"
            "  --emit-trace\n"
            "  --trace-path PATH\n"
            "  --trace-window N\n"
            "  --paper-profile\n"
            "  --help\n",
            prog);
}

static const struct scheduler_iface *find_scheduler(const char *name)
{
    if (strcmp(name, "bmatch4") == 0) {
        return scheduler_bmatch4();
    }
    if (strcmp(name, "fp1x1") == 0) {
        return scheduler_fp1x1_adapter();
    }
    if (strcmp(name, "random") == 0) {
        return scheduler_random();
    }
    return NULL;
}

static int parse_u32(const char *s, uint32_t *out)
{
    char *end = NULL;
    unsigned long v = strtoul(s, &end, 10);
    if (s == end || *end != '\0') {
        return -1;
    }
    if (v > 0xFFFFFFFFUL) {
        return -1;
    }
    *out = (uint32_t)v;
    return 0;
}

static int parse_u64(const char *s, uint64_t *out)
{
    char *end = NULL;
    unsigned long long v = strtoull(s, &end, 10);
    if (s == end || *end != '\0') {
        return -1;
    }
    *out = (uint64_t)v;
    return 0;
}

static int parse_double(const char *s, double *out)
{
    char *end = NULL;
    double v = strtod(s, &end);
    if (s == end || *end != '\0') {
        return -1;
    }
    *out = v;
    return 0;
}

static int parse_nodes_list(const char *s, uint16_t *out_nodes,
        uint32_t *out_count)
{
    char *copy;
    char *token;
    char *save = NULL;
    uint32_t count = 0;

    if (s == NULL || out_nodes == NULL || out_count == NULL) {
        return -EINVAL;
    }

    copy = (char *)malloc(strlen(s) + 1U);
    if (copy == NULL) {
        return -ENOMEM;
    }
    strcpy(copy, s);

    token = strtok_r(copy, ",", &save);
    while (token != NULL) {
        uint32_t v = 0;

        if (count >= MAX_SCALE_NODES) {
            free(copy);
            return -EINVAL;
        }
        if (parse_u32(token, &v) != 0 || v == 0 || v > 256) {
            free(copy);
            return -EINVAL;
        }
        out_nodes[count++] = (uint16_t)v;
        token = strtok_r(NULL, ",", &save);
    }

    free(copy);

    if (count == 0) {
        return -EINVAL;
    }

    *out_count = count;
    return 0;
}

static void apply_paper_profile(struct sim_config *cfg)
{
    cfg->paper_profile = true;
    cfg->nodes = 16;
    cfg->batch_size = 16;
    cfg->capacity_per_node = 4;
    cfg->channels = 4;
    cfg->bucket_streams = 1;
    cfg->deadline_slots = 32;
    cfg->controller_jitter_slots = 0;
    cfg->warmup_slots = 2048;
    cfg->run_slots = 4096;
    if (cfg->trace_window_slots == 0) {
        cfg->trace_window_slots = 64;
    }
}

static void stat_add(struct stat_acc *acc, double x)
{
    double delta;

    acc->n++;
    delta = x - acc->mean;
    acc->mean += delta / (double)acc->n;
    acc->m2 += delta * (x - acc->mean);
}

static double stat_ci95(const struct stat_acc *acc)
{
    double var;

    if (acc->n < 2) {
        return 0.0;
    }

    var = acc->m2 / (double)(acc->n - 1U);
    return 1.96 * sqrt(var / (double)acc->n);
}

static void print_result(const struct sim_run_result *r)
{
    printf("scheduler=%s seed=%u channels=%u offered=%.2f delay=%u util=%.4f "
           "p99=%.2f miss=%.6f inv=%d\n",
            r->scheduler, r->seed, r->channels, r->offered_load,
            r->controller_delay_slots, r->utilization, r->p99_delay_slots,
            r->deadline_miss_rate, r->invariants_ok);
}

static int run_single(const struct sim_config *cfg)
{
    const struct scheduler_iface *scheduler;
    struct sim_run_result r;
    int rc;

    scheduler = find_scheduler(cfg->scheduler_name);
    if (scheduler == NULL) {
        fprintf(stderr, "unknown scheduler: %s\n", cfg->scheduler_name);
        return -EINVAL;
    }

    rc = sim_run_once(cfg, scheduler, &r, 1);
    if (rc != 0) {
        fprintf(stderr, "sim_run_once failed: %d\n", rc);
        return rc;
    }

    print_result(&r);

    if (cfg->csv_path != NULL) {
        rc = sim_append_result_csv(cfg->csv_path, &r);
        if (rc != 0) {
            fprintf(stderr, "sim_append_result_csv failed: %d\n", rc);
            return rc;
        }
    }

    return 0;
}

static int derive_summary_path(const char *csv_path, char *out, size_t out_len)
{
    const char *slash;

    slash = strrchr(csv_path, '/');
    if (slash == NULL) {
        return snprintf(out, out_len, "summary.csv") >= (int)out_len ? -1 : 0;
    }

    if (snprintf(out, out_len, "%.*s/summary.csv",
            (int)(slash - csv_path), csv_path) >= (int)out_len) {
        return -1;
    }

    return 0;
}

static int write_summary_csv(const char *path,
        const struct summary_group *groups, uint32_t n_groups)
{
    FILE *f;
    uint32_t i;

    f = fopen(path, "w");
    if (f == NULL) {
        return -errno;
    }

    fprintf(f,
            "scheduler,channels,offered_load,controller_delay_slots,n,"
            "util_mean,util_ci95,p99_mean,p99_ci95,miss_mean,miss_ci95\n");

    for (i = 0; i < n_groups; i++) {
        fprintf(f,
                "%s,%u,%.6f,%u,%u,%.8f,%.8f,%.8f,%.8f,%.10f,%.10f\n",
                groups[i].scheduler,
                groups[i].channels,
                groups[i].offered_load,
                groups[i].delay_slots,
                groups[i].util.n,
                groups[i].util.mean,
                stat_ci95(&groups[i].util),
                groups[i].p99.mean,
                stat_ci95(&groups[i].p99),
                groups[i].miss.mean,
                stat_ci95(&groups[i].miss));
    }

    fclose(f);
    return 0;
}

static int append_group(struct summary_group *groups, uint32_t *n_groups,
        const struct sim_run_result *r)
{
    uint32_t i;

    for (i = 0; i < *n_groups; i++) {
        if (strcmp(groups[i].scheduler, r->scheduler) == 0 &&
                groups[i].channels == r->channels &&
                groups[i].delay_slots == r->controller_delay_slots &&
                fabs(groups[i].offered_load - r->offered_load) < 1e-9) {
            stat_add(&groups[i].util, r->utilization);
            stat_add(&groups[i].p99, r->p99_delay_slots);
            stat_add(&groups[i].miss, r->deadline_miss_rate);
            return 0;
        }
    }

    snprintf(groups[*n_groups].scheduler, sizeof(groups[*n_groups].scheduler),
            "%s", r->scheduler);
    groups[*n_groups].channels = r->channels;
    groups[*n_groups].delay_slots = r->controller_delay_slots;
    groups[*n_groups].offered_load = r->offered_load;
    stat_add(&groups[*n_groups].util, r->utilization);
    stat_add(&groups[*n_groups].p99, r->p99_delay_slots);
    stat_add(&groups[*n_groups].miss, r->deadline_miss_rate);
    (*n_groups)++;

    return 0;
}

static int run_matrix(const struct sim_config *base_cfg)
{
    static const char *sched_names[] = {"bmatch4", "fp1x1", "random"};
    static const uint16_t channels[] = {1, 2, 4};
    static const double offered[] = {0.5, 0.7, 0.85, 0.95};
    static const uint32_t delays[] = {0, 2, 4};

    struct sim_run_result *rows;
    uint32_t row_cap = 1024;
    uint32_t row_count = 0;
    uint32_t si;
    uint32_t ci;
    uint32_t oi;
    uint32_t di;
    uint32_t seed;
    int all_invariants_ok = 1;
    double admit_b4_hi = 0.0;
    double admit_fp_hi = 0.0;
    uint32_t admit_b4_hi_n = 0;
    uint32_t admit_fp_hi_n = 0;
    uint32_t soft_ok = 0;
    uint32_t soft_total = 0;
    int rc;

    rows = (struct sim_run_result *)malloc(sizeof(*rows) * row_cap);
    if (rows == NULL) {
        return -ENOMEM;
    }

    for (si = 0; si < sizeof(sched_names) / sizeof(sched_names[0]); si++) {
        const struct scheduler_iface *scheduler = find_scheduler(sched_names[si]);

        for (ci = 0; ci < sizeof(channels) / sizeof(channels[0]); ci++) {
            for (oi = 0; oi < sizeof(offered) / sizeof(offered[0]); oi++) {
                for (di = 0; di < sizeof(delays) / sizeof(delays[0]); di++) {
                    for (seed = 1; seed <= 10; seed++) {
                        struct sim_config cfg = *base_cfg;

                        if (row_count == row_cap) {
                            struct sim_run_result *new_rows;
                            row_cap *= 2;
                            new_rows = (struct sim_run_result *)realloc(rows,
                                    sizeof(*rows) * row_cap);
                            if (new_rows == NULL) {
                                free(rows);
                                return -ENOMEM;
                            }
                            rows = new_rows;
                        }

                        cfg.scheduler_name = sched_names[si];
                        cfg.channels = channels[ci];
                        cfg.offered_load = offered[oi];
                        cfg.controller_delay_slots = delays[di];
                        cfg.seed = seed;

                        rc = sim_run_once(&cfg, scheduler, &rows[row_count], 1);
                        if (rc != 0) {
                            fprintf(stderr,
                                    "matrix run failed scheduler=%s channels=%u offered=%.2f delay=%u seed=%u rc=%d\n",
                                    sched_names[si], channels[ci], offered[oi],
                                    delays[di], seed, rc);
                            free(rows);
                            return rc;
                        }

                        if (cfg.csv_path != NULL) {
                            rc = sim_append_result_csv(cfg.csv_path, &rows[row_count]);
                            if (rc != 0) {
                                fprintf(stderr, "csv append failed rc=%d\n", rc);
                                free(rows);
                                return rc;
                            }
                        }

                        print_result(&rows[row_count]);

                        if (!rows[row_count].invariants_ok) {
                            all_invariants_ok = 0;
                        }

                        if (rows[row_count].channels == 4 &&
                                rows[row_count].offered_load >= 0.85) {
                            if (strcmp(rows[row_count].scheduler, "bmatch4") == 0) {
                                admit_b4_hi += rows[row_count].admitted_load;
                                admit_b4_hi_n++;
                            } else if (strcmp(rows[row_count].scheduler, "fp1x1") == 0) {
                                admit_fp_hi += rows[row_count].admitted_load;
                                admit_fp_hi_n++;
                            }
                        }

                        if (strcmp(rows[row_count].scheduler, "bmatch4") == 0 &&
                                rows[row_count].offered_load >= 0.85) {
                            soft_total++;
                            if (rows[row_count].p99_delay_slots <= 32.0 &&
                                    rows[row_count].deadline_miss_rate <= 1e-3) {
                                soft_ok++;
                            }
                        }

                        row_count++;
                    }
                }
            }
        }
    }

    {
        char summary_path[512];
        struct summary_group *groups;
        uint32_t n_groups = 0;
        uint32_t i;

        groups = (struct summary_group *)calloc(row_count, sizeof(*groups));
        if (groups == NULL) {
            free(rows);
            return -ENOMEM;
        }

        for (i = 0; i < row_count; i++) {
            append_group(groups, &n_groups, &rows[i]);
        }

        if (derive_summary_path(base_cfg->csv_path, summary_path,
                sizeof(summary_path)) != 0) {
            fprintf(stderr, "failed to derive summary path\n");
            free(groups);
            free(rows);
            return -1;
        }

        rc = write_summary_csv(summary_path, groups, n_groups);
        if (rc != 0) {
            fprintf(stderr, "failed to write summary csv rc=%d\n", rc);
            free(groups);
            free(rows);
            return rc;
        }

        free(groups);
    }

    printf("\nAcceptance checks:\n");
    printf("  Invariants: %s\n", all_invariants_ok ? "PASS" : "FAIL");

    if (admit_b4_hi_n > 0 && admit_fp_hi_n > 0) {
        double b4 = admit_b4_hi / (double)admit_b4_hi_n;
        double fp = admit_fp_hi / (double)admit_fp_hi_n;
        printf("  4x4 > 1x1 on high-load channels=4: %s (bmatch4=%.4f fp1x1=%.4f admitted)\n",
                (b4 > fp) ? "PASS" : "FAIL", b4, fp);
    }

    if (soft_total > 0) {
        double ratio = (double)soft_ok / (double)soft_total;
        printf("  Soft-RT target: %s (%.2f%% pass)\n",
                (ratio >= 0.80) ? "PASS" : "FAIL",
                ratio * 100.0);
    }

    free(rows);
    return all_invariants_ok ? 0 : -1;
}

static int run_matrix_scale(const struct sim_config *base_cfg,
        const uint16_t *nodes, uint32_t n_nodes)
{
    static const char *sched_names[] = {"bmatch4", "fp1x1"};
    static const double offered[] = {0.7, 0.85, 0.95};
    static const uint32_t delays[] = {0, 2, 4};

    double b4_sum[MAX_SCALE_NODES][3][3] = {{{0}}};
    double fp_sum[MAX_SCALE_NODES][3][3] = {{{0}}};
    uint32_t b4_n[MAX_SCALE_NODES][3][3] = {{{0}}};
    uint32_t fp_n[MAX_SCALE_NODES][3][3] = {{{0}}};

    uint32_t si;
    uint32_t ni;
    uint32_t oi;
    uint32_t di;
    uint32_t seed;
    uint32_t row_count = 0;
    uint32_t random_rows = 0;
    uint32_t expected_rows;
    uint32_t soft_ok = 0;
    uint32_t soft_total = 0;
    int all_invariants_ok = 1;
    int monotonic_ok = 1;
    int high_gain_ok = 1;

    if (base_cfg == NULL || nodes == NULL || n_nodes == 0 || n_nodes > MAX_SCALE_NODES) {
        return -EINVAL;
    }

    expected_rows = 2U * n_nodes * 3U * 3U * 10U;

    for (si = 0; si < sizeof(sched_names) / sizeof(sched_names[0]); si++) {
        const struct scheduler_iface *scheduler = find_scheduler(sched_names[si]);
        if (scheduler == NULL) {
            return -EINVAL;
        }

        for (ni = 0; ni < n_nodes; ni++) {
            for (oi = 0; oi < sizeof(offered) / sizeof(offered[0]); oi++) {
                for (di = 0; di < sizeof(delays) / sizeof(delays[0]); di++) {
                    for (seed = 1; seed <= 10; seed++) {
                        struct sim_config cfg = *base_cfg;
                        struct sim_run_result r;
                        int rc;

                        cfg.scheduler_name = sched_names[si];
                        cfg.nodes = nodes[ni];
                        cfg.channels = 4;
                        cfg.capacity_per_node = 4;
                        cfg.bucket_streams = 1;
                        cfg.deadline_slots = 32;
                        cfg.offered_load = offered[oi];
                        cfg.controller_delay_slots = delays[di];
                        cfg.seed = seed;

                        rc = sim_run_once(&cfg, scheduler, &r, 1);
                        if (rc != 0) {
                            fprintf(stderr,
                                    "matrix-scale failed scheduler=%s nodes=%u offered=%.2f delay=%u seed=%u rc=%d\n",
                                    sched_names[si], cfg.nodes, cfg.offered_load,
                                    cfg.controller_delay_slots, seed, rc);
                            return rc;
                        }

                        if (cfg.csv_path != NULL) {
                            rc = sim_append_result_csv(cfg.csv_path, &r);
                            if (rc != 0) {
                                fprintf(stderr, "matrix-scale csv append failed rc=%d\n", rc);
                                return rc;
                            }
                        }

                        print_result(&r);
                        row_count++;

                        if (!r.invariants_ok) {
                            all_invariants_ok = 0;
                        }

                        if (strcmp(r.scheduler, "bmatch4") == 0) {
                            b4_sum[ni][oi][di] += r.admitted_load;
                            b4_n[ni][oi][di]++;
                            if (offered[oi] >= 0.85) {
                                soft_total++;
                                if (r.p99_delay_slots <= 32.0 &&
                                        r.deadline_miss_rate <= 1e-3) {
                                    soft_ok++;
                                }
                            }
                        } else if (strcmp(r.scheduler, "fp1x1") == 0) {
                            fp_sum[ni][oi][di] += r.admitted_load;
                            fp_n[ni][oi][di]++;
                        }
                    }
                }
            }
        }
    }

    /* Optional random sanity slice at nodes=64, load=0.85, delay=2. */
    {
        const struct scheduler_iface *scheduler = find_scheduler("random");
        if (scheduler != NULL) {
            for (seed = 1; seed <= 10; seed++) {
                struct sim_config cfg = *base_cfg;
                struct sim_run_result r;
                int rc;

                cfg.scheduler_name = "random";
                cfg.nodes = 64;
                cfg.channels = 4;
                cfg.capacity_per_node = 4;
                cfg.bucket_streams = 1;
                cfg.deadline_slots = 32;
                cfg.offered_load = 0.85;
                cfg.controller_delay_slots = 2;
                cfg.seed = seed;

                rc = sim_run_once(&cfg, scheduler, &r, 1);
                if (rc != 0) {
                    fprintf(stderr, "matrix-scale random sanity failed seed=%u rc=%d\n",
                            seed, rc);
                    return rc;
                }
                if (cfg.csv_path != NULL) {
                    rc = sim_append_result_csv(cfg.csv_path, &r);
                    if (rc != 0) {
                        fprintf(stderr, "matrix-scale random csv append failed rc=%d\n", rc);
                        return rc;
                    }
                }
                print_result(&r);
                random_rows++;
                row_count++;
                if (!r.invariants_ok) {
                    all_invariants_ok = 0;
                }
            }
        }
    }

    for (oi = 0; oi < sizeof(offered) / sizeof(offered[0]); oi++) {
        for (di = 0; di < sizeof(delays) / sizeof(delays[0]); di++) {
            double prev = -1.0;
            for (ni = 0; ni < n_nodes; ni++) {
                if (b4_n[ni][oi][di] == 0) {
                    continue;
                }
                {
                    double cur = b4_sum[ni][oi][di] / (double)b4_n[ni][oi][di];
                    if (prev >= 0.0 && cur + 1e-9 < prev) {
                        monotonic_ok = 0;
                    }
                    prev = cur;
                }
            }
        }
    }

    for (ni = 0; ni < n_nodes; ni++) {
        for (oi = 1; oi < sizeof(offered) / sizeof(offered[0]); oi++) {
            for (di = 0; di < sizeof(delays) / sizeof(delays[0]); di++) {
                if (b4_n[ni][oi][di] == 0 || fp_n[ni][oi][di] == 0) {
                    continue;
                }
                {
                    double b4 = b4_sum[ni][oi][di] / (double)b4_n[ni][oi][di];
                    double fp = fp_sum[ni][oi][di] / (double)fp_n[ni][oi][di];
                    if (!(b4 > fp)) {
                        high_gain_ok = 0;
                    }
                }
            }
        }
    }

    printf("\nScale acceptance checks:\n");
    printf("  Scale matrix integrity: %s (expected=%u actual_base=%u random_slice=%u)\n",
            (row_count >= expected_rows && row_count == expected_rows + random_rows) ?
            "PASS" : "FAIL",
            expected_rows, row_count - random_rows, random_rows);
    printf("  Invariants: %s\n", all_invariants_ok ? "PASS" : "FAIL");
    printf("  Monotonic capacity sanity (bmatch4): %s\n", monotonic_ok ? "PASS" : "FAIL");
    printf("  High-load gain bmatch4>fp1x1 at every node point: %s\n",
            high_gain_ok ? "PASS" : "FAIL");
    if (soft_total > 0) {
        double ratio = (double)soft_ok / (double)soft_total;
        printf("  Soft-RT target (bmatch4 high-load): %s (%.2f%% pass)\n",
                (ratio >= 0.80) ? "PASS" : "FAIL", ratio * 100.0);
    }

    return (all_invariants_ok && monotonic_ok && high_gain_ok) ? 0 : -1;
}

static int test_packetization_constraints(void)
{
    struct controller_model *cm = NULL;
    struct sim_admission allocs[96];
    struct sim_admission served[128];
    struct sim_admission missed[128];
    uint32_t i;
    uint32_t packet_count = 0;
    uint32_t served_count = 0;
    uint32_t missed_count = 0;
    int rc;

    rc = controller_model_init(&cm, 16, 16, 256, 0, 0, 123);
    if (rc != 0) {
        return rc;
    }

    for (i = 0; i < 96; i++) {
        allocs[i].src = 0;
        allocs[i].dst = (uint16_t)((i % 15U) + 1U);
        allocs[i].request_slot = 0;
        allocs[i].admit_slot = i;
    }

    rc = controller_model_ingest_batch(cm, 0, allocs, 96, &packet_count);
    if (rc != 0) {
        controller_model_destroy(cm);
        return rc;
    }

    if (packet_count < 2) {
        controller_model_destroy(cm);
        return -1;
    }

    rc = controller_model_deliver_slot(cm, 0, served, 128, &served_count,
            missed, 128, &missed_count);
    controller_model_destroy(cm);
    if (rc != 0) {
        return rc;
    }

    return 0;
}

static int run_self_tests(void)
{
    struct sim_config cfg;
    struct sim_run_result a;
    struct sim_run_result b;
    struct sim_run_result c;
    struct sim_run_result d;
    int rc;

    sim_config_set_defaults(&cfg);
    cfg.warmup_slots = 64;
    cfg.run_slots = 256;
    cfg.offered_load = 0.9;
    cfg.channels = 4;
    cfg.controller_delay_slots = 2;
    cfg.scheduler_name = "bmatch4";

    rc = sim_run_once(&cfg, scheduler_bmatch4(), &a, 1);
    if (rc != 0 || !a.invariants_ok) {
        fprintf(stderr, "self-test failed: base invariant check\n");
        return -1;
    }
    if (fabs(a.rtt_proxy_p99 - (2.0 * (cfg.controller_delay_slots +
            a.p99_delay_slots))) > 1e-9) {
        fprintf(stderr, "self-test failed: rtt proxy formula\n");
        return -1;
    }
    if (a.control_budget_util < 0.0 || a.requeue_rate < 0.0) {
        fprintf(stderr, "self-test failed: derived metric bounds\n");
        return -1;
    }

    rc = sim_run_once(&cfg, scheduler_bmatch4(), &b, 1);
    if (rc != 0) {
        fprintf(stderr, "self-test failed: deterministic run error\n");
        return -1;
    }

    if (fabs(a.utilization - b.utilization) > 1e-12 ||
            fabs(a.p99_delay_slots - b.p99_delay_slots) > 1e-12 ||
            fabs(a.requeue_rate - b.requeue_rate) > 1e-12 ||
            fabs(a.backlog_p99 - b.backlog_p99) > 1e-12 ||
            fabs(a.rtt_proxy_p99 - b.rtt_proxy_p99) > 1e-12 ||
            a.total_served != b.total_served ||
            a.convergence_slots != b.convergence_slots) {
        fprintf(stderr, "self-test failed: determinism\n");
        return -1;
    }

    cfg.capacity_per_node = 1;
    rc = sim_run_once(&cfg, scheduler_bmatch4(), &c, 1);
    if (rc != 0) {
        fprintf(stderr, "self-test failed: cap1 bmatch4\n");
        return -1;
    }

    rc = sim_run_once(&cfg, scheduler_fp1x1_adapter(), &d, 1);
    if (rc != 0) {
        fprintf(stderr, "self-test failed: fp1x1\n");
        return -1;
    }

    if (c.total_served != d.total_served ||
            fabs(c.utilization - d.utilization) > 1e-12) {
        fprintf(stderr, "self-test failed: cap1 regression mismatch\n");
        return -1;
    }

    cfg.capacity_per_node = 4;
    cfg.scheduler_name = "random";
    cfg.offered_load = 0.95;
    rc = sim_run_once(&cfg, scheduler_random(), &a, 1);
    if (rc != 0 || !a.invariants_ok) {
        fprintf(stderr, "self-test failed: random stress stability\n");
        return -1;
    }

    rc = test_packetization_constraints();
    if (rc != 0) {
        fprintf(stderr, "self-test failed: packetization constraints\n");
        return -1;
    }

    printf("self-test: PASS\n");
    return 0;
}

int main(int argc, char **argv)
{
    struct sim_config cfg;
    uint16_t scale_nodes[MAX_SCALE_NODES];
    uint32_t n_scale_nodes = 4;
    int nodes_list_set = 0;
    int i;

    sim_config_set_defaults(&cfg);
    scale_nodes[0] = 16;
    scale_nodes[1] = 32;
    scale_nodes[2] = 64;
    scale_nodes[3] = 128;

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--help") == 0) {
            usage(argv[0]);
            return 0;
        }
        if (strcmp(argv[i], "--matrix") == 0) {
            cfg.matrix_mode = true;
            continue;
        }
        if (strcmp(argv[i], "--matrix-scale") == 0) {
            cfg.matrix_scale_mode = true;
            continue;
        }
        if (strcmp(argv[i], "--self-test") == 0) {
            cfg.self_test = true;
            continue;
        }
        if (strcmp(argv[i], "--scheduler") == 0 && i + 1 < argc) {
            cfg.scheduler_name = argv[++i];
            continue;
        }
        if (strcmp(argv[i], "--csv") == 0 && i + 1 < argc) {
            cfg.csv_path = argv[++i];
            continue;
        }
        if (strcmp(argv[i], "--emit-trace") == 0) {
            cfg.emit_trace = true;
            continue;
        }
        if (strcmp(argv[i], "--trace-path") == 0 && i + 1 < argc) {
            cfg.trace_path = argv[++i];
            continue;
        }
        if (strcmp(argv[i], "--trace-window") == 0 && i + 1 < argc) {
            if (parse_u64(argv[++i], &cfg.trace_window_slots) != 0 ||
                    cfg.trace_window_slots == 0) {
                usage(argv[0]);
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--paper-profile") == 0) {
            apply_paper_profile(&cfg);
            continue;
        }
        if (strcmp(argv[i], "--nodes-list") == 0 && i + 1 < argc) {
            int rc = parse_nodes_list(argv[++i], scale_nodes, &n_scale_nodes);
            if (rc != 0) {
                usage(argv[0]);
                return 1;
            }
            nodes_list_set = 1;
            continue;
        }
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &cfg.seed) != 0) {
                usage(argv[0]);
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--nodes") == 0 && i + 1 < argc) {
            uint32_t v;
            if (parse_u32(argv[++i], &v) != 0 || v == 0 || v > 256) {
                usage(argv[0]);
                return 1;
            }
            cfg.nodes = (uint16_t)v;
            continue;
        }
        if (strcmp(argv[i], "--channels") == 0 && i + 1 < argc) {
            uint32_t v;
            if (parse_u32(argv[++i], &v) != 0 || v == 0 || v > 4) {
                usage(argv[0]);
                return 1;
            }
            cfg.channels = (uint16_t)v;
            continue;
        }
        if (strcmp(argv[i], "--bucket-streams") == 0 && i + 1 < argc) {
            uint32_t v;
            if (parse_u32(argv[++i], &v) != 0 || v == 0) {
                usage(argv[0]);
                return 1;
            }
            cfg.bucket_streams = (uint16_t)v;
            continue;
        }
        if (strcmp(argv[i], "--capacity") == 0 && i + 1 < argc) {
            uint32_t v;
            if (parse_u32(argv[++i], &v) != 0 || v == 0) {
                usage(argv[0]);
                return 1;
            }
            cfg.capacity_per_node = (uint16_t)v;
            continue;
        }
        if (strcmp(argv[i], "--offered-load") == 0 && i + 1 < argc) {
            if (parse_double(argv[++i], &cfg.offered_load) != 0 ||
                    cfg.offered_load < 0.0 || cfg.offered_load > 1.0) {
                usage(argv[0]);
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--delay") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &cfg.controller_delay_slots) != 0) {
                usage(argv[0]);
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--jitter") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &cfg.controller_jitter_slots) != 0) {
                usage(argv[0]);
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--warmup") == 0 && i + 1 < argc) {
            if (parse_u64(argv[++i], &cfg.warmup_slots) != 0) {
                usage(argv[0]);
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--run") == 0 && i + 1 < argc) {
            if (parse_u64(argv[++i], &cfg.run_slots) != 0) {
                usage(argv[0]);
                return 1;
            }
            continue;
        }
        if (strcmp(argv[i], "--deadline") == 0 && i + 1 < argc) {
            if (parse_u32(argv[++i], &cfg.deadline_slots) != 0) {
                usage(argv[0]);
                return 1;
            }
            continue;
        }

        usage(argv[0]);
        return 1;
    }

    if (cfg.self_test) {
        return run_self_tests() == 0 ? 0 : 1;
    }

    if (cfg.matrix_mode) {
        return run_matrix(&cfg) == 0 ? 0 : 1;
    }
    if (cfg.matrix_scale_mode) {
        if (!nodes_list_set) {
            n_scale_nodes = 4;
            scale_nodes[0] = 16;
            scale_nodes[1] = 32;
            scale_nodes[2] = 64;
            scale_nodes[3] = 128;
        }
        return run_matrix_scale(&cfg, scale_nodes, n_scale_nodes) == 0 ? 0 : 1;
    }

    return run_single(&cfg) == 0 ? 0 : 1;
}
