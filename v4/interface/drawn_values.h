#ifndef V4_INTERFACE_DRAWN_VALUES_H
#define V4_INTERFACE_DRAWN_VALUES_H

/*
 * A part of Interface: what is drawn and is in no component. While the draw list is made, v3's walk
 * asks for it through struct UITreeHost, and remembers what it has asked for. The list is kept as
 * long as none of these answers has changed: so whoever changes one says so here, there and then.
 */
struct UITreeHost;

/* The menu and its rows, the mark of a click, the item that is held, the words beside the
 * pointer. */
void
Interface_NotifyPointerChanged(struct UITreeHost* host);
/* What is in the inventories, and what of it is armed. */
void
Interface_NotifyInventoriesChanged(struct UITreeHost* host);
/* What the client keeps for itself: the chat and its filters. */
void
Interface_NotifyClientStateChanged(struct UITreeHost* host);
/* The map in the corner, and whether it may be seen. */
void
Interface_NotifyMiniMapChanged(struct UITreeHost* host);
/* The two windows of "All settings". */
void
Interface_NotifySettingsPickersChanged(struct UITreeHost* host);

#endif
