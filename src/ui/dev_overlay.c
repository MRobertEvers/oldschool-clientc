#include "ui/dev_overlay.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stdio.h>

/* The chrome's widget slots and display list, made when it first declares a
 * widget or builds a prim (ToriRSChrome_SetStorage), in the UI group. */
static void*
dev_overlay_storage_alloc(size_t bytes, void* user)
{
    return ToriMem_AllocAt((struct ToriMem_Group*)user, bytes, TORIMEM_SITE);
}

static void
dev_overlay_storage_free(void* block, void* user)
{
    ToriMem_Free((struct ToriMem_Group*)user, block);
}

struct DevOverlay*
DevOverlay_Create(void)
{
    /* UI: the developer chrome and its panels' state; DevOverlay_Free
     * releases it. */
    struct DevOverlay* overlay = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*overlay));

    assert(overlay);
    ToriRSChrome_SetStorage(
        &overlay->ui, dev_overlay_storage_alloc, dev_overlay_storage_free, ToriMem_Ui());
    EditorPreviewCamera_Reset(&overlay->preview_camera);
    return overlay;
}

void
DevOverlay_Free(struct DevOverlay* overlay)
{
    if( !overlay )
        return;
    ToriRSChrome_Free(&overlay->ui);
    ToriMem_Free(ToriMem_Ui(), overlay);
}

void
DevOverlay_FrameTimeText(
    uint32_t mean_us,
    char* out,
    size_t out_size)
{
    assert(out);
    assert(out_size > 0);
    /* Two decimals: the samples are microseconds, and rounding a 3.4 ms
     * frame to "3 ms" throws away the part that moves. */
    if( mean_us > 0 )
        snprintf(
            out,
            out_size,
            "%u.%02u ms",
            (unsigned)(mean_us / 1000u),
            (unsigned)((mean_us % 1000u) / 10u));
    else
        snprintf(out, out_size, "--");
}
