#ifndef SPACE_MANAGER_TASK_H
#define SPACE_MANAGER_TASK_H

#include "manager_platform.h"

bool space_task_configured(const wchar_t *worker, const SpaceSid *account);
bool space_task_configure(const wchar_t *worker, const SpaceSid *account);
bool space_task_start(const wchar_t *worker, DWORD session, const SpaceSid *account);
bool space_task_stop(const wchar_t *worker, const SpaceSid *account);
bool space_programs_equal(const wchar_t *first, const wchar_t *second);
bool space_install_worker(const wchar_t *source, const wchar_t *destination);

#endif
