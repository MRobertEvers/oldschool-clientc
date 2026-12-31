#ifndef V4_INTERFACE_CLIENT_COMPONENTS_H
#define V4_INTERFACE_CLIENT_COMPONENTS_H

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

struct ClientComponentValues
{
    struct RS_Social const* friends;
    struct RS_SessionWelcome const* welcome;
    char const* report_name; /* the name, as it is typed */
    bool caret_visible;      /* it is seen behind that name just now */
    bool is_staff;
    bool mute_selected;
    bool is_woman; /* which of the two buttons of the design screen is lit */
};

/* An interface with such components was opened since they were last written. */
bool
Interface_HasNewClientComponents(struct Interface const* ui);
void
Interface_WriteClientComponents(
    struct Interface* ui,
    struct ClientComponentValues const* rows);
/* Only the name typed into a report: its caret blinks. */
void
Interface_WriteReportName(
    struct Interface* ui,
    struct ClientComponentValues const* rows);
/* The cache's code for a component that the client itself fills. 0: none. */
int
Interface_GetClientCode(
    struct Interface const* ui,
    int32_t node);

/* What a button of the cache changes at once, as the server will say too: a varp, that it turns on
 * and off (`target` -1) or sets to `target`. False: none. */
struct ButtonVarp
{
    int varp;
    int target;
};

/* The varp that a 2004 button changes at once, before the server confirms it: on and off
 * (`target` -1), or to `target`. False: none. */
bool
Interface_FindButtonVarp(
    struct Interface const* ui,
    int32_t node,
    bool toggles,
    struct ButtonVarp* varp);

#endif
