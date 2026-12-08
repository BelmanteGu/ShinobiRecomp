# Station-Z: achievements and cloud saves

The port uses the Station-Z SDK (`sdk/android` of the private `BelmanteGu/StationZ` repository): the `stationz-cloud`
library is copied into `games/shinobi/java/br/com/stationz/cloud` (no Gradle; its manifest entries are merged by hand
into `games/shinobi/AndroidManifest.xml`).

## Achievements

- The game has 30 achievements (`Mist.Achievement.AchievementID`, the `AchievementBank` of the global scene, each with
  its Steam api name). On the Switch, `AchievementAPIInterface.UnlockAchievement` is `mov w0, #1; ret` (main+0x24B0950
  in v262144) and `AchievementManager.InternalUnlockAchievement` is an empty `ret`: the Switch build keeps no
  achievement anywhere. `games/shinobi/achievements.cpp` replaces that entry: the unlock is written with its date to
  `<save>/stationz_conquistas.txt` (inside the cloud save) and `conquistas.json` is written again.
- A 31st, `ALL_ACHIEVEMENTS` (the game's own "unlocked all trophies" text), unlocks once every other one has.
- Texts: the game's own string tables (`Achievements_en`, `_es`, `_pt-BR`); `DASH_UNLOCKED` has no text in the game
  nor a Steam entry, its texts use the game's name of the move (Dash / Carrera / Investida). The list is written in
  the phone's language (`persist.sys.locale`: pt, es, else English).
- Images: Steam's public icons of app 2361770 (`https://cdn.akamai.steamstatic.com/steamcommunity/public/images/apps/2361770/<hash>.jpg`);
  the two with no Steam icon use the game's Steam library art.
- `tools/shinobi_achievements.py <steam page>` builds `private/shinobi/stationz/achievements.{json,tsv}` from the dump
  and Steam's public achievements page; `--icons` downloads every image to `private/shinobi/stationz/icons/<id>.jpg`
  (centre square, 256 px). `tools/build_apk.sh` packs both into the APK (`assets/stationz/`): the runtime reads the
  list from the APK (`plat::read_apk_asset`), the data folder's copy is only the PC's.
- Icons on the phone: the launcher (`AchievementIconCache`, when it opens) puts each one in
  `Android/data/<package>/files/conquistas/icons/<id>.jpg`, copied from the APK (no network needed), downloaded only
  when the APK has none; a file there is kept. `conquistas.json` names it as `imagem_local` (absolute path): the
  library's `AchievementIcons` hands these files to the Station-Z app at each sync, and the in-game notice draws them.
- In-game notice: `GameActivity` (a `NativeActivity` subclass, the manifest's game activity) adds a transparent window
  that never takes focus or touches, with `AchievementToast` (the card of the SDK's `GUIA-VISUAL-CONQUISTAS.md`, the
  same class as CastlevaniaRecomp's). It polls `nativeAchievementPoll` (`game_activity_jni.cpp`) every 150 ms; each
  unlock queues `id \t title \t text \t image \t 1 for ALL_ACHIEVEMENTS`. Checked on the Galaxy A32 (2026-12-07).
- Test without playing: `echo FIRST_ZONE_COMPLETE > <data folder>/stationz_test` (ids, space separated) unlocks as the
  game would (date, json, notice) and the file is deleted. Undo with `: > <save>/stationz_conquistas.txt`.
- `conquistas.json` goes to `Documents/Stationz/shinobi-art-of-vengeance/` (all-files access) and to
  `Android/data/<package>/files/conquistas/` (the manifest's `ACHIEVEMENTS_DIR` takes the first that exists).

## Cloud saves

- The save lives in `Android/data/io.github.belmantegu.shinobirecomp/files/save` (`save_root()` in hle_fs.cpp), the
  same whatever data folder is picked: `SAVE_DIR` is `external:save`. A save in `<data folder>/user/save` from before
  is copied there once.
- Play opens `StationCloudGate` first; when it restored a cloud save, the launcher adds the achievements of the backup
  the library made (`StationCloud.lastBackup`) to the restored ones, the earliest date of each kept.
- In the portal: package `io.github.belmantegu.shinobirecomp`, "Save na nuvem" on, the APK's signature
  (`keytool -printcert -jarfile <apk> | grep SHA256`; the build signs with the PC's `~/.android/debug.keystore`, so another
  key means another fingerprint to register). Until then the library logs "jogo não liberado no Station-Z (pacote ou
  assinatura)" and the game opens normally.
