#include "space_json.h"

#include <roapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(bool ok, const char *description)
{
    if (!ok) {
        fprintf(stderr, "%s\n", description);
        exit(EXIT_FAILURE);
    }
}

int main(void)
{
    check(SUCCEEDED(RoInitialize(RO_INIT_MULTITHREADED)), "initialize WinRT");
    const char document[] = "{\"text\":\"台灣😀\\n\",\"n\":-1.5,\"flag\":true,\"array\":[false,{\"value\":\"yes\"}],"
        "\"child\":{\"text\":\"value\"},\"hidden\":\"a\\u0000b\"}";
    SpaceJson *json = space_json_parse(document, sizeof(document) - 1);
    check(json != NULL, "parse Unicode JSON");
    char text[48];
    double number = 0;
    bool flag = false;
    check(space_json_text(json, L"text", text, sizeof(text)) && !strcmp(text, "台灣😀\n"), "read UTF-8");
    check(!space_json_text(json, L"text", text, strlen("台灣😀\n")), "reject a buffer without room for NUL");
    check(!space_json_text(json, L"hidden", text, sizeof(text)), "reject decoded NUL in a string");
    check(space_json_text(json, L"absent", text, sizeof(text)) && !text[0], "missing text defaults to empty");
    check(space_json_number(json, L"n", 0, &number) && number == -1.5, "read a fractional number");
    check(space_json_number(json, L"missing", 42, &number) && number == 42, "default for an absent number");
    check(space_json_bool(json, L"flag", false, &flag) && flag, "read a Boolean");
    check(space_json_bool(json, L"missing", true, &flag) && flag, "default for an absent Boolean");
    SpaceJson *child = space_json_child(json, L"child");
    check(child && space_json_text(child, L"text", text, sizeof(text)) && !strcmp(text, "value"), "read a child");
    space_json_free(child);
    check(!space_json_child(json, L"n"), "a number is not a child object");
    check(space_json_array_object(json, L"array", 0, &child) && !child, "skip a non-object array element");
    check(space_json_array_object(json, L"array", 1, &child) && child, "read an array object");
    space_json_free(child);
    check(!space_json_array_object(json, L"array", 2, &child) && !child, "stop at the end of an array");
    space_json_free(json);

    const char *invalid[] = {"", "[]", "null", "{", "{\"x\":1}trailing", "{\"x\":\"\xff\"}"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i)
        check(!space_json_parse(invalid[i], strlen(invalid[i])), "reject malformed, non-object or non-UTF-8 input");
    check(!space_json_parse("{}\0{}", 5), "reject embedded raw NUL");

    json = space_json_create();
    SpaceBytes serialized = {0};
    check(json && space_json_set_text(json, L"escaped", "x\"\\\n") &&
        space_json_set_number(json, L"n", 10) && space_json_set_bool(json, L"flag", false) &&
        space_json_serialize(json, &serialized), "build and serialize a JSON object");
    space_json_free(json);
    json = space_json_parse(serialized.data, serialized.size);
    check(json && space_json_text(json, L"escaped", text, sizeof(text)) && !strcmp(text, "x\"\\\n") &&
        space_json_number(json, L"n", 0, &number) && number == 10 &&
        space_json_bool(json, L"flag", true, &flag) && !flag, "round-trip escaped strings and scalars");
    space_json_free(json);
    space_bytes_free(&serialized);
    RoUninitialize();
    return EXIT_SUCCESS;
}
