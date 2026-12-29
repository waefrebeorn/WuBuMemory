#define _POSIX_C_SOURCE 200809L
#include "api.h"
#include "json.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures = 0;

#define CHECK(cond, name) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s\n", name); \
        failures++; \
    } \
} while (0)

static json_value *call(server_t *srv, const char *method, const char *target,
                        const char *body, int *status)
{
    api_request_t req;
    memset(&req, 0, sizeof(req));
    req.method = method;
    req.target = target;
    req.body = body ? body : "";
    req.body_len = body ? strlen(body) : 0;
    api_response_t res;
    api_response_init(&res);
    api_handle(srv, &req, &res);
    *status = res.status;
    char *err = NULL;
    json_value *parsed = json_parse(res.body.data ? res.body.data : "", res.body.len, &err);
    free(err);
    api_response_free(&res);
    return parsed;
}

static void test_health(server_t *srv)
{
    int status = 0;
    json_value *v = call(srv, "GET", "/health", NULL, &status);
    CHECK(status == 200, "health status 200");
    CHECK(json_is_string(json_obj_get(v, "status"), "ok"), "health status ok");
    CHECK(json_is_string(json_obj_get(v, "service"), "wubumemory"), "health service");
    json_free(v);
}

static void test_document_lifecycle(server_t *srv)
{
    int status = 0;
    json_value *v = call(srv, "POST", "/ns/demo/document",
                         "{\"content\":\"The capital of France is Paris. Alice loves coffee.\","
                         "\"metadata\":{\"source\":\"test\"},\"taskType\":\"memory\"}", &status);
    CHECK(status == 200, "ingest 200");
    const char *id = json_obj_get_str(v, "id", NULL);
    CHECK(id != NULL, "ingest returns id");
    CHECK(json_obj_get(v, "status") != NULL, "ingest returns status");
    CHECK(json_obj_get(v, "dreamingStatus") != NULL, "ingest returns dreamingStatus");
    char idbuf[128];
    snprintf(idbuf, sizeof(idbuf), "%s", id ? id : "");
    json_free(v);

    char path[256];
    snprintf(path, sizeof(path), "/ns/demo/document/%s", idbuf);
    v = call(srv, "GET", path, NULL, &status);
    CHECK(status == 200, "get document 200");
    CHECK(json_is_string(json_obj_get(v, "status"), "done"), "get document done");
    json_free(v);

    v = call(srv, "POST", "/ns/demo/search",
             "{\"query\":\"capital of France\",\"searchMode\":\"hybrid\"}", &status);
    CHECK(status == 200, "search 200");
    json_value *results = json_obj_get(v, "results");
    CHECK(results && results->type == JSON_ARRAY && results->u.array.len >= 1, "search returns result");
    CHECK(json_obj_get(v, "searchTime") && json_obj_get(v, "searchTime")->type == JSON_NUMBER,
          "search has searchTime");
    json_free(v);

    v = call(srv, "PATCH", path, "{\"content\":\"The capital of France is Paris. Alice loves tea.\"}", &status);
    CHECK(status == 200, "patch document 200");
    json_free(v);

    v = call(srv, "DELETE", path, NULL, &status);
    CHECK(status == 200, "delete document 200");
    json_free(v);
}

static void test_profile_buckets(server_t *srv)
{
    int status = 0;
    json_value *v = call(srv, "POST", "/ns/demo/profile", "{}", &status);
    CHECK(status == 200, "profile 200");
    CHECK(json_obj_get(v, "profile") != NULL, "profile present");
    json_free(v);

    v = call(srv, "PUT", "/ns/demo/profile/buckets",
             "{\"buckets\":[{\"name\":\"work\",\"description\":\"work stuff\",\"filter\":{\"group\":\"work\"}}]}",
             &status);
    CHECK(status == 200, "put buckets 200");
    json_free(v);

    v = call(srv, "GET", "/ns/demo/profile/buckets", NULL, &status);
    CHECK(status == 200, "get buckets 200");
    json_value *buckets = json_obj_get(v, "buckets");
    CHECK(buckets && buckets->type == JSON_ARRAY && buckets->u.array.len == 1, "bucket stored");
    json_free(v);

    v = call(srv, "DELETE", "/ns/demo/profile/buckets", "{\"buckets\":[{\"name\":\"work\"}]}", &status);
    CHECK(status == 200, "delete buckets 200");
    json_free(v);
}

static void test_list_graph_batch(server_t *srv)
{
    int status = 0;
    json_value *v = call(srv, "POST", "/ns/batch/document/batch",
                         "{\"documents\":[{\"content\":\"one alpha\"},{\"content\":\"two beta\"}]}", &status);
    CHECK(status == 200, "batch ingest 200");
    CHECK(json_obj_get_num(v, "count", 0) == 2, "batch count 2");
    json_free(v);

    v = call(srv, "POST", "/ns/batch/list/documents", "{}", &status);
    CHECK(status == 200, "list documents 200");
    json_value *docs = json_obj_get(v, "documents");
    CHECK(docs && docs->type == JSON_ARRAY && docs->u.array.len >= 2, "list has documents");
    json_free(v);

    v = call(srv, "POST", "/ns/batch/graph?limit=100", "{}", &status);
    CHECK(status == 200, "graph 200");
    CHECK(json_obj_get(v, "nodes") && json_obj_get(v, "nodes")->type == JSON_ARRAY, "graph nodes");
    CHECK(json_obj_get(v, "edges") && json_obj_get(v, "edges")->type == JSON_ARRAY, "graph edges");
    json_free(v);
}

static void test_errors(server_t *srv)
{
    int status = 0;
    json_value *v = call(srv, "GET", "/no/such/route", NULL, &status);
    CHECK(status == 404, "unknown route 404");
    json_free(v);
    v = call(srv, "POST", "/ns/errors/document", "{}", &status);
    CHECK(status == 422, "missing content 422");
    json_free(v);
    v = call(srv, "POST", "/ns/errors/document", "{bad json", &status);
    CHECK(status == 400, "invalid json 400");
    json_free(v);
    v = call(srv, "GET", "/ns/errors/document/nope", NULL, &status);
    CHECK(status == 404, "missing document 404");
    json_free(v);
}

int main(void)
{
    server_t *srv = server_new();
    if (!srv) {
        fprintf(stderr, "server_new failed\n");
        return 1;
    }
    test_health(srv);
    test_document_lifecycle(srv);
    test_profile_buckets(srv);
    test_list_graph_batch(srv);
    test_errors(srv);
    server_free(srv);
    if (failures) {
        fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    printf("test_core: ok\n");
    return 0;
}
