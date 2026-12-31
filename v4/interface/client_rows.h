#ifndef V4_INTERFACE_CLIENT_ROWS_H
#define V4_INTERFACE_CLIENT_ROWS_H

/*
 * A part of Interface: THE ROWS THAT THE CLIENT ITSELF WRITES in an interface of 2004. The cache
 * says with a number which component shows what (v3's enum RS_ClientCodeId): the names of the
 * friends, how long ago the last login was, the name that is typed into a report.
 *
 * They are written when what they show is another, or when an interface with such rows has come:
 * whoever knows of the first asks for it, the second is found here.
 */
#include <stdbool.h>
#include <stdint.h>

struct Interface;
struct RS_SessionWelcome;
struct RS_Social;

struct ClientRows
{
    struct RS_Social const* friends;
    struct RS_SessionWelcome const* welcome;
    char const* reported; /* the name, as it is typed */
    bool caret;           /* it is seen behind that name just now */
    bool is_staff;
    bool silences;
    bool is_woman; /* which of the two buttons of the design screen is lit */
};

/* An interface that has such rows has come since they were written last. */
bool
Interface_HasNewClientRows(struct Interface const* ui);
void
Interface_WriteClientRows(
    struct Interface* ui,
    struct ClientRows const* rows);
/* The name in a report alone: its caret blinks. */
void
Interface_WriteReported(
    struct Interface* ui,
    struct ClientRows const* rows);
/* What the cache says of a component; 0: nothing. */
int
Interface_ClientCode(
    struct Interface const* ui,
    int32_t node);

/* What a button of the cache changes at once, as the server will say too: a varp, that it turns on
 * and off (`target` -1) or sets to `target`. False: none. */
struct ButtonVarp
{
    int varp;
    int target;
};
bool
Interface_FindButtonVarp(
    struct Interface const* ui,
    int32_t node,
    bool toggles,
    struct ButtonVarp* varp);

#endif
