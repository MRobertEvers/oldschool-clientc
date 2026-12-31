#!/bin/sh
# Pinned OSRS Wiki sources for the thieving port: the pickpocket table (slice
# D11), the stall table, and the pages the 2026-12-02 stun/pouch/stall pass used
# (docs/rsprox-analysis/thieving_pickpocket.md).
set -e
cd "$(dirname "$0")"
fetch() {
  if curl -sfL -A 'osrs-content port (contact: repo owner)' \
      "https://oldschool.runescape.wiki/w/$1?action=raw" -o "$2"; then
    echo "$2 $(wc -c < "$2") bytes"
  else
    echo "$2 MISSING"; rm -f "$2"
  fi
}
fetch Thieving Thieving.wiki
fetch Coin_pouch Coin_pouch.wiki
fetch 'Stun_(status)' Stun_status.wiki
fetch Silver_stall Silver_stall.wiki
fetch Fur_stall Fur_stall.wiki
fetch Spice_stall Spice_stall.wiki
fetch Gem_stall Gem_stall.wiki
fetch Silk_stall Silk_stall.wiki
fetch 'Pirate_(Thieving)' Pirate_Thieving.wiki
