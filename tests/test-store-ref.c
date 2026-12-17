// cmocka includes
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <stdint.h>
#include <cmocka.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <json-c/json.h>
#include "../include/jsoncdaccord.h"

// Tests for the limits of the "store" and "ref" modules: string lengths,
// $ref nesting and $ref file loading. Build with JDAC_USE_ASAN=ON.

// Return a string of n copies of c. The caller frees it.
static char *repeat(char c, size_t n)
{
    char *s = malloc(n + 1);
    assert_non_null(s);
    memset(s, c, n);
    s[n] = '\0';
    return s;
}

// Validate instance against schema, both given as JSON text.
static int validate_text(const char *schema_text, const char *instance_text)
{
    json_object *schema = json_tokener_parse(schema_text);
    json_object *instance = json_tokener_parse(instance_text);
    assert_non_null(schema);
    assert_non_null(instance);
    int err = jdac_validate(instance, schema);
    json_object_put(instance);
    json_object_put(schema);
    return err;
}

// Validate {} against {"<keyword>": "<n x 'a'>"}.
static int validate_keyword_of_length(const char *keyword, size_t n)
{
    char *value = repeat('a', n);
    char schema[1024];
    snprintf(schema, sizeof(schema), "{\"%s\":\"%s\"}", keyword, value);
    free(value);
    return validate_text(schema, "{}");
}

static void test_store_id_length(void **state)
{
    (void)state;
    assert_int_equal(validate_keyword_of_length("$id", 127), JDAC_ERR_VALID);
    assert_int_equal(validate_keyword_of_length("$id", 128), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_keyword_of_length("$id", 192), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_keyword_of_length("$id", 300), JDAC_ERR_SCHEMA_ERROR);
}

static void test_store_anchor_length(void **state)
{
    (void)state;
    assert_int_equal(validate_keyword_of_length("$anchor", 31), JDAC_ERR_VALID);
    assert_int_equal(validate_keyword_of_length("$anchor", 32), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_keyword_of_length("$anchor", 300), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_keyword_of_length("$dynamicAnchor", 31), JDAC_ERR_VALID);
    assert_int_equal(validate_keyword_of_length("$dynamicAnchor", 32), JDAC_ERR_SCHEMA_ERROR);
}

// A schema with a too-long $dynamicAnchor is rejected, also when a $ref points
// to that node.
static void test_store_long_anchor_with_ref(void **state)
{
    (void)state;
    char *anchor = repeat('A', 40);
    char schema[512];
    snprintf(schema, sizeof(schema),
             "{\"properties\":{\"x\":{\"$ref\":\"#/$defs/a\"}},"
             "\"$defs\":{\"a\":{\"$dynamicAnchor\":\"%s\",\"type\":\"string\"}}}",
             anchor);
    free(anchor);
    assert_int_equal(validate_text(schema, "{\"x\":\"hi\"}"), JDAC_ERR_SCHEMA_ERROR);
}

// A property may be named "$id". Its value is a schema, not an identifier.
static void test_store_non_string_id_is_not_an_identifier(void **state)
{
    (void)state;
    const char *schema = "{\"properties\":{\"$id\":{\"type\":\"string\"}}}";
    assert_int_equal(validate_text(schema, "{\"$id\":\"x\"}"), JDAC_ERR_VALID);
    assert_int_equal(validate_text(schema, "{\"$id\":1}"), JDAC_ERR_INVALID);
}

// Validate {} against {"properties": {"<n x 'k'>": {}}}. The store path of the
// inner schema is "#/properties/" followed by the key, so 13 + n chars.
static int validate_key_of_length(size_t n)
{
    char *key = repeat('k', n);
    char schema[1024];
    snprintf(schema, sizeof(schema), "{\"properties\":{\"%s\":{}}}", key);
    free(key);
    return validate_text(schema, "{}");
}

static void test_store_path_length(void **state)
{
    (void)state;
    assert_int_equal(validate_key_of_length(255 - 13), JDAC_ERR_VALID);
    assert_int_equal(validate_key_of_length(256 - 13), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_key_of_length(300), JDAC_ERR_SCHEMA_ERROR);
}

// Many short keys in a deep tree: the path grows at each level.
static void test_store_deep_path(void **state)
{
    (void)state;
    char schema[4096] = "";
    char tail[4096] = "";
    const char *key = "abcdefghijklmnop"; // with "/properties/", 29 chars a level
    for (int i = 0; i < 12; i++) {
        strcat(schema, "{\"properties\":{\"");
        strcat(schema, key);
        strcat(schema, "\":");
        strcat(tail, "}}");
    }
    strcat(schema, "{}");
    strcat(schema, tail);
    assert_int_equal(validate_text(schema, "{}"), JDAC_ERR_SCHEMA_ERROR);
}

// $ref still resolves to a node in the store.
static void test_store_ref_still_resolves(void **state)
{
    (void)state;
    const char *schema = "{\"properties\":{\"x\":{\"$ref\":\"#/$defs/s\"}},"
                         "\"$defs\":{\"s\":{\"type\":\"string\"}}}";
    assert_int_equal(validate_text(schema, "{\"x\":\"hi\"}"), JDAC_ERR_VALID);
    assert_int_equal(validate_text(schema, "{\"x\":1}"), JDAC_ERR_INVALID);
}

// A $anchor or $dynamicAnchor that is not a string is not an identifier, and a
// property can have the name "$anchor". The store skips both.
static void test_store_non_string_anchor_is_not_an_identifier(void **state)
{
    (void)state;
    const char *keywords[] = {
        "\"$anchor\":{\"x\":1}",   "\"$anchor\":[1,2]",       "\"$anchor\":12345",
        "\"$dynamicAnchor\":true", "\"$dynamicAnchor\":null", "\"$id\":12345",
    };
    for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++) {
        char schema[256];
        snprintf(schema, sizeof(schema), "{\"properties\":{\"a\":{%s,\"type\":\"number\"}}}",
                 keywords[i]);
        assert_int_equal(validate_text(schema, "{\"a\":1}"), JDAC_ERR_VALID);
        assert_int_equal(validate_text(schema, "{\"a\":\"x\"}"), JDAC_ERR_INVALID);
    }

    const char *schema = "{\"properties\":{\"$anchor\":{\"type\":\"string\"},"
                         "\"$dynamicAnchor\":{\"type\":\"string\"}}}";
    assert_int_equal(validate_text(schema, "{\"$anchor\":\"x\",\"$dynamicAnchor\":\"y\"}"),
                     JDAC_ERR_VALID);
    assert_int_equal(validate_text(schema, "{\"$anchor\":1}"), JDAC_ERR_INVALID);
}

// A schema with 10 nested "properties" levels. The store path of the innermost
// schema is "#" followed by 10 times ("/properties/" and a key), total chars.
static int validate_nested_path_of_length(size_t total)
{
    enum { LEVELS = 10 };
    size_t keychars = total - 1 - LEVELS * strlen("/properties/");
    char schema[4096] = "";
    size_t len = 0;
    for (int i = 0; i < LEVELS; i++) {
        size_t keylen = keychars / LEVELS + (i < (int)(keychars % LEVELS) ? 1 : 0);
        char *key = repeat('k', keylen);
        len +=
            (size_t)snprintf(schema + len, sizeof(schema) - len, "{\"properties\":{\"%s\":", key);
        free(key);
    }
    len += (size_t)snprintf(schema + len, sizeof(schema) - len, "{}");
    for (int i = 0; i < LEVELS; i++) {
        len += (size_t)snprintf(schema + len, sizeof(schema) - len, "}}");
    }
    assert_true(len < sizeof(schema));
    return validate_text(schema, "{}");
}

// The path limit is the same when the path comes from many levels.
static void test_store_nested_path_length(void **state)
{
    (void)state;
    assert_int_equal(validate_nested_path_of_length(254), JDAC_ERR_VALID);
    assert_int_equal(validate_nested_path_of_length(255), JDAC_ERR_VALID);
    assert_int_equal(validate_nested_path_of_length(256), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_nested_path_of_length(300), JDAC_ERR_SCHEMA_ERROR);
}

int main(void)
{
    // clang-format off
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_store_id_length),
        cmocka_unit_test(test_store_anchor_length),
        cmocka_unit_test(test_store_long_anchor_with_ref),
        cmocka_unit_test(test_store_non_string_id_is_not_an_identifier),
        cmocka_unit_test(test_store_path_length),
        cmocka_unit_test(test_store_deep_path),
        cmocka_unit_test(test_store_ref_still_resolves),
        cmocka_unit_test(test_store_non_string_anchor_is_not_an_identifier),
        cmocka_unit_test(test_store_nested_path_length),
    };
    // clang-format on

    return cmocka_run_group_tests(tests, NULL, NULL);
}
