#ifndef SPACE_MANAGER_TASK_DEFINITION_H
#define SPACE_MANAGER_TASK_DEFINITION_H

#include "manager_task.h"
#include <taskschd.h>

bool space_task_build_definition(ITaskDefinition *definition, BSTR user, const wchar_t *worker);
bool space_task_validate_definition(ITaskDefinition *definition, const wchar_t *worker, const SpaceSid *account);

#endif
