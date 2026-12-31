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
    REPORT_NAME_LETTERS = 12
};

struct Report
{
    char name[REPORT_NAME_LETTERS + 1];
    bool silences;
};

/* `name`: who said the line that is reported; "": it is typed. */
void
Report_Begin(
    struct Report* report,
    char const* name);
/* The frame's keys, while the screen is there. True: the name is another. */
bool
Report_HandleKeys(
    struct Report* report,
    struct LibToriRS_Input const* input);

#endif
