#include <stdio.h>
#include <string.h>
#include <json-c/json.h>
#include "../include/jsoncdaccord.h"
#include "../include/jdac_internal.h"
#include "../include/jdac_optional.h"

static int _jdac_store_append(storage_node **head, storage_node *ref)
{
    storage_node *new_node = malloc(sizeof(storage_node));
    if (new_node == NULL) {
        fprintf(stderr, "Error: malloc failed\n");
        return JDAC_ERR_GENERAL_ERROR;
    }
    memcpy(new_node, ref, sizeof(storage_node));
    new_node->next = *head;
    *head = new_node;
    return JDAC_ERR_VALID;
}

void _jdac_store_free(storage_node **head)
{
    while (*head) {
        // if ((*head)->is_root==1 && (*head)->json_instance_ptr!=NULL)
        //     json_object_put((*head)->json_instance_ptr);
        storage_node *el = *head;
        *head = (*head)->next;
        free(el);
    }
    *head = NULL;
}

// Copy the string value of key into dst. A value that does not fit is a schema
// error: a truncated value could match the wrong node in _jdac_store_resolve().
// A value that is not a string is not an identifier (for example a property
// named "$id"), so it is skipped.
static int _jdac_store_copy_keyword(char *dst, size_t dstsize, json_object *jschema,
                                    const char *key)
{
    json_object *jval = json_object_object_get(jschema, key);
    if (!jval || !json_object_is_type(jval, json_type_string)) {
        return JDAC_ERR_VALID;
    }

    if ((size_t)json_object_get_string_len(jval) >= dstsize) {
        return JDAC_ERR_SCHEMA_ERROR;
    }

    memcpy(dst, json_object_get_string(jval), (size_t)json_object_get_string_len(jval) + 1);
    return JDAC_ERR_VALID;
}

int _jdac_store_traverse_json(storage_node **head, json_object *jschema, const char *pathbuffer)
{
    char pathbuf[sizeof(((storage_node *)0)->JSONPtrURI)];
    storage_node node = {0};
    int len;
    int err;

    if (pathbuffer == NULL) {
        len = snprintf(pathbuf, sizeof(pathbuf), "#/");
        node.is_root = 1;
    } else {
        len = snprintf(pathbuf, sizeof(pathbuf), "%s", pathbuffer);
        node.is_root = 0;
    }
    if (len < 0 || (size_t)len >= sizeof(pathbuf)) {
        return JDAC_ERR_SCHEMA_ERROR;
    }
    node.json_instance_ptr = jschema;

    err = _jdac_store_copy_keyword(node.id, sizeof(node.id), jschema, "$id");
    if (err) {
        return err;
    }
    err = _jdac_store_copy_keyword(node.anchor, sizeof(node.anchor), jschema, "$anchor");
    if (err) {
        return err;
    }
    err = _jdac_store_copy_keyword(node.dynamicAnchor, sizeof(node.dynamicAnchor), jschema,
                                   "$dynamicAnchor");
    if (err) {
        return err;
    }

    memcpy(node.JSONPtrURI, pathbuf, (size_t)len + 1);
    node.json_schema_ptr = jschema;
    err = _jdac_store_append(head, &node);
    if (err) {
        return err;
    }

    json_object_object_foreach(jschema, jkey, jval)
    {
        if (json_object_is_type(jval, json_type_object)) {

            if (strcmp(jkey, "const") == 0) {
                continue;
            }

            if (pathbuffer == NULL) {
                len = snprintf(pathbuf, sizeof(pathbuf), "#/%s", jkey);
            } else {
                len = snprintf(pathbuf, sizeof(pathbuf), "%s/%s", pathbuffer, jkey);
            }
            if (len < 0 || (size_t)len >= sizeof(pathbuf)) {
                return JDAC_ERR_SCHEMA_ERROR;
            }

            err = _jdac_store_traverse_json(head, jval, pathbuf);
            if (err) {
                return err;
            }
        }
    }
    return JDAC_ERR_VALID;
}

void _jdac_store_print(storage_node *head)
{
    storage_node *list = head;
    // printf("%-*s %-*s %-*s %-*s\n", 32, "JSONPtr", 16, "anchor", 16, "dynamicAnchor", 32, "id");
    while (list) {
        // printf("%-*s %-*s %-*s %-*s\n", 32, list->JSONPtrURI, 16, list->anchor, 16,
        // list->dynamicAnchor, 32, list->id);
        list = list->next;
    }
}

storage_node *_jdac_store_get_root_node(storage_node *head)
{
    // spool to start of list
    storage_node *list = head;
    printf("%-*s %-*s %-*s %-*s\n", 32, "JSONPtr", 16, "anchor", 16, "dynamicAnchor", 32, "id");
    while (list) {
        printf("%-*s %-*s %-*s %-*s\n", 32, list->JSONPtrURI, 16, list->anchor, 16,
               list->dynamicAnchor, 32, list->id);
        if (list->next == NULL)
            return list;
        list = list->next;
    }
    return NULL;
}

json_object *_jdac_store_resolve(storage_node *list, const char *uri)
{
    while (list) {
        if (strcmp(list->id, uri) == 0)
            return list->json_instance_ptr;
        if (strcmp(list->JSONPtrURI, uri) == 0)
            return list->json_instance_ptr;
        list = list->next;
    }

    return NULL;
}