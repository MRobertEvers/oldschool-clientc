#ifndef V4_GAME_TITLE_FIRE_H
#define V4_GAME_TITLE_FIRE_H

/* The two fires of the title: v3's simulation (engine/title_flames.h), over two strips of the
 * picture behind them. They burn while the title is open. Included by game/ alone. */
struct GameCore;
struct ToriRS_Sprite;
struct ToriRS_SpriteFrame;

/* `behind`: the title's picture; `runes`: what goes up in them now and then, NULL: nothing. Both
 * are read here and now. */
void
GameCore_LightTitleFire(
    struct GameCore* core,
    struct ToriRS_SpriteFrame const* behind,
    struct ToriRS_Sprite const* runes);
void
GameCore_PutOutTitleFire(struct GameCore* core); /* none is fine */
/* 20 ms. */
void
GameCore_StepTitleFire(struct GameCore* core);

#endif
