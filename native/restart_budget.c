#include "restart_budget.h"

bool space_restart_take(SpaceRestartBudget *budget, uint64_t now_ms,
    unsigned max_attempts, uint64_t spacing_ms)
{
    if (budget->attempts >= max_attempts || now_ms < budget->next_attempt_ms)
        return false;

    ++budget->attempts;
    budget->next_attempt_ms = now_ms + spacing_ms;
    return true;
}
