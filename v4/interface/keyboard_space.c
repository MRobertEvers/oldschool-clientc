#include "interface/keyboard_space.h"

#include "ui/uitree_layout.h"

void
KeyboardSpace_SetHeight(int height)
{
    UITree_LayoutSetSafeBottomInset(height);
}

int
KeyboardSpace_GetTopEdge(void)
{
    return UITree_LayoutSafeBottomEdge();
}

bool
KeyboardSpace_SetLift(int rows)
{
    return UITree_LayoutSetPanY(rows);
}
