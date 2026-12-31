#ifndef V4_INTERFACE_CLIENT_NODES_H
#define V4_INTERFACE_CLIENT_NODES_H

/*
 * A part of Interface: the nodes in which the client itself draws over all interfaces. What is in
 * them is in no component: the walk over the tree asks for it (struct UITreeHost), and
 * interface/drawn_values.h says when it is another.
 *
 * Each is added once to a new tree. A later one is drawn over an earlier one, so the menu is the
 * last.
 */
#include <stdbool.h>

struct Interface;

/* The mark of the last click; for a finger it is another mark. */
void
Interface_AddClickMarkNode(
    struct Interface* ui,
    bool by_finger);
/* The two windows of "All settings" (settingspickers/). It has no fonts yet. */
void
Interface_AddSettingsPickersNode(struct Interface* ui);
/* `font`: the cache's. */
void
Interface_AddMenuNode(
    struct Interface* ui,
    int font);

/* Scene's numbers. v3 measures the words in those windows with them. */
struct SettingsPickersFonts
{
    int small;
    int menu;
    int body;
};
void
Interface_SetSettingsPickersFonts(
    struct Interface* ui,
    struct SettingsPickersFonts fonts);
struct SettingsPickersFonts
Interface_GetSettingsPickersFonts(struct Interface const* ui);

#endif
