#include "ui/torirs_chrome_faces.h"

#include "ui/uitree_debug_overlay.h"

#include <assert.h>
#include <stddef.h>

struct ToriRSChromeUiFontFile const*
ToriRSChromeFaces_File(int font_slot)
{
    switch( font_slot )
    {
    case TORIRS_CHROME_FONT_UI:
    case TORIRS_CHROME_FONT_UI_SMALL:
        return ToriRSChromeUiFont_File(TORIRS_CHROME_UI_FACE_INTER_REGULAR);
    case TORIRS_CHROME_FONT_UI_BOLD:
        return ToriRSChromeUiFont_File(TORIRS_CHROME_UI_FACE_INTER_SEMIBOLD);
    case TORIRS_CHROME_FONT_UI_MONO:
        return ToriRSChromeUiFont_File(TORIRS_CHROME_UI_FACE_JETBRAINS_MONO);
    case TORIRS_CHROME_FONT_ICON:
        return ToriRSChromeUiFont_File(TORIRS_CHROME_UI_FACE_ICONS);
    default:
        assert(0 && "not a UI font slot");
        return NULL;
    }
}
