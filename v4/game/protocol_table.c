#include "game/protocol_table.h"

#include "net/rev/gameproto_revisions.h"
#include "revision/revision.h"

#include <assert.h>
#include <stddef.h>

struct GameProtoRevTable const*
GameCore_FindProtocolTable(struct Revision const* r)
{
    struct GameProtoRevTable const* table;

    assert(r);
    table = r->protocol[0] ? GameProtoRev_ByName(r->protocol) : NULL;
    if( table && r->manifest.client_version > 0 )
        GameProtoRev_SetClientVersion(table, r->manifest.client_version);
    return table;
}

int
GameCore_FindTransportKind(struct Revision const* r)
{
    struct GameProtoRevTable const* const table = GameCore_FindProtocolTable(r);

    return table ? table->transport_kind : -1;
}
