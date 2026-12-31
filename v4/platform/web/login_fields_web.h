#ifndef V4_PLATFORM_WEB_LOGIN_FIELDS_WEB_H
#define V4_PLATFORM_WEB_LOGIN_FIELDS_WEB_H

struct GameCore;
struct PlatformX;

/* Once a frame, after the picture: if the login form has changed, the page moves its own fields
 * over it (login_fields.js), or hides them. */
void
LoginFields_PlaceOverForm(
    struct PlatformX* px,
    struct GameCore* core);

#endif
