Batches 0347-0350 are all dbrows of the sailing_* name family (boats, charting, docks, seas, combat facilities, customisation).
Decision: all go to the existing `sailing` folder, file `configs/<dbtable>.dbrow` (one file per table, e.g. sailing_boat_hull.dbrow). Alternative: fewer files per theme (boat.dbrow, charting.dbrow, dock.dbrow); a reconciliation pass may merge tables.
Least sure:
- sailing_boat_mast_intro (0348/0347): only quest_pandemonium script names it, so filed to quests/quest_pandemonium; alternative sailing.
- sailing_boat_skiff_trim_wooden: single script folder is pandemonium but the skiff is a general boat, so kept in sailing.
- sailing_boat_will_anne and sailing_dock_the_pandemonium / port_sarim: quest ship and ports, but sailing scripts dominate (2-3 vs 1), kept in sailing.
- sailing_charting_drink_crate_prying_times: filed to quests/quest_pryingtimes (only prying times script); alternative sailing.
- Whether dbrows with only dbrow refs in sailing (stats rows) should follow their parent in a boat-specific file.
