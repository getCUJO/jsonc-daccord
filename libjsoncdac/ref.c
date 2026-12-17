#include <stdio.h>
#include <string.h>
#include <json-c/json.h>
#include "../include/jsoncdaccord.h"
#include "../include/jdac_internal.h"
#include "../include/jdac_optional.h"

char localpath[256] = {0};

// Set the folder that $ref may load schema files from. NULL or "" turns file
// loading off, which is the default.
int jdac_ref_set_localpath(const char *_localpath)
{
    if (_localpath == NULL) {
        localpath[0] = '\0';
        return JDAC_ERR_VALID;
    }
    size_t len = strlen(_localpath);
    if (len >= sizeof(localpath)) {
        return JDAC_ERR_WRONG_ARGS;
    }
    memcpy(localpath, _localpath, len + 1);
    return JDAC_ERR_VALID;
}

// The most $ref levels that one validation follows at the same time, so that
// a $ref cycle such as {"$ref":"#/"} ends with an error. A recursive schema
// uses one level for each level of the instance, and json-c parses at most
// 32 levels by default.
#define JDAC_REF_MAX_DEPTH 64

// Like the store list in validate.c, this is shared state: only one thread at
// a time can validate.
static int ref_depth = 0;

static int _jdac_ref_validate(json_object *jobj, json_object *jschema, json_object *jref_node)
{
    if (ref_depth >= JDAC_REF_MAX_DEPTH) {
        return JDAC_ERR_SCHEMA_ERROR;
    }

    ref_depth++;
    int err = _jdac_validate_instance(jobj, jschema, jref_node);
    ref_depth--;
    return err;
}

const char *_jdac_uri_get_path(const char *uri)
{
    const char *ptr = uri;
    char *schemaseparator = strstr(uri, "://");
    if (!schemaseparator) {
        // no schema

    } else {
        // has schema
        ptr = schemaseparator + 3;
        char *path = strstr(ptr, "/");
        if (path)
            return path;
    }
    return NULL;
}

// Return 1 if a "/"-separated path has a ".." segment.
static int _jdac_ref_path_has_dotdot(const char *path)
{
    const char *seg = path;
    while (seg) {
        const char *end = strchr(seg, '/');
        size_t len = end ? (size_t)(end - seg) : strlen(seg);
        if (len == 2 && seg[0] == '.' && seg[1] == '.') {
            return 1;
        }
        seg = end ? end + 1 : NULL;
    }
    return 0;
}

// Load the schema file that the path part of a $ref names, from inside
// localpath. File loading is off until the caller sets localpath. A path
// with a ".." segment is a schema error.
static int _jdac_ref_load_file(const char *path_ref, json_object **jschema_out)
{
    *jschema_out = NULL;
    if (localpath[0] == '\0') {
        return JDAC_ERR_JSON_NOT_FOUND;
    }

    if (_jdac_ref_path_has_dotdot(path_ref)) {
        return JDAC_ERR_SCHEMA_ERROR;
    }

    char filepath[512];
    int len = snprintf(filepath, sizeof(filepath), "%s.%s", localpath, path_ref);
    if (len < 0 || (size_t)len >= sizeof(filepath)) {
        return JDAC_ERR_SCHEMA_ERROR;
    }

    *jschema_out = json_object_from_file(filepath);
    if (!*jschema_out) {
        return JDAC_ERR_JSON_NOT_FOUND;
    }
    return JDAC_ERR_VALID;
}

int _jdac_check_ref(json_object *jobj, json_object *jschema, storage_node *storage_list,
                    json_object *joutput_node)
{
    // #ifdef JDAC_STORE
    json_object *jref = json_object_object_get(jschema, "$ref");

    if (!jref) {
        return JDAC_ERR_VALID;
    }

    const char *refstr = json_object_get_string(jref);
    if (!refstr) {
        return JDAC_ERR_VALID;
    }

    // printf("ref is %s\n", refstr);

    json_object *jschema_from_resolved_uri = _jdac_store_resolve(storage_list, refstr);
    if (jschema_from_resolved_uri) {
        // printf("resolve schema: %s\n", json_object_get_string(jschema_from_resolved_uri));
        json_object *jref_node = _jdac_output_create_and_append_node(joutput_node, "$ref");
        int err = _jdac_ref_validate(jobj, jschema_from_resolved_uri, jref_node);
        _jdac_output_apply_result(jref_node, err);
        return err;
    }

    storage_node *rootnode = _jdac_store_get_root_node(storage_list);
    if (!rootnode) {
        return JDAC_ERR_VALID;
    }

    // if there is a rootnode id, compare it to the ref
    const char *path_ref = _jdac_uri_get_path(refstr);
    const char *path_id = _jdac_uri_get_path(rootnode->id);

    if (!path_ref) {
        return JDAC_ERR_VALID;
    }

    json_object *jref_node = _jdac_output_create_and_append_node(joutput_node, "$ref");

    // a $ref to the path of the root $id is a $ref to the root schema
    if (path_id && strcmp(path_ref, path_id) == 0) {
        int err = _jdac_ref_validate(jobj, rootnode->json_schema_ptr, jref_node);
        _jdac_output_apply_result(jref_node, err);
        return err;
    }

    // a $ref to the path of the root $id with a fragment, such as
    // "<root $id>#/$defs/x", points into the root schema. "#" alone is the root.
    const char *fragment = strchr(path_ref, '#');
    if (path_id && fragment && strlen(path_id) == (size_t)(fragment - path_ref) &&
        strncmp(path_ref, path_id, strlen(path_id)) == 0) {
        json_object *jschema_fragment = rootnode->json_schema_ptr;
        if (fragment[1] != '\0') {
            jschema_fragment = _jdac_store_resolve(storage_list, fragment);
        }
        if (!jschema_fragment) {
            _jdac_output_apply_result(jref_node, JDAC_ERR_JSON_NOT_FOUND);
            return JDAC_ERR_JSON_NOT_FOUND;
        }
        int err = _jdac_ref_validate(jobj, jschema_fragment, jref_node);
        _jdac_output_apply_result(jref_node, err);
        return err;
    }

    // any other path names a file
    json_object *jschemafromfile = NULL;
    int err = _jdac_ref_load_file(path_ref, &jschemafromfile);
    if (err) {
        _jdac_output_apply_result(jref_node, err);
        return err;
    }
    err = _jdac_ref_validate(jobj, jschemafromfile, jref_node);
    _jdac_output_apply_result(jref_node, err);
    json_object_put(jschemafromfile);
    return err;
}
