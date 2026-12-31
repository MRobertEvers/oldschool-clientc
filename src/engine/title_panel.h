#ifndef TORIRS_TITLE_PANEL_H
#define TORIRS_TITLE_PANEL_H

struct ToriRS_Sprite;

/**
 * revconfig `format=` value selecting the composite below.
 *
 * A format rather than a section of its own, because `format=` is already how
 * a [sprite:] section says which decoder its bytes want (pix8, pix32); this is
 * one more, and it reuses the whole by-name sprite path unchanged.
 */
#define TORIRS_TITLE_PANEL_FORMAT "jpeg_panel"

/** revconfig `format=` value selecting ToriRS_TitleWidePanelFromPng. */
#define TORIRS_TITLE_WIDE_PANEL_FORMAT "png_wide_panel"

/**
 * The title screen's backdrop, assembled from the half-panel the cache stores.
 *
 * Both eras keep half a screen -- 383x503, and 225's 395x532 -- and build the
 * rest by mirroring it: Client-TS's loadTitleBackground blits the image and
 * its hflip, and the deob blits at titleX and titleX+382. The halves share
 * their seam column, which is why 383 doubles to 765 rather than 766; the
 * panel is (2w - 1) x h of whatever half the cache stores.
 *
 * Client-TS additionally cuts nine PixMaps out of the result because it
 * redraws only the login box each frame and leaves the other eight alone. This
 * client's emit retention gate decides that for itself, so one sprite is
 * enough and eight tiles would only be eight more things to keep in step.
 *
 * Returns NULL when the bytes are not a JPEG this decoder reads. The caller
 * owns the sprite.
 */
struct ToriRS_Sprite*
ToriRS_TitlePanelFromJpeg(
    void const* data,
    int data_size);

/**
 * The wide title backdrop, `titlewide.png`: the same half-and-mirror, at the
 * width the half itself states (545x671 at rev 241, so 1089x671), for a
 * canvas wider than the 765 frame.
 *
 * The deob loads it on the first title load (client.method1991, gated on
 * Statics.field870) and draws it in place of title.jpg -- the two title.jpg
 * halves become 1x1 blanks -- centred on the whole canvas at y 0, the mirror
 * at the half's width less one: the same shared seam column. Jagex's phone app
 * draws the same picture (green braziers, the stone face behind the logo).
 *
 * Returns NULL when the bytes are not a PNG this decoder reads. The caller
 * owns the sprite.
 */
struct ToriRS_Sprite*
ToriRS_TitleWidePanelFromPng(
    void const* data,
    int data_size);

#endif /* TORIRS_TITLE_PANEL_H */
