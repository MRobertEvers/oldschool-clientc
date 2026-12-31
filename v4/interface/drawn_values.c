#include "interface/drawn_values.h"

#include "ui/uitree_host.h"

void
Interface_NotifyPointerChanged(struct UITreeHost* host)
{
    UITree_HostInputsChanged(host, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_POINTER));
}

void
Interface_NotifyInventoriesChanged(struct UITreeHost* host)
{
    UITree_HostInputsChanged(host, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_INVENTORY));
}

void
Interface_NotifyClientStateChanged(struct UITreeHost* host)
{
    UITree_HostInputsChanged(host, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_CLIENT_STATE));
}

void
Interface_NotifyMiniMapChanged(struct UITreeHost* host)
{
    UITree_HostInputsChanged(host, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_WORLD));
}

void
Interface_NotifySettingsPickersChanged(struct UITreeHost* host)
{
    UITree_HostInputsChanged(host, UITREE_HOST_INPUT_BIT(UITREE_HOST_INPUT_OVERLAYS));
}
