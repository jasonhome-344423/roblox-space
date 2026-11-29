#ifndef SPACE_JSON_H
#define SPACE_JSON_H

#include "win_support.h"

typedef struct __x_ABI_CWindows_CData_CJson_CIJsonObject SpaceJson;

SpaceJson *space_json_parse(const char *text, size_t length);
SpaceJson *space_json_create(void);
void space_json_free(SpaceJson *json);
bool space_json_text(SpaceJson *json, const wchar_t *key, char *out, size_t capacity);
bool space_json_number(SpaceJson *json, const wchar_t *key, double fallback, double *out);
bool space_json_bool(SpaceJson *json, const wchar_t *key, bool fallback, bool *out);
bool space_json_set_text(SpaceJson *json, const wchar_t *key, const char *value);
bool space_json_set_number(SpaceJson *json, const wchar_t *key, double value);
bool space_json_set_bool(SpaceJson *json, const wchar_t *key, bool value);
bool space_json_serialize(SpaceJson *json, SpaceBytes *out);
SpaceJson *space_json_child(SpaceJson *json, const wchar_t *key);
bool space_json_array_object(SpaceJson *json, const wchar_t *key, UINT32 index, SpaceJson **out);

#endif
