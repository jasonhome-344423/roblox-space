#define COBJMACROS
#include "space_json.h"

#include <roapi.h>
#include <winstring.h>
#include <windows.data.json.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

typedef __x_ABI_CWindows_CData_CJson_CIJsonObjectStatics ObjectFactory;
typedef __x_ABI_CWindows_CData_CJson_CIJsonObjectWithDefaultValues ObjectDefaults;
typedef __x_ABI_CWindows_CData_CJson_CIJsonValue JsonValue;
typedef __x_ABI_CWindows_CData_CJson_CIJsonValueStatics ValueFactory;

static const IID object_id = { 0x064e24dd, 0x29c2, 0x4f83, { 0x9a, 0xc1, 0x9e, 0xe1, 0x15, 0x78, 0xbe, 0xb3 } };
static const IID object_factory_id = { 0x2289f159, 0x54de, 0x45d8, { 0xab, 0xcc, 0x22, 0x60, 0x3f, 0xa0, 0x66, 0xa0 } };
static const IID object_defaults_id = { 0xd960d2a2, 0xb7f0, 0x4f00, { 0x8e, 0x44, 0xd8, 0x2c, 0xf4, 0x15, 0xea, 0x13 } };
static const IID value_id = { 0xa3219ecb, 0xf0b3, 0x4dcd, { 0xbe, 0xee, 0x19, 0xd4, 0x8c, 0xd3, 0xed, 0x1e } };
static const IID value_factory_id = { 0x5f6b544a, 0x2f53, 0x48e1, { 0x91, 0xa3, 0xf7, 0x8b, 0x50, 0xa6, 0x34, 0x5c } };

static HRESULT reference(const wchar_t *text, HSTRING_HEADER *header, HSTRING *out)
{
    return WindowsCreateStringReference(text, (UINT32)wcslen(text), header, out);
}

static bool utf8_to_string(const char *text, size_t length, HSTRING *out)
{
    *out = NULL;
    if (!length)
        return true;
    if (length > INT_MAX || memchr(text, '\0', length))
        return false;
    const int units = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, (int)length, NULL, 0);
    if (!units)
        return false;
    wchar_t *buffer = malloc(sizeof(*buffer) * (size_t)units);
    if (!buffer)
        return false;
    const bool ok = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text, (int)length, buffer, units) == units &&
        SUCCEEDED(WindowsCreateString(buffer, (UINT32)units, out));
    free(buffer);
    return ok;
}

static bool string_to_utf8(HSTRING string, SpaceBytes *out)
{
    *out = (SpaceBytes){0};
    UINT32 units;
    const wchar_t *text = WindowsGetStringRawBuffer(string, &units);
    if (units > INT_MAX || wmemchr(text, L'\0', units))
        return false;
    const int bytes = units ? WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, (int)units, NULL, 0, NULL, NULL) : 0;
    if (units && !bytes)
        return false;
    char *data = malloc((size_t)bytes + 1);
    if (!data)
        return false;
    if (bytes && WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text, (int)units, data, bytes, NULL, NULL) != bytes) {
        free(data);
        return false;
    }
    data[bytes] = '\0';
    *out = (SpaceBytes){ data, (size_t)bytes };
    return true;
}

static HRESULT activation_factory(const wchar_t *name, const IID *id, void **out)
{
    HSTRING_HEADER header;
    HSTRING type;
    const HRESULT result = reference(name, &header, &type);
    return FAILED(result) ? result : RoGetActivationFactory(type, id, out);
}

SpaceJson *space_json_parse(const char *text, size_t length)
{
    HSTRING input;
    if (!length || !utf8_to_string(text, length, &input))
        return NULL;
    ObjectFactory *factory = NULL;
    SpaceJson *json = NULL;
    if (SUCCEEDED(activation_factory(RuntimeClass_Windows_Data_Json_JsonObject, &object_factory_id, (void **)&factory))) {
        boolean parsed = FALSE;
        if (FAILED(factory->lpVtbl->TryParse(factory, input, &json, &parsed)) || !parsed) {
            space_json_free(json);
            json = NULL;
        }
        factory->lpVtbl->Release(factory);
    }
    WindowsDeleteString(input);
    return json;
}

SpaceJson *space_json_create(void)
{
    HSTRING_HEADER header;
    HSTRING name;
    IInspectable *instance = NULL;
    SpaceJson *json = NULL;
    if (SUCCEEDED(reference(RuntimeClass_Windows_Data_Json_JsonObject, &header, &name)) &&
        SUCCEEDED(RoActivateInstance(name, &instance))) {
        IInspectable_QueryInterface(instance, &object_id, (void **)&json);
        IInspectable_Release(instance);
    }
    return json;
}

void space_json_free(SpaceJson *json)
{
    if (json)
        json->lpVtbl->Release(json);
}

static ObjectDefaults *defaults(SpaceJson *json)
{
    ObjectDefaults *result = NULL;
    json->lpVtbl->QueryInterface(json, &object_defaults_id, (void **)&result);
    return result;
}

bool space_json_text(SpaceJson *json, const wchar_t *key, char *out, size_t capacity)
{
    HSTRING_HEADER header;
    HSTRING name, value = NULL;
    ObjectDefaults *object = defaults(json);
    if (!object)
        return false;
    const bool read = SUCCEEDED(reference(key, &header, &name)) &&
        SUCCEEDED(object->lpVtbl->GetNamedStringOrDefault(object, name, NULL, &value));
    object->lpVtbl->Release(object);
    SpaceBytes utf8 = {0};
    const bool ok = read && string_to_utf8(value, &utf8) && utf8.data && utf8.size < capacity;
    if (ok)
        memcpy(out, utf8.data, utf8.size + 1);
    space_bytes_free(&utf8);
    WindowsDeleteString(value);
    return ok;
}

bool space_json_number(SpaceJson *json, const wchar_t *key, double fallback, double *out)
{
    HSTRING_HEADER header;
    HSTRING name;
    ObjectDefaults *object = defaults(json);
    if (!object)
        return false;
    const bool read = SUCCEEDED(reference(key, &header, &name)) &&
        SUCCEEDED(object->lpVtbl->GetNamedNumberOrDefault(object, name, fallback, out));
    object->lpVtbl->Release(object);
    return read;
}

bool space_json_bool(SpaceJson *json, const wchar_t *key, bool fallback, bool *out)
{
    HSTRING_HEADER header;
    HSTRING name;
    ObjectDefaults *object = defaults(json);
    if (!object)
        return false;
    boolean value = FALSE;
    const bool read = SUCCEEDED(reference(key, &header, &name)) &&
        SUCCEEDED(object->lpVtbl->GetNamedBooleanOrDefault(object, name, fallback, &value));
    object->lpVtbl->Release(object);
    if (read)
        *out = value != FALSE;
    return read;
}

static ValueFactory *value_factory(void)
{
    ValueFactory *factory = NULL;
    activation_factory(RuntimeClass_Windows_Data_Json_JsonValue, &value_factory_id, (void **)&factory);
    return factory;
}

static bool set_value(SpaceJson *json, const wchar_t *key, JsonValue *value)
{
    if (!value)
        return false;
    HSTRING_HEADER header;
    HSTRING name;
    const bool set = SUCCEEDED(reference(key, &header, &name)) &&
        SUCCEEDED(json->lpVtbl->SetNamedValue(json, name, value));
    value->lpVtbl->Release(value);
    return set;
}

bool space_json_set_text(SpaceJson *json, const wchar_t *key, const char *value)
{
    HSTRING text;
    if (!utf8_to_string(value, strlen(value), &text))
        return false;
    JsonValue *field = NULL;
    ValueFactory *factory = value_factory();
    if (factory) {
        factory->lpVtbl->CreateStringValue(factory, text, &field);
        factory->lpVtbl->Release(factory);
    }
    WindowsDeleteString(text);
    return set_value(json, key, field);
}

bool space_json_set_number(SpaceJson *json, const wchar_t *key, double value)
{
    JsonValue *field = NULL;
    ValueFactory *factory = value_factory();
    if (factory) {
        factory->lpVtbl->CreateNumberValue(factory, value, &field);
        factory->lpVtbl->Release(factory);
    }
    return set_value(json, key, field);
}

bool space_json_set_bool(SpaceJson *json, const wchar_t *key, bool value)
{
    JsonValue *field = NULL;
    ValueFactory *factory = value_factory();
    if (factory) {
        factory->lpVtbl->CreateBooleanValue(factory, value, &field);
        factory->lpVtbl->Release(factory);
    }
    return set_value(json, key, field);
}

bool space_json_serialize(SpaceJson *json, SpaceBytes *out)
{
    JsonValue *value = NULL;
    if (FAILED(json->lpVtbl->QueryInterface(json, &value_id, (void **)&value)))
        return false;
    HSTRING text = NULL;
    const bool ok = SUCCEEDED(value->lpVtbl->Stringify(value, &text)) && string_to_utf8(text, out);
    WindowsDeleteString(text);
    value->lpVtbl->Release(value);
    return ok;
}

SpaceJson *space_json_child(SpaceJson *json, const wchar_t *key)
{
    if (!json)
        return NULL;
    HSTRING_HEADER header;
    HSTRING name;
    SpaceJson *child = NULL;
    if (SUCCEEDED(reference(key, &header, &name)))
        json->lpVtbl->GetNamedObject(json, name, &child);
    return child;
}

bool space_json_array_object(SpaceJson *json, const wchar_t *key, UINT32 index, SpaceJson **out)
{
    *out = NULL;
    if (!json)
        return false;
    HSTRING_HEADER header;
    HSTRING name;
    __x_ABI_CWindows_CData_CJson_CIJsonArray *array = NULL;
    if (FAILED(reference(key, &header, &name)) || FAILED(json->lpVtbl->GetNamedArray(json, name, &array)) || !array)
        return false;
    const HRESULT result = array->lpVtbl->GetObjectAt(array, index, out);
    array->lpVtbl->Release(array);
    return result != E_BOUNDS && result != HRESULT_FROM_WIN32(ERROR_INVALID_INDEX);
}
