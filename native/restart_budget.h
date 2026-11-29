#ifndef SPACE_RESTART_BUDGET_H
#define SPACE_RESTART_BUDGET_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    unsigned attempts;
    uint64_t next_attempt_ms;
} SpaceRestartBudget;

bool space_restart_take(SpaceRestartBudget *budget, uint64_t now_ms,
    unsigned max_attempts, uint64_t spacing_ms);

#endif
