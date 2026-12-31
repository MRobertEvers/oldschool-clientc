#ifndef V4_CHAT_REPORT_H
#define V4_CHAT_REPORT_H

/*
 * "Report abuse" of 2004: what is typed into its screen, for the client writes that itself. Who is
 * reported, and whether he is to be silenced, which only the staff can ask for.
 */
#include <stdbool.h>

struct LibToriRS_Input;

enum
{
    REPORT_NAME_MAX = 12
};

struct Report
{
    char name[REPORT_NAME_MAX + 1];
    bool mute_selected;
};

/* The report screen was opened. `name`: who said the reported line; "": the player types it. */
void
Report_Open(
    struct Report* report,
    char const* name);
/* Keys of this frame while the report screen is open. True: the name changed. */
bool
Report_HandleKeys(
    struct Report* report,
    struct LibToriRS_Input const* input);

#endif
