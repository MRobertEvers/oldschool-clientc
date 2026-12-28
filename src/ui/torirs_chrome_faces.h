#ifndef SRC_UI_TORIRS_CHROME_FACES_H
#define SRC_UI_TORIRS_CHROME_FACES_H

#include "engine/torirs_chrome_ui_fonts_baked.h"

/** The font file an executor draws a TEXT's face from: the bytes the model
 *  measured. `font_slot` is a UI face (enum ToriRSChromeFontSlot). */
struct ToriRSChromeUiFontFile const*
ToriRSChromeFaces_File(int font_slot);

#endif
