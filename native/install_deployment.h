#ifndef SPACE_INSTALL_DEPLOYMENT_H
#define SPACE_INSTALL_DEPLOYMENT_H

#include "install_payload.h"

#define SPACE_PRODUCT_ID "50C74DBA-AE15-4DBC-B8CD-9679DAC4E2F7"

typedef bool (*SpaceInstallFinish)(void *context, const wchar_t *directory);

bool space_path_within(const wchar_t *child, const wchar_t *root);
bool space_install_directory(const wchar_t *requested, SpacePath *out);
bool space_install_record(const wchar_t *directory, SpacePackage *out);
bool space_install_files(const wchar_t *requested, const void *payload, size_t size,
    SpaceInstallProgress report, SpaceInstallFinish finish, void *context);
bool space_uninstall_files(const wchar_t *requested, const wchar_t *expected_uninstaller,
    SpaceInstallFinish finish, void *context);

#endif
