#include <stdio.h>
#include <string.h>
#include <json-c/json.h>
#include "../include/jsoncdaccord.h"
#include "../include/jdac_internal.h"
#include "../include/jdac_optional.h"

char localpath[256] = {0};

int jdac_ref_set_localpath(const char *_localpath)
{
    strcpy(localpath, _localpath);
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
    if (!rootnode)
        return JDAC_ERR_VALID;

    // if there is a rootnode id, compare it to the ref
    const char *path_ref = _jdac_uri_get_path(refstr);
    const char *path_id = _jdac_uri_get_path(rootnode->id);

    if (!path_ref)
        return JDAC_ERR_VALID;

    json_object *jref_node = _jdac_output_create_and_append_node(joutput_node, "$ref");

    if (!path_id) {
        char filepath[512];
        snprintf(filepath, sizeof(filepath) - 1, "%s.%s", localpath, path_ref);
        printf("filepath is %s\n", filepath);
        json_object *jschemafromfile = json_object_from_file(filepath);
        if (!jschemafromfile) {
            _jdac_output_apply_result(jref_node, JDAC_ERR_JSON_NOT_FOUND);
            return JDAC_ERR_JSON_NOT_FOUND;
        }
        int err = _jdac_ref_validate(jobj, jschemafromfile, jref_node);
        _jdac_output_apply_result(jref_node, err);
        json_object_put(jschemafromfile);
        return err;
    }

    if (strcmp(path_ref, path_id) != 0 && strlen(localpath) > 0) {
        printf("yep\n");
        char filepath[512];
        snprintf(filepath, sizeof(filepath) - 1, "%s.%s", localpath, path_ref);
        printf("filepath is %s\n", filepath);
        json_object *jschemafromfile = json_object_from_file(filepath);
        if (!jschemafromfile) {
            _jdac_output_apply_result(jref_node, JDAC_ERR_JSON_NOT_FOUND);
            return JDAC_ERR_JSON_NOT_FOUND;
        }
        int err = _jdac_ref_validate(jobj, jschemafromfile, jref_node);
        _jdac_output_apply_result(jref_node, err);
        json_object_put(jschemafromfile);
        return err;
    } else if (strcmp(path_ref, path_id) == 0) {
        int err = _jdac_ref_validate(jobj, rootnode->json_schema_ptr, jref_node);
        _jdac_output_apply_result(jref_node, err);
        return err;
    }

    _jdac_output_apply_result(jref_node, JDAC_ERR_VALID);
    return JDAC_ERR_VALID;
}
