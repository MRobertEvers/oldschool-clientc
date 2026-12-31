/* The packets that wait for a map: their zones are known, and their bytes are kept. */
#include "maploading/map_loading.h"
#include "mem/torirs_mem.h"

#include <assert.h>
#include <string.h>

static uint8_t*
packet_bytes_at(
    struct MapLoading const* m,
    int at)
{
    return m->packet_bytes + (size_t)at * m->packet_size;
}

static bool
is_in_window(
    struct MapWindow const* window,
    struct MapPacketTarget const* place)
{
    int const x = place->zone_x - window->base_x;
    int const z = place->zone_z - window->base_z;

    return x >= 0 && z >= 0 && x < window->side && z < window->side;
}

bool
MapLoading_HasDeferredPacket(
    struct MapLoading const* m,
    int view,
    int zone_x,
    int zone_z)
{
    assert(m);
    for( int i = 0; i < m->packet_count; i++ )
        if( m->packets[i].view == view && m->packets[i].zone_x == zone_x &&
            m->packets[i].zone_z == zone_z )
            return true;
    return false;
}

void
MapLoading_DeferPacket(
    struct MapLoading* m,
    struct MapPacketTarget const* place,
    void const* packet)
{
    assert(m);
    assert(place);
    assert(packet);
    assert(place->view >= 0);
    assert(place->view < MAP_VIEWS_MAX);
    assert(m->views[place->view].is_requested);
    if( !is_in_window(&m->views[place->view].requested, place) )
        return;
    if( m->packet_count == m->packet_cap )
    {
        m->packet_cap = m->packet_cap ? m->packet_cap * 2 : 64;
        m->packets = ToriMem_Realloc(
            ToriMem_Scene(), m->packets, (size_t)m->packet_cap * sizeof(*m->packets));
        assert(m->packets);
        m->packet_bytes = ToriMem_Realloc(
            ToriMem_Scene(), m->packet_bytes, (size_t)m->packet_cap * m->packet_size);
        assert(m->packet_bytes);
    }
    m->packets[m->packet_count] = *place;
    memcpy(packet_bytes_at(m, m->packet_count), packet, m->packet_size);
    m->packet_count++;
}

static void
move_packet(
    struct MapLoading* m,
    int from,
    int to)
{
    if( from == to )
        return;
    m->packets[to] = m->packets[from];
    memcpy(packet_bytes_at(m, to), packet_bytes_at(m, from), m->packet_size);
}

static void
free_if_empty(struct MapLoading* m)
{
    if( m->packet_count > 0 )
        return;
    ToriMem_Free(ToriMem_Scene(), m->packets);
    ToriMem_Free(ToriMem_Scene(), m->packet_bytes);
    m->packets = NULL;
    m->packet_bytes = NULL;
    m->packet_cap = 0;
}

void
MapLoading_DropOutsidePackets(
    struct MapLoading* m,
    int view)
{
    struct MapView const* const v = &m->views[view];
    int count = 0;

    for( int i = 0; i < m->packet_count; i++ )
        if( m->packets[i].view != view || (v->is_requested && !m->packets[i].is_for_this_map_only &&
                                           is_in_window(&v->requested, &m->packets[i])) )
            move_packet(m, i, count++);
    m->packet_count = count;
    free_if_empty(m);
}

bool
MapLoading_TakeDeferredPacket(
    struct MapLoading* m,
    int view,
    struct MapPacket* packet)
{
    assert(m);
    assert(packet);
    assert(!m->views[view].is_requested);
    while( packet->next < m->packet_count && m->packets[packet->next].view != view )
        packet->next++;
    if( packet->next == m->packet_count )
    {
        MapLoading_DropOutsidePackets(m, view);
        return false;
    }
    packet->cycle = m->packets[packet->next].cycle;
    packet->bytes = packet_bytes_at(m, packet->next);
    packet->next++;
    return true;
}
