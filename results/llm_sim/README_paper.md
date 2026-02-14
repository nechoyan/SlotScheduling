# Paper-Analog Result Categories

- `fig1_controller_scaling.png`: admitted load and control-budget utilization vs offered load (split by channels and controller delay).
- `fig2_delay_queue_proxy.png`: scheduling-delay CDF, backlog proxy CDF/time-series, and RTT-proxy CDF.
- `fig3_convergence_share.png`: per-source throughput convergence and fairness dispersion (stddev/CoV) over windows.
- `fig4_requeue_pressure.png`: requeue-rate vs load and backlog growth episode trajectories.
- `fig5_soft_rt_heatmap.png`: soft-RT pass-rate heatmaps for `p99_delay_slots <= 32` and `deadline_miss_rate <= 1e-3`.
- `fig6_bmatch4_gain_heatmap.png`: admitted-load gain heatmap `bmatch4/fp1x1`.

## Metric Definitions

- `control_budget_util = batch_compute_us_mean / (batch_size * timeslot_ns / 1000)`.
- `requeue_rate = total_requeued / total_requested`.
- `backlog_p95`, `backlog_p99`: percentiles of per-slot backlog proxy (`scheduler_pending + controller_pending`).
- `rtt_proxy_slots = 2 * (controller_delay_slots + scheduling_delay_slots)` and `rtt_proxy_p99` is its p99.
- `convergence_slots`: first slot where share CoV remains below threshold for `K` windows in sequence.

## Results Interpretation (Full Default `paper` Run)

Run context:
- Date: 2026-02-14
- Command: `SIM_RESET_RESULTS=1 scripts/run_llm_sim.sh paper`
- Matrix size: 1080 runs (`3 schedulers x 3 channels x 4 loads x 3 delays x 10 seeds`)

### 1) Controller/Scheduler Throughput Scaling (`fig1_controller_scaling.png`)
- `bmatch4` tracks offered load closely at `channels=4, delay=2`: admitted `{32.0, 44.8, 54.4, 60.8}` for offered `{0.50, 0.70, 0.85, 0.95}`.
- `fp1x1` saturates under the same slice: admitted `{15.95, 14.88, 14.85, 14.91}`.
- `bmatch4/fp1x1` admitted gain at `channels=4` ranges from `2.007x` to `4.077x` (mean `3.19x`).

### 2) Queue/RTT Proxy Behavior (`fig2_delay_queue_proxy.png`)
- High-load (`channels=4`, offered `>=0.85`) mean p99 delay:
- `bmatch4`: `17.0` slots
- `fp1x1`: `4524.92` slots
- `random`: `17.0` slots
- High-load mean backlog p99 proxy:
- `bmatch4`: `983.77`
- `fp1x1`: `260911.74`
- `random`: `983.77`
- High-load mean RTT proxy p99:
- `bmatch4`: `38.0` slots
- `fp1x1`: `9053.83` slots
- `random`: `38.0` slots

### 3) Convergence to Fair Share (`fig3_convergence_share.png`)
- Representative trace (`load=0.95, channels=4, delay=2, seed=1`) shows fast fairness convergence for both schedulers under this ring workload.
- Convergence window index (`CoV<0.05` for 3 consecutive windows): `2` for both `bmatch4` and `fp1x1`.
- Dispersion remains lower for `bmatch4` in the trace (`share_cov` mean `0.0035`) than `fp1x1` (`0.0196`).

### 4) Reliability/Retransmission Pressure (`fig4_requeue_pressure.png`)
- `requeue_rate` is `0.0` across this run for all schedulers.
- Interpretation: with current controller-delay model and no packet-loss model, late-allocation requeue pressure is not activated.
- Backlog-growth episodes from representative traces still separate schedulers:
- `bmatch4`: `25` growth episodes
- `fp1x1`: `63` growth episodes

### 5) Soft Real-Time Attainment (`fig5_soft_rt_heatmap.png`)
- Criterion: `p99_delay_slots <= 32` and `deadline_miss_rate <= 1e-3`.
- Pass rate over all matrix points:
- `bmatch4`: `360/360` (`100%`)
- `fp1x1`: `126/360` (`35%`)
- `random`: `360/360` (`100%`)
- Pass rate at high-load `channels=4`:
- `bmatch4`: `60/60` (`100%`)
- `fp1x1`: `0/60` (`0%`)
- `random`: `60/60` (`100%`)

### 6) 4x4 Gain Heatmap (`fig6_bmatch4_gain_heatmap.png`)
- Gain is near unity at `channels=1` (min=max=mean `1.0`), which is expected because demand/capacity does not require 4x4 fan-out.
- Gains become material at `channels=2` (mean `1.629x`) and dominant at `channels=4` (mean `3.19x`).

## Practical Notes

- `control_budget_util` is frequently `>1` in this prototype; this indicates scheduling compute exceeds one ideal batch-time budget on this host/config.
- This evaluation is controller+sim scope only; queue/retransmission/RTT are proxy metrics, not packet-level measurements from kernel/NIC data paths.
