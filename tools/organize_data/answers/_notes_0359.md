Batches 0359-0362 held only unnamed enums (1000 records, no real data).

Least sure decisions:
- Pet enums (e.g. enum 2788 phoenixpet, 2849/2861/2946 skillpet*, 3665 jad_pet, 3856 tob pets, 3938/3939): owning pet objs carry no home here, so I chose `stay`. Alternative: a shared pet file under general/configs.
- Enums used only by structs or other enums with no home (the large namedobj/struct chains): `stay`; they should follow their struct/enum owners once those are filed.
- enum 2630 (single script folder `general`): filed to general/configs/general.enum at medium; alternative stay.
- enum 2767 (dbrow deadman_skull_shop) to minigame_deadman and 3746 (forestry_shop dbrows) to forestry, medium, from one dbrow reference each.
- enum 4298 (ring_of_elements) and 2945 (pack_softclay): stay; one obj reference, no home.
File names follow `<short folder name>.enum`; existing enum files of those folders were not listed.
