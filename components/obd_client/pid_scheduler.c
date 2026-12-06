#include "pid_scheduler.h"

uint8_t pid_scheduler_select(const parameter_descriptor_t *catalog, size_t count,
                             const bool supported[256],
                             const int64_t next_due_us[256],
                             const uint32_t interval_ms[256],
                             const bool prioritized[256], int64_t now_us)
{
    if (catalog == NULL || supported == NULL || next_due_us == NULL ||
        interval_ms == NULL || prioritized == NULL) return 0xFFU;

    const parameter_descriptor_t *selected = NULL;
    bool selected_prioritized = false;
    double selected_lateness = 0.0;
    for (size_t i = 0; i < count; ++i) {
        const parameter_descriptor_t *candidate = &catalog[i];
        const uint8_t pid = candidate->pid;
        if (!supported[pid] || (next_due_us[pid] != 0 &&
                                now_us < next_due_us[pid])) continue;
        const bool candidate_prioritized = prioritized[pid];
        const uint32_t interval = interval_ms[pid] != 0U
            ? interval_ms[pid] : 1U;
        const double candidate_lateness = next_due_us[pid] == 0 ||
                                         now_us <= next_due_us[pid]
            ? 0.0
            : (double)(now_us - next_due_us[pid]) /
              ((double)interval * 1000.0);
        if (selected == NULL ||
            (candidate_prioritized && !selected_prioritized) ||
            (candidate_prioritized == selected_prioritized &&
             (candidate_lateness > selected_lateness ||
              (candidate_lateness == selected_lateness &&
               candidate->priority < selected->priority)))) {
            selected = candidate;
            selected_prioritized = candidate_prioritized;
            selected_lateness = candidate_lateness;
        }
    }
    return selected != NULL ? selected->pid : 0xFFU;
}
