# Native item resolver (pickup notices)

The existing Switch 1.0.0 pickup hook emits local item code, confirmed quantity and an experimental icon ID candidate. The candidate reads desktop DS1 parameter-layout offsets (Goods 0x2c, Weapon 0xba, Protector 0xa2/0xa4, Accessory 0x22) via the existing native lookup routines; offsets and texture resolver still need Switch validation. Gender-dependent armor candidates are rejected when the two IDs differ. No guest writes are added.

The Android resolver accepts local exported artwork from a user's own game, not bundled copyrighted textures. In the DSRNative data folder create item_resources/:

- icons/40000000_500.png (category in eight-digit hexadecimal, raw item ID in decimal)
- items.tsv (optional UTF-8, full packed ID hexadecimal, English name, Portuguese name, verified icon ID; tab-separated)
- by_icon/123.png (optional decimal icon ID, requires a matching catalog row; a mismatched runtime candidate is rejected)

Names without a catalog entry use existing fallbacks. Exact item PNGs work without a candidate. An unknown icon uses a generated fallback glyph. PNG files and names load on a single worker, with a 128-entry cache; dominant color comes from alpha-weighted RGB buckets, and drives the background, border and readable text tint. No artwork is extracted automatically yet. Native texture/DRB and FMG lookup still require investigation and real-game verification.

## Localized FMG support and fallback diagnostics

Optional: place unpacked DS1R version-1 name tables in `item_resources/fmg/<game-language>/goods.fmg`, `weapon.fmg`, `protector.fmg`, or `accessory.fmg`. These are read by ID on the background resolver; invalid or unsupported tables are ignored. The game language, rather than device language, selects names. This reader is experimental and does not unpack the original dvdbnd archives. `ItemResolver` log lines show the packed item ID, icon candidate and whether local resources were resolved. Goods 380 is confirmed by an in-game screenshot as Entulho/Rubbish; its fallback is a distinct rubble glyph, not original artwork.

## Automatic game resource lookup

GameItemArchive reads the active game directory, indexes Switch little-endian BHD5/BDT entries, loads only requested assets and supports DFLT DCX, the documented Switch BND3 variants, DRB sprite regions, PC-sized Virtuos TPF headers and DDS BC1/2/3 icon regions. It decodes only the requested rectangle. Original icon resolution is attempted automatically before exported PNG fallback. Unsupported variants fail closed; actual archive layouts, name paths, native icon candidates and texture encodings still require on-device validation. No game resources are included in the APK. References: https://nx-native.com/games/dark-souls-remastered ; https://github.com/JKAnderson/DRB-Icon-Appender ; https://github.com/soulsmods/SoulsFormatsNEXT .

### Icon parser compatibility pass

Icon lookup now accepts either validated TEXI record stride (8 or 16 bytes), permits padded sprite records, normalizes texture names, searches numbered TPF paths present in the archive index, and supports uncompressed RGB(A) DDS in addition to BC1/2/3. Logs distinguish missing icon ID, missing DRB region, unavailable atlas, and matched-but-unsupported texture. The name resolver was not changed. Actual Switch atlas bytes and native icon IDs still need gameplay validation.

## Switch executable investigation: native getter and resource names

The Ghidra decompilation of Switch main (image base 0x7100000000) shows that the native item popup at main+0x510f28 calls main+0x511248 with the packed ID, and passes the result to the icon component. The getter returns the item icon ID, including armor selection from GameDataMan; failure returns 0xffffffff. The resolver now calls that getter on the pickup thread with the exact build guard and an armor data check. At main+0x58668c the game formats menutexture:/%s.tpf using 17 resource names at main+0x1b28548, stride 0x28. The bridge reads the relocated, bounded UTF-16 strings and exports them through JNI. Android probes archive paths for these actual resource basenames before legacy numbered guesses. The actual mapping of the virtual menutexture mount into BHD paths and original pixel extraction still require on-device validation; no native renderer calls or writes were added. The FMG name resolver is unchanged, and the notice uses a fixed dark palette instead of dominant-color extraction.
