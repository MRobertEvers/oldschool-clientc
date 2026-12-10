#ifndef SRC_TORIRSSERVER_TORIRS_SERVER_DEBUG_JSON_H
#define SRC_TORIRSSERVER_TORIRS_SERVER_DEBUG_JSON_H

/*
 * The JSON the script debugger's DAP link needs, and no more.
 *
 * DAP messages are small nested objects (`arguments.source.path`,
 * `arguments.breakpoints[i].line`), which src/net/flat_json.h deliberately
 * does not read. This is a one-pass tokenizer into a flat node array plus a
 * growable writer. Not a general JSON library: numbers are read as int64
 * (DAP has no fractional fields the debugger reads), and a document over
 * TORIRSSERVER_DJSON_NODES_MAX nodes fails to parse rather than allocating.
 */

#include <stddef.h>
#include <stdint.h>

enum
{
    TORIRSSERVER_DJSON_NODES_MAX = 4096,
};

enum ToriRSServerDJsonKind
{
    DJSON_NULL = 0,
    DJSON_FALSE,
    DJSON_TRUE,
    DJSON_NUMBER,
    DJSON_STRING,
    DJSON_ARRAY,
    DJSON_OBJECT,
};

struct ToriRSServerDJsonNode
{
    enum ToriRSServerDJsonKind kind;
    /** STRING: byte range of the raw (still escaped) text, quotes excluded.
     *  For an object member, the KEY is the node immediately before its value. */
    int32_t start;
    int32_t length;
    /** ARRAY / OBJECT: child count (an object counts key and value nodes). */
    int32_t children;
    /** Index of the node after this one's whole subtree. */
    int32_t next;
    int64_t number;
};

struct ToriRSServerDJson
{
    const char* text;
    size_t text_len;
    struct ToriRSServerDJsonNode nodes[TORIRSSERVER_DJSON_NODES_MAX];
    int32_t count;
};

/** 1 when `text` is one well-formed JSON value. Node 0 is the root. */
int
ToriRSServer_DJsonParse(
    struct ToriRSServerDJson* doc,
    const char* text,
    size_t len);

/** The value of `key` in object node `object`, or -1. */
int
ToriRSServer_DJsonGet(
    const struct ToriRSServerDJson* doc,
    int object,
    const char* key);

/** Follow a dotted path from `node` ("arguments.source.path"); a number
 *  steps into an array ("body.breakpoints.0.line"). */
int
ToriRSServer_DJsonPath(
    const struct ToriRSServerDJson* doc,
    int node,
    const char* path);

/** The `index`th element of array node `array`, or -1. */
int
ToriRSServer_DJsonAt(
    const struct ToriRSServerDJson* doc,
    int array,
    int index);

/** Element count of an array node; 0 for anything else or -1. */
int
ToriRSServer_DJsonLength(
    const struct ToriRSServerDJson* doc,
    int array);

/** The node's number, or `fallback` when it is absent (-1) or not a number. */
int64_t
ToriRSServer_DJsonInt(
    const struct ToriRSServerDJson* doc,
    int node,
    int64_t fallback);

/** 1 for `true`; `fallback` when absent or not a boolean. */
int
ToriRSServer_DJsonBool(
    const struct ToriRSServerDJson* doc,
    int node,
    int fallback);

/** Unescape a string node into `out` (always NUL-terminated). Returns 1 when
 *  the node is a string that fit; 0 otherwise, leaving `out` empty. */
int
ToriRSServer_DJsonString(
    const struct ToriRSServerDJson* doc,
    int node,
    char* out,
    size_t cap);

/* ------------------------------------------------------------------ */
/* Writer                                                              */
/* ------------------------------------------------------------------ */

struct ToriRSServerDJsonOut
{
    char* data;
    size_t len;
    size_t cap;
    /** Per nesting level: 1 when a comma is due before the next item. */
    uint8_t comma[64];
    int depth;
};

void ToriRSServer_DJsonOutInit(struct ToriRSServerDJsonOut* out);
void ToriRSServer_DJsonOutFree(struct ToriRSServerDJsonOut* out);
void ToriRSServer_DJsonOutReset(struct ToriRSServerDJsonOut* out);

/** `key` may be NULL inside an array. */
void ToriRSServer_DJsonObjBegin(struct ToriRSServerDJsonOut* out, const char* key);
void ToriRSServer_DJsonObjEnd(struct ToriRSServerDJsonOut* out);
void ToriRSServer_DJsonArrBegin(struct ToriRSServerDJsonOut* out, const char* key);
void ToriRSServer_DJsonArrEnd(struct ToriRSServerDJsonOut* out);
void ToriRSServer_DJsonStr(struct ToriRSServerDJsonOut* out, const char* key, const char* value);
void ToriRSServer_DJsonNum(struct ToriRSServerDJsonOut* out, const char* key, int64_t value);
void ToriRSServer_DJsonBoolOut(struct ToriRSServerDJsonOut* out, const char* key, int value);
/** Splice an already-encoded value (an echoed sub-document). */
void ToriRSServer_DJsonRaw(struct ToriRSServerDJsonOut* out, const char* key, const char* json, size_t len);

#endif
