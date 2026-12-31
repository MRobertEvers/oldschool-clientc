#ifndef V4_GAME_TITLE_FIRE_H
#define V4_GAME_TITLE_FIRE_H

/* The two fires of the title: v3's simulation (engine/title_flames.h), over two strips of the
 * picture behind them. They burn while the title is open. Included by game/ alone. */
struct GameCore;
struct ToriRS_Sprite;
struct ToriRS_SpriteFrame;

/* `behind`: the title's background; `runes`: symbols in the flames, NULL for none. Both are read
 * at once. */
void
GameCore_CreateTitleFire(
    struct GameCore* core,
    struct ToriRS_SpriteFrame const* behind,
    struct ToriRS_Sprite const* runes);
void
GameCore_FreeTitleFire(struct GameCore* core); /* none is fine */
/* 20 ms. */
void
GameCore_StepTitleFire(struct GameCore* core);

#endif
