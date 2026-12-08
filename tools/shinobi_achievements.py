#!/usr/bin/env python3
"""The game's achievements for Station-Z (docs/STATIONZ.md): every achievement the game can unlock, its texts in
English, Spanish and Brazilian Portuguese, and its Steam icons.

Sources, all read here and written to private/ (game text never enters the repository):
  * the game's AchievementBank (globalscene bundle): AchievementID -> Steam api name (30 entries);
  * the game's string tables Achievements_{en,es,pt-BR} and "Achievements Shared Data" (AchievementName<i> /
    AchievementDescription<i>; index 0 is the all-trophies one);
  * Steam's public achievements page of app 2361770 (api name, English name, icon hashes): matched to the game's
    tables by English name. Download it first:
      curl -sL -A 'Mozilla/5.0' 'https://steamcommunity.com/stats/2361770/achievements?l=english' -o <steam.html>

The bank's DASH_UNLOCKED has no Steam entry and no text in the game: its texts follow the game's own name of the move
(Dash / Carrera / Investida). ALL_ACHIEVEMENTS (index 0, "unlocked all trophies") is not in the bank: the runtime
unlocks it once every other one is (games/shinobi/achievements.cpp).

  private/venv_unity/bin/python tools/shinobi_achievements.py <steam.html> [out.json]
  private/venv_unity/bin/python tools/shinobi_achievements.py --icons [out.json]
Default out: private/shinobi/stationz/achievements.json, and achievements.tsv next to it (what the runtime reads:
id, language, title, text, image URL, one line each). tools/build_apk.sh packs the .tsv into the APK.
--icons: every achievement's image downloaded to icons/<id>.jpg next to the list (the centre square, 256 px, JPEG):
the APK carries them and the launcher copies them to the phone (AchievementIconCache), for Station-Z and the notice.
"""
import glob
import json
import os
import re
import sys

import UnityPy

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SWITCH = os.path.join(ROOT, "private/shinobi/extract/romfs/Data/StreamingAssets/aa/Switch")
CDN = "https://cdn.akamai.steamstatic.com/steamcommunity/public/images/apps/2361770/"
# Steam's own art of the game, for the two achievements Steam has no icon for.
GAME_ICON = "https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/2361770/library_600x900.jpg"
LANGS = {"en": "english(en)", "es": "spanish(es)", "pt": "portuguese(brazil)(pt-br)"}
TABLE = {"en": "Achievements_en", "es": "Achievements_es", "pt": "Achievements_pt-BR"}
DASH = {
    "en": ("Dash", "Unlocked the Dash."),
    "es": ("Carrera", "Has desbloqueado la Carrera."),
    "pt": ("Investida", "Desbloqueou a Investida."),
}


def steam_list(path):
    s = open(path, encoding="utf-8").read()
    out = {}
    for m in re.finditer(r'\{\\"internal_key\\":\d+,.*?\\"groupid\\":\d+\}', s):
        o = json.loads(m.group(0).replace('\\"', '"').replace("\\\\", "\\"))
        out[o["api_name"]] = o
    return out


def unity_tables():
    files = [glob.glob(os.path.join(SWITCH, "localization-string-tables-%s_assets_all.bundle" % v))[0]
             for v in LANGS.values()]
    files.append(os.path.join(SWITCH, "localization-assets-shared_assets_all.bundle"))
    tables, shared = {}, None
    for o in UnityPy.load(*files).objects:
        if o.type.name != "MonoBehaviour":
            continue
        t = o.read_typetree()
        name = t.get("m_Name", "")
        for lang, tn in TABLE.items():
            if name == tn:
                tables[lang] = {e["m_Id"]: e["m_Localized"] for e in t["m_TableData"]}
        if name == "Achievements Shared Data":
            shared = {e["m_Key"]: e["m_Id"] for e in t["m_Entries"]}
    return tables, shared


def bank():
    env = UnityPy.load(glob.glob(os.path.join(SWITCH, "globalscene_scenes_all_*.bundle"))[0])
    for o in env.objects:
        if o.type.name != "MonoBehaviour":
            continue
        t = o.read_typetree()
        if t.get("m_Name") == "AchievementBank" and "AssetList" in t:
            return [(e["ID"], e["Asset"]["SteamAchievementIdentifierID"]) for e in t["AssetList"]]
    raise SystemExit("AchievementBank not found")


def icons(out_path):
    import io
    import urllib.request
    from PIL import Image
    data = json.load(open(out_path, encoding="utf-8"))
    folder = os.path.join(os.path.dirname(out_path), "icons")
    os.makedirs(folder, exist_ok=True)
    fetched = {}
    for e in data["conquistas"]:
        dst = os.path.join(folder, e["id"] + ".jpg")
        if os.path.isfile(dst):
            continue
        url = e["imagem"]
        if url not in fetched:
            req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
            fetched[url] = urllib.request.urlopen(req, timeout=30).read()
        im = Image.open(io.BytesIO(fetched[url])).convert("RGB")
        side = min(im.size)
        left, top = (im.width - side) // 2, (im.height - side) // 2
        im = im.crop((left, top, left + side, top + side)).resize((256, 256), Image.LANCZOS)
        im.save(dst, "JPEG", quality=90)
    n = len(os.listdir(folder))
    print("%d icons in %s (%d KB)" % (n, folder, sum(os.path.getsize(os.path.join(folder, f)) for f in os.listdir(folder)) // 1024))


def main():
    if sys.argv[1] == "--icons":
        return icons(sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "private/shinobi/stationz/achievements.json"))
    steam = steam_list(sys.argv[1])
    out_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, "private/shinobi/stationz/achievements.json")
    tables, shared = unity_tables()

    def texts(index):
        n, d = shared["AchievementName%d" % index], shared["AchievementDescription%d" % index]
        return {lang: {"titulo": tables[lang][n], "texto": tables[lang].get(d, "")} for lang in LANGS}

    def index_of(english_name):
        for i in range(64):
            key = shared.get("AchievementName%d" % i)
            if key is not None and tables["en"].get(key, "").strip().lower() == english_name.strip().lower():
                return i
        return None

    entries = []
    for aid, api in bank():
        if api in steam:
            s = steam[api]
            i = index_of(s["name"])
            if i is None:
                raise SystemExit("no text for %s (%s)" % (api, s["name"]))
            entries.append({"id": api, "achievement_id": aid, "textos": texts(i),
                            "imagem": CDN + s["icon_achieved"], "imagem_bloqueada": CDN + s["icon_unachieved"]})
        elif api == "DASH_UNLOCKED":
            entries.append({"id": api, "achievement_id": aid,
                            "textos": {k: {"titulo": v[0], "texto": v[1]} for k, v in DASH.items()},
                            "imagem": GAME_ICON, "imagem_bloqueada": GAME_ICON})
        else:
            raise SystemExit("bank entry %s has no Steam entry and no texts" % api)
    entries.append({"id": "ALL_ACHIEVEMENTS", "achievement_id": -1, "textos": texts(0),
                    "imagem": GAME_ICON, "imagem_bloqueada": GAME_ICON})
    os.makedirs(os.path.dirname(out_path), exist_ok=True)
    json.dump({"jogo": "shinobi-art-of-vengeance", "conquistas": entries}, open(out_path, "w", encoding="utf-8"),
              ensure_ascii=False, indent=1)
    with open(os.path.splitext(out_path)[0] + ".tsv", "w", encoding="utf-8") as tsv:
        for e in entries:
            for lang in ("en", "es", "pt"):
                t = e["textos"][lang]
                row = [e["id"], lang, t["titulo"], t["texto"], e["imagem"]]
                tsv.write("\t".join(x.replace("\t", " ").replace("\n", " ") for x in row) + "\n")
    print("%d achievements -> %s (+ .tsv)" % (len(entries), out_path))
    for e in entries:
        print(" ", e["id"], "|", " / ".join(e["textos"][k]["titulo"] for k in ("en", "es", "pt")))


if __name__ == "__main__":
    main()
