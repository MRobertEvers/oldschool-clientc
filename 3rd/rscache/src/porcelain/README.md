# src/porcelain — load-and-decode conveniences

In git's terms the rest of rscache is plumbing: containers (`dat1disk`,
`dat2disk`, archives, file lists) hand out bytes, and decoders
(`src/datatypes/`, `src/forms/`) turn bytes into records. Porcelain is the thin
layer that does both in one call: give it an open cache and an id, get a
decoded record back.

| Function | Header |
|---|---|
| `RSCache_PorcelainModelNewFromCache` | `porcelain_model.h` |
| `RSCache_PorcelainDat2FrameNewFromCache` | `porcelain_anim.h` |
| `RSCache_PorcelainDat2FramemapNewFromCache` | `porcelain_anim.h` |
| `RSCache_PorcelainDat2AnimMayaNewFromCache` | `porcelain_anim.h` |
| `RSCache_PorcelainMapTerrainNewFromCache` | `porcelain_map.h` |
| `RSCache_PorcelainMapLocsNewFromCache` | `porcelain_map.h` |

Rules:

- **dat2 only today.** Every function takes a `struct RSCache_Dat2Disk*`.
- **Optional.** The application decides what to load and how (its own I/O,
  streaming, a server pack, a JS5 client). It may ignore porcelain entirely
  and call the plumbing with bytes it loaded itself; everything porcelain calls
  is public (`RSCache_Dat2DiskArchiveNewLoad`, `RSCache_*NewDecode*`,
  `RSCache_MapDat2ArchiveId`, `RSCache_MapDat2Payload`, ...).
- **One direction.** Porcelain includes plumbing; plumbing never includes
  porcelain. `make -C 3rd/rscache check-forms` fails on a `porcelain/` include
  from anywhere under `src/` except `src/porcelain/` itself.
- **No logic of its own.** A body is load, decode, free. If a porcelain
  function needs a file-static helper of a datatype, expose that helper as
  plumbing in the datatype's header rather than copying it here.
