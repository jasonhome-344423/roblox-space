#ifndef SPACE_INSTALL_WINDOWS_H
#define SPACE_INSTALL_WINDOWS_H

#include "install_deployment.h"

bool space_supported_windows(void);
bool space_installer_english(void);
bool space_default_install(SpacePath *out);
HANDLE space_install_lock(void);
bool space_install_stopped(const wchar_t *directory);
bool space_install_register(const wchar_t *directory, bool shortcuts);
bool space_install_unregister(const wchar_t *directory);
bool space_migrate_settings(void);
bool space_quote_append(wchar_t *line, size_t capacity, const wchar_t *argument);

#endif
