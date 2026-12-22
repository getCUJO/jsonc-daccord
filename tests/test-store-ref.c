// cmocka includes
#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <stdint.h>
#include <cmocka.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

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

// A $ref cycle ends with a schema error.
static void test_ref_cycle(void **state)
{
    (void)state;
    assert_int_equal(validate_text("{\"$ref\":\"#/\"}", "1"), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_text("{\"$defs\":{\"a\":{\"$ref\":\"#/$defs/b\"},"
                                   "\"b\":{\"$ref\":\"#/$defs/a\"}},"
                                   "\"$ref\":\"#/$defs/a\"}",
                                   "1"),
                     JDAC_ERR_SCHEMA_ERROR);
}

// A schema in which the root $ref follows a chain of n $refs: d0 -> d1 -> ... ->
// d(n-1), which is {}.
static int validate_ref_chain(int n)
{
    char schema[8192] = "{\"$defs\":{";
    size_t len = strlen(schema);
    for (int i = 0; i < n - 1; i++) {
        len += (size_t)snprintf(schema + len, sizeof(schema) - len,
                                "\"d%d\":{\"$ref\":\"#/$defs/d%d\"},", i, i + 1);
    }
    len += (size_t)snprintf(schema + len, sizeof(schema) - len,
                            "\"d%d\":{}},\"$ref\":\"#/$defs/d0\"}", n - 1);
    assert_true(len < sizeof(schema));
    return validate_text(schema, "{}");
}

// One validation follows at most JDAC_REF_MAX_DEPTH (64) $refs in a row.
static void test_ref_chain_length(void **state)
{
    (void)state;
    assert_int_equal(validate_ref_chain(1), JDAC_ERR_VALID);
    assert_int_equal(validate_ref_chain(63), JDAC_ERR_VALID);
    assert_int_equal(validate_ref_chain(64), JDAC_ERR_VALID);
    assert_int_equal(validate_ref_chain(65), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_ref_chain(200), JDAC_ERR_SCHEMA_ERROR);
}

// A $ref that points to itself, directly or from inside a property.
static void test_ref_cycle_variants(void **state)
{
    (void)state;
    assert_int_equal(validate_text("{\"$defs\":{\"a\":{\"$ref\":\"#/$defs/a\"}},"
                                   "\"$ref\":\"#/$defs/a\"}",
                                   "1"),
                     JDAC_ERR_SCHEMA_ERROR);
    // the error is reported as invalid, because it is in a property
    assert_int_equal(
        validate_text("{\"properties\":{\"v\":{\"$ref\":\"#/properties/v\"}}}", "{\"v\":1}"),
        JDAC_ERR_INVALID);
}

// Build {"c":{"c":...}} with depth levels, and leaf as the innermost value.
static json_object *nested_instance(int depth, json_object *leaf)
{
    json_object *jobj = leaf;
    for (int i = 0; i < depth; i++) {
        json_object *parent = json_object_new_object();
        json_object_object_add(parent, "c", jobj);
        jobj = parent;
    }
    return jobj;
}

// A recursive schema follows one $ref for each level of the instance.
static void test_ref_recursive_schema(void **state)
{
    (void)state;
    json_object *schema =
        json_tokener_parse("{\"type\":\"object\",\"properties\":{\"c\":{\"$ref\":\"#/\"}}}");
    assert_non_null(schema);

    json_object *jobj = nested_instance(63, json_object_new_object());
    assert_int_equal(jdac_validate(jobj, schema), JDAC_ERR_VALID);
    json_object_put(jobj);

    jobj = nested_instance(63, json_object_new_int(1));
    assert_int_equal(jdac_validate(jobj, schema), JDAC_ERR_INVALID);
    json_object_put(jobj);

    // Deeper than JDAC_REF_MAX_DEPTH (64): validation fails. The result is
    // JDAC_ERR_INVALID, not JDAC_ERR_SCHEMA_ERROR, because
    // _jdac_check_properties() reports any error in a property as invalid.
    jobj = nested_instance(65, json_object_new_object());
    assert_int_equal(jdac_validate(jobj, schema), JDAC_ERR_INVALID);
    json_object_put(jobj);

    json_object_put(schema);
}

// Folder layout for the $ref file tests, under the test working directory:
//   <dir>/inside/s.json     {"type":"string"}
//   <dir>/inside/a..json    {"type":"string"}  (".." in a name, not a segment)
//   <dir>/outside.json      {"type":"string"}  (outside localpath)
struct ref_files {
    char dir[64];
    char inside[128];
};

static void write_file(const char *dir, const char *name, const char *text)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "w");
    assert_non_null(f);
    fputs(text, f);
    fclose(f);
}

static void remove_file(const char *dir, const char *name)
{
    char path[256];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    unlink(path);
}

static void ref_files_create(struct ref_files *rf)
{
    snprintf(rf->dir, sizeof(rf->dir), "reftest-XXXXXX");
    assert_non_null(mkdtemp(rf->dir));
    snprintf(rf->inside, sizeof(rf->inside), "%s/inside", rf->dir);
    assert_int_equal(mkdir(rf->inside, 0700), 0);
    write_file(rf->inside, "s.json", "{\"type\":\"string\"}");
    write_file(rf->inside, "a..json", "{\"type\":\"string\"}");
    write_file(rf->dir, "outside.json", "{\"type\":\"string\"}");
}

static void ref_files_remove(struct ref_files *rf)
{
    remove_file(rf->inside, "s.json");
    remove_file(rf->inside, "a..json");
    remove_file(rf->dir, "outside.json");
    rmdir(rf->inside);
    rmdir(rf->dir);
    jdac_ref_set_localpath(NULL);
}

// Validate instance_text against {"$ref":"x://h/<path>"}.
static int validate_ref_to(const char *path, const char *instance_text)
{
    char schema[1024];
    snprintf(schema, sizeof(schema), "{\"$ref\":\"x://h/%s\"}", path);
    return validate_text(schema, instance_text);
}

// Without a localpath, a $ref does not load files.
static void test_ref_file_needs_localpath(void **state)
{
    (void)state;
    struct ref_files rf;
    ref_files_create(&rf);
    jdac_ref_set_localpath(NULL);

    char path[256];
    snprintf(path, sizeof(path), "%s/inside/s.json", rf.dir);
    assert_int_equal(validate_ref_to(path, "1"), JDAC_ERR_JSON_NOT_FOUND);
    assert_int_equal(validate_ref_to(path, "\"a\""), JDAC_ERR_JSON_NOT_FOUND);

    ref_files_remove(&rf);
}

// A $ref to a file gives the same result with or without a root $id.
static void test_ref_file_with_root_id(void **state)
{
    (void)state;
    struct ref_files rf;
    ref_files_create(&rf);
    const char *schema = "{\"$id\":\"x://h/root.json\",\"$ref\":\"x://h/s.json\"}";

    jdac_ref_set_localpath(NULL);
    assert_int_equal(validate_text(schema, "1"), JDAC_ERR_JSON_NOT_FOUND);

    char localpath[160];
    snprintf(localpath, sizeof(localpath), "%s/", rf.inside);
    assert_int_equal(jdac_ref_set_localpath(localpath), JDAC_ERR_VALID);
    assert_int_equal(validate_text(schema, "\"a\""), JDAC_ERR_VALID);
    assert_int_equal(validate_text(schema, "1"), JDAC_ERR_INVALID);

    ref_files_remove(&rf);
}

// A $ref to the path of the root $id still means the root schema.
static void test_ref_to_root_id_path(void **state)
{
    (void)state;
    const char *schema = "{\"$id\":\"x://h/root.json\",\"type\":\"object\","
                         "\"properties\":{\"c\":{\"$ref\":\"y://other/root.json\"}}}";
    assert_int_equal(validate_text(schema, "{\"c\":{\"c\":{}}}"), JDAC_ERR_VALID);
    assert_int_equal(validate_text(schema, "{\"c\":{\"c\":1}}"), JDAC_ERR_INVALID);
}

static void test_ref_file_inside_localpath(void **state)
{
    (void)state;
    struct ref_files rf;
    ref_files_create(&rf);
    char localpath[160];
    snprintf(localpath, sizeof(localpath), "%s/", rf.inside);
    assert_int_equal(jdac_ref_set_localpath(localpath), JDAC_ERR_VALID);

    assert_int_equal(validate_ref_to("s.json", "\"a\""), JDAC_ERR_VALID);
    assert_int_equal(validate_ref_to("s.json", "1"), JDAC_ERR_INVALID);
    assert_int_equal(validate_ref_to("a..json", "1"), JDAC_ERR_INVALID);
    assert_int_equal(validate_ref_to("missing.json", "1"), JDAC_ERR_JSON_NOT_FOUND);

    ref_files_remove(&rf);
}

static void test_ref_file_dotdot(void **state)
{
    (void)state;
    struct ref_files rf;
    ref_files_create(&rf);
    char localpath[160];
    snprintf(localpath, sizeof(localpath), "%s/", rf.inside);
    assert_int_equal(jdac_ref_set_localpath(localpath), JDAC_ERR_VALID);

    assert_int_equal(validate_ref_to("../outside.json", "1"), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_ref_to("x/../s.json", "1"), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_ref_to("..", "1"), JDAC_ERR_SCHEMA_ERROR);

    ref_files_remove(&rf);
}

static void test_ref_set_localpath_length(void **state)
{
    (void)state;
    struct ref_files rf;
    ref_files_create(&rf);
    char localpath[160];
    snprintf(localpath, sizeof(localpath), "%s/", rf.inside);
    assert_int_equal(jdac_ref_set_localpath(localpath), JDAC_ERR_VALID);

    // too long: the call fails and the old localpath stays
    char *longpath = repeat('p', 300);
    assert_int_equal(jdac_ref_set_localpath(longpath), JDAC_ERR_WRONG_ARGS);
    free(longpath);
    assert_int_equal(validate_ref_to("s.json", "1"), JDAC_ERR_INVALID);

    longpath = repeat('p', 255);
    assert_int_equal(jdac_ref_set_localpath(longpath), JDAC_ERR_VALID);
    free(longpath);

    // "" turns file loading off
    assert_int_equal(jdac_ref_set_localpath(""), JDAC_ERR_VALID);
    assert_int_equal(validate_ref_to("s.json", "1"), JDAC_ERR_JSON_NOT_FOUND);

    ref_files_remove(&rf);
}

// The file path is "<localpath>.<path of the $ref>", and it must be shorter than
// 512 chars. A longer path is a schema error. A shorter one names a file that
// does not exist.
static void test_ref_file_path_length(void **state)
{
    (void)state;
    struct ref_files rf;
    ref_files_create(&rf);
    char localpath[160];
    snprintf(localpath, sizeof(localpath), "%s/", rf.inside);
    assert_int_equal(jdac_ref_set_localpath(localpath), JDAC_ERR_VALID);

    // the path of the $ref has "/" in front of the name, and there is a "."
    size_t max_name = 511 - strlen(localpath) - 2;
    char *name = repeat('n', max_name);
    assert_int_equal(validate_ref_to(name, "1"), JDAC_ERR_JSON_NOT_FOUND);
    free(name);
    name = repeat('n', max_name + 1);
    assert_int_equal(validate_ref_to(name, "1"), JDAC_ERR_SCHEMA_ERROR);
    free(name);
    name = repeat('n', 600);
    assert_int_equal(validate_ref_to(name, "1"), JDAC_ERR_SCHEMA_ERROR);
    free(name);

    ref_files_remove(&rf);
}

// Only a segment that is exactly ".." is rejected.
static void test_ref_file_path_segments(void **state)
{
    (void)state;
    struct ref_files rf;
    ref_files_create(&rf);
    char localpath[160];
    snprintf(localpath, sizeof(localpath), "%s/", rf.inside);
    assert_int_equal(jdac_ref_set_localpath(localpath), JDAC_ERR_VALID);

    assert_int_equal(validate_ref_to("./s.json", "\"a\""), JDAC_ERR_VALID);
    assert_int_equal(validate_ref_to("/../outside.json", "1"), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_ref_to("x/..", "1"), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_ref_to("x/../../outside.json", "1"), JDAC_ERR_SCHEMA_ERROR);
    assert_int_equal(validate_ref_to("..a/s.json", "1"), JDAC_ERR_JSON_NOT_FOUND);
    assert_int_equal(validate_ref_to(".../s.json", "1"), JDAC_ERR_JSON_NOT_FOUND);

    ref_files_remove(&rf);
}

// A root $ref to the root $id is a cycle.
static void test_ref_to_root_id_cycle(void **state)
{
    (void)state;
    const char *schema = "{\"$id\":\"x://h/root.json\",\"$ref\":\"x://h/root.json\"}";
    assert_int_equal(validate_text(schema, "1"), JDAC_ERR_SCHEMA_ERROR);
}

// A $ref to the root $id with a fragment points into the root schema. It does
// not name a file, so it works without a localpath.
static void test_ref_to_root_id_fragment(void **state)
{
    (void)state;
    jdac_ref_set_localpath(NULL);

    const char *top = "{\"$id\":\"https://ex.com/a.json\","
                      "\"$defs\":{\"x\":{\"type\":\"integer\"}},"
                      "\"$ref\":\"https://ex.com/a.json#/$defs/x\"}";
    assert_int_equal(validate_text(top, "1"), JDAC_ERR_VALID);
    assert_int_equal(validate_text(top, "\"s\""), JDAC_ERR_INVALID);

    const char *prop = "{\"$id\":\"https://ex.com/a.json\","
                       "\"$defs\":{\"x\":{\"type\":\"integer\"}},"
                       "\"properties\":{\"v\":{\"$ref\":\"https://ex.com/a.json#/$defs/x\"}}}";
    assert_int_equal(validate_text(prop, "{\"v\":1}"), JDAC_ERR_VALID);
    assert_int_equal(validate_text(prop, "{\"v\":\"s\"}"), JDAC_ERR_INVALID);

    // "#" alone is the root schema
    const char *root = "{\"$id\":\"https://ex.com/a.json\",\"type\":\"object\","
                       "\"properties\":{\"c\":{\"$ref\":\"https://ex.com/a.json#\"}}}";
    assert_int_equal(validate_text(root, "{\"c\":{\"c\":{}}}"), JDAC_ERR_VALID);
    assert_int_equal(validate_text(root, "{\"c\":{\"c\":1}}"), JDAC_ERR_INVALID);

    // a pointer that is not in the store
    const char *missing = "{\"$id\":\"https://ex.com/a.json\","
                          "\"$ref\":\"https://ex.com/a.json#/$defs/missing\"}";
    assert_int_equal(validate_text(missing, "1"), JDAC_ERR_JSON_NOT_FOUND);
}

// The store does not resolve a relative $id, so a $ref to a subschema below it
// is treated as a file name. This is the JSON-Schema-Test-Suite case
// "Location-independent identifier with base URI change in subschema". Before,
// the $ref counted as valid, and now it fails.
static void test_ref_to_relative_id_is_not_resolved(void **state)
{
    (void)state;
    const char *schema = "{\"$id\":\"http://localhost:1234/root\","
                         "\"$ref\":\"http://localhost:1234/nested.json#foo\","
                         "\"$defs\":{\"A\":{\"$id\":\"nested.json\","
                         "\"$defs\":{\"B\":{\"$anchor\":\"foo\",\"type\":\"integer\"}}}}}";
    jdac_ref_set_localpath(NULL);
    assert_int_equal(validate_text(schema, "1"), JDAC_ERR_JSON_NOT_FOUND);
    assert_int_equal(validate_text(schema, "\"a\""), JDAC_ERR_JSON_NOT_FOUND);
}

// Validation does not print the store node table to stdout.
static void test_store_no_node_table_on_stdout(void **state)
{
    (void)state;
    FILE *capture = tmpfile();
    assert_non_null(capture);
    fflush(stdout);
    int saved_stdout = dup(STDOUT_FILENO);
    assert_true(saved_stdout >= 0);
    assert_true(dup2(fileno(capture), STDOUT_FILENO) >= 0);

    int err = validate_text("{\"$id\":\"x://h/root.json\",\"$anchor\":\"marker\","
                            "\"$ref\":\"x://h/other.json\"}",
                            "1");

    fflush(stdout);
    dup2(saved_stdout, STDOUT_FILENO);
    close(saved_stdout);

    char out[4096] = "";
    rewind(capture);
    size_t n = fread(out, 1, sizeof(out) - 1, capture);
    out[n] = '\0';
    fclose(capture);

    assert_int_equal(err, JDAC_ERR_JSON_NOT_FOUND); // no localpath, so no file is loaded
    assert_null(strstr(out, "JSONPtr"));
    assert_null(strstr(out, "marker"));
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
        cmocka_unit_test(test_ref_cycle),
        cmocka_unit_test(test_ref_chain_length),
        cmocka_unit_test(test_ref_cycle_variants),
        cmocka_unit_test(test_ref_recursive_schema),
        cmocka_unit_test(test_ref_file_needs_localpath),
        cmocka_unit_test(test_ref_file_with_root_id),
        cmocka_unit_test(test_ref_to_root_id_path),
        cmocka_unit_test(test_ref_file_inside_localpath),
        cmocka_unit_test(test_ref_file_dotdot),
        cmocka_unit_test(test_ref_set_localpath_length),
        cmocka_unit_test(test_ref_file_path_length),
        cmocka_unit_test(test_ref_file_path_segments),
        cmocka_unit_test(test_ref_to_root_id_cycle),
        cmocka_unit_test(test_ref_to_root_id_fragment),
        cmocka_unit_test(test_ref_to_relative_id_is_not_resolved),
        cmocka_unit_test(test_store_no_node_table_on_stdout),
    };
    // clang-format on

    return cmocka_run_group_tests(tests, NULL, NULL);
}
