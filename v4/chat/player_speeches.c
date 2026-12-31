#include "chat/player_speeches.h"

#include "mem/torirs_mem.h"

#include <assert.h>
#include <stddef.h>

void
PlayerSpeeches_Free(struct PlayerSpeeches* s)
{
    assert(s);
    ToriMem_Free(ToriMem_Session(), s->items);
    *s = (struct PlayerSpeeches){ 0 };
}

void
PlayerSpeeches_Clear(struct PlayerSpeeches* s)
{
    assert(s);
    s->count = 0;
}

void
PlayerSpeeches_AddSpeech(
    struct PlayerSpeeches* s,
    struct PlayerSpeech const* speech)
{
    assert(s);
    assert(speech);
    if( s->count == s->capacity )
    {
        s->capacity = s->capacity ? s->capacity * 2 : 8;
        s->items =
            ToriMem_Realloc(ToriMem_Session(), s->items, (size_t)s->capacity * sizeof(*s->items));
        assert(s->items);
    }
    s->items[s->count++] = *speech;
}
