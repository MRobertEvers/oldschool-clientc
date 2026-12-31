# Notes, batches 0427-0430 (all structs)

Every record is an unnamed `struct_N` with no placement; the only evidence is `used_by`.

- Structs used only by unnamed enums, other structs, or dbrows/params whose homes are not given: `stay`. This covers about 18 `reward_*` dbrow structs (1116-1135 and similar), `leagues_*`, `league_relic_*` and `deadmanskull_interface_tab_attune` users. If a reconciliation pass finds homes for those dbrows (a rewards or leagues feature), the structs should follow them. Alternative: propose a folder, but I could not confirm the feature.
- Structs used by `collection_mailbox_source@interface_collection` went to `interface_collection` (`configs/collection_mailbox.struct`). They are medium confidence: the same structs are also used by other unnamed enums (enum_2103, enum_2106), and the file name is my own choice because the folder has no struct file yet. The alternative file is `collection.struct`.
- struct_1083 (hiscores) and struct_1107 (chrome) follow their single script folder; file names `hiscores.struct` and `chrome.struct` are new.
- struct_1239 (used by a param) stays.
