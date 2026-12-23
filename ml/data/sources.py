"""Clip lists and split rules. Metadata only, no audio is read here."""
import csv, glob, hashlib, json, os, re, urllib.parse

DS = os.environ.get("CRY_DATASETS", "C:/Users/Administrator/bca182-tools/datasets").rstrip("/") + "/"

def one(pat):
    return glob.glob(DS + pat, recursive=True)[0]

# FSD50K clips labelled Crying_and_sobbing (or naming a baby), sorted by title/description/tags.
# Baby cries (positive class). Heavily processed, adult and unclear-age clips are not here.
FSD_CRY = """391181 259606 259608 71193 259610 102431 346663 151081 393769 425002 151085 143919 34874 179773 162880
197718 80477 80478 80479 80480 80481 80482 371303 389774 179392 179393 398548 86240 240372 58178 387403 387405 107351
18276 386923 386924 18284 18291 46963 46964 402814 335233 33670 33671 33672 33673 402835 14265 14268 13800 13803 13802
211528 47874 332162 351770 59578 59579 154834 180180 50665 50666 22694""".split()
# Adult crying: a hard non-baby-cry confuser.
FSD_ADULT_CRY = """246309 319019 319537 196156 180314 180315 336538 238250 99499 9428 113364 242911 326882 368388 154427
154428 27451 254869 343976 364481 344030 157163 69155 408621 257711 172738 272093 359154""".split()
# Left out: mixed/processed baby sounds, children of unclear age, babble that turns into crying, baby toys/voices with unclear content.
FSD_EXCLUDE = """259609 194753 390658 254473 254474 254475 254476 254477 254478 390156 26147 245300 390256 179403 179411 263
168723 168729 136480 393010 250679 23880 237419 343411 351629 351631 351634 14269 243661 45523 344039 202730 39920 207860
326883 9429 387463 100219 142644 240186 264842 207451 156098 79598 41328 217172 22693 146926 59586 251941 189843 407587
408740 402729 404142 425776 59453 59454 59455 59457 419421 244456 271601 271602 25276 232107""".split()

# confuser type -> FSD50K labels (first match wins) and how many clips to take
GROUPS = [
    ("scream_shout", {"Screaming", "Yell", "Shout"}, 160),
    ("laughter", {"Laughter", "Giggle", "Chuckle_and_chortle"}, 160),
    ("child_speech", {"Child_speech_and_kid_speaking"}, 160),
    ("singing", {"Singing", "Female_singing", "Male_singing"}, 160),
    ("cat", {"Meow", "Cat"}, 140),
    ("dog", {"Bark", "Dog"}, 80),
    ("bird", {"Bird", "Chirp_and_tweet", "Gull_and_seagull", "Chicken_and_rooster", "Crow"}, 90),
    ("alarm_phone", {"Siren", "Ringtone", "Telephone", "Doorbell", "Alarm", "Bicycle_bell", "Vehicle_horn_and_car_horn_and_honking"}, 150),
    ("speech", {"Female_speech_and_woman_speaking", "Male_speech_and_man_speaking", "Conversation", "Chatter", "Whispering", "Speech_synthesizer"}, 160),
    ("household", {"Water_tap_and_faucet", "Dishes_and_pots_and_pans", "Cutlery_and_silverware", "Microwave_oven", "Mechanical_fan",
                   "Toilet_flush", "Frying_(food)", "Door", "Squeak", "Drawer_open_or_close", "Typing", "Computer_keyboard", "Drill", "Power_tool",
                   "Sliding_door", "Boiling", "Tick-tock", "Cough", "Sneeze", "Walk_and_footsteps", "Zipper_(clothing)"}, 300),
    ("music", {"Music"}, 340),
]
ESC_GROUP = {"crying_baby": "cry", "cat": "cat", "dog": "dog", "laughing": "laughter", "siren": "alarm_phone", "clock_alarm": "alarm_phone",
             "church_bells": "alarm_phone", "car_horn": "alarm_phone", "rooster": "bird", "crow": "bird", "chirping_birds": "bird", "hen": "bird",
             "sheep": "animal", "cow": "animal", "pig": "animal", "frog": "animal", "insects": "animal", "crickets": "animal"}
HOUSE = {"vacuum_cleaner", "washing_machine", "door_wood_knock", "door_wood_creaks", "mouse_click", "keyboard_typing", "clock_tick",
         "glass_breaking", "toilet_flush", "pouring_water", "water_drops", "can_opening", "brushing_teeth", "coughing", "sneezing",
         "snoring", "breathing", "footsteps", "drinking_sipping", "clapping"}
BABY = re.compile(r"\b(bab(y|ies)|infant|newborn|toddler|crying|cries|weep|sobb?ing|bebe|b[ée]b[ée])", re.I)

def h01(key):
    return int(hashlib.sha256(("bca182-p1-split-v1|" + key).encode()).hexdigest()[:12], 16) / 16 ** 12

def lic(url):
    p = [x for x in url.split("/") if x]
    return {"zero": "CC0 1.0", "by": "CC BY", "by-nc": "CC BY-NC", "sampling+": "CC Sampling+"}[p[-2]] + ("" if p[-2] == "zero" else " " + p[-1])

def esc_attr():
    """ESC-50 clip -> (Freesound uploader, licence), from its LICENSE file"""
    out = {}
    for l in open(one("esc50/**/LICENSE"), encoding="utf8"):
        m = re.match(r"- \[(\S+)\.ogg\].*/people/(.+?)/sounds/.*\[([^\]]+)\]\s*$", l)
        if m: out[m[1]] = (urllib.parse.unquote(m[2]), m[3])
    return out

def fsd_meta():
    gt, info = {}, {}
    for w in ("dev", "eval"):
        for r in csv.DictReader(open(one("fsd50k/**/%s.csv" % w), encoding="utf8")):
            gt[r["fname"]] = (w, set(r["labels"].split(",")))
        info.update(json.load(open(one("fsd50k/**/%s_clips_info_FSD50K.json" % w), encoding="utf8")))
    return gt, info

def fsd_select():
    """[(id, dev/eval, confuser or 'cry', uploader, licence)] - deterministic."""
    gt, info = fsd_meta()
    esc_ids = {r["src_file"] for r in csv.DictReader(open(one("esc50/**/meta/esc50.csv")))}
    out, skip = [], set(FSD_CRY) | set(FSD_ADULT_CRY) | set(FSD_EXCLUDE)
    for g, ids in (("cry", FSD_CRY), ("adult_cry", FSD_ADULT_CRY)):
        for i in ids:
            if i not in esc_ids:  # the ESC-50 copy of the same recording is used instead
                out.append((i, gt[i][0], g, info[i]["uploader"], lic(info[i]["license"])))
    order = sorted(gt, key=lambda i: h01("pick" + i))
    used, per_up = set(), {}
    for g, labels, n in GROUPS:
        k = 0
        for i in order:
            if k >= n: break
            if i in skip or i in used or i in esc_ids or not (gt[i][1] & labels) or "Crying_and_sobbing" in gt[i][1]: continue
            x = info[i]
            if BABY.search(x["title"] + " " + " ".join(x["tags"]) + " " + x["description"]): continue
            if per_up.get((g, x["uploader"]), 0) >= 4: continue
            per_up[(g, x["uploader"])] = per_up.get((g, x["uploader"]), 0) + 1
            used.add(i); k += 1
            out.append((i, gt[i][0], g, x["uploader"], lic(x["license"])))
    return out
