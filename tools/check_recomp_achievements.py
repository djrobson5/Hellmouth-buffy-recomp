"""Checks tools/recomp-achievements.json, the copy of the list RecompLauncher hosts for Recomp Achievements, against the game.

    python3 -I tools/check_recomp_achievements.py

Prints PASS or FAIL for each check and exits 1 on a FAIL. It reads only two files of this repository: the list and src/common/game_info.cpp,
whose `.achievements` are what the game sends as events (the id of each is the event's name) and whose `.recomp_achievements_id` is the
list's `game`.
"""
import json
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
POINTS = {5, 10, 25, 50}
TYPES = {"progression", "win", "missable"}  # or none
failed = False


def check(ok, what, detail=""):
    global failed
    print(("PASS  " if ok else "FAIL  ") + what + (("  " + detail) if detail and not ok else ""))
    failed = failed or not ok


def string_end(text, at):
    """The index after the string literal that starts at text[at] == '"'."""
    at += 1
    while text[at] != '"':
        at += 2 if text[at] == "\\" else 1
    return at + 1


def unescape(literal):
    """the text of a C string literal's inside (only the escapes game_info.cpp uses)"""
    return re.sub(r'\\(.)', lambda m: {"n": "\n", "t": "\t"}.get(m.group(1), m.group(1)), literal)


def game_info(path):
    """(the entries of `.achievements` in order, each its strings [id, title, description] with adjacent literals joined,
    `.recomp_achievements_id`, the version after the last space of `.version`, and each entry's points: the number after its strings, or
    None) of src/common/game_info.cpp"""
    with open(path, encoding="utf-8") as f:
        text = f.read()
    start = text.index(".achievements = {") + len(".achievements = ")
    entries, depth, at, last_string_end, points = [], 0, start, None, []
    while True:
        c = text[at]
        if c == '"':
            end = string_end(text, at)
            if depth == 2:
                s = unescape(text[at + 1:end - 1])
                if last_string_end is not None and text[last_string_end:at].strip() == "":
                    entries[-1][-1] += s  # "a" "b" is one string
                else:
                    entries[-1].append(s)
                last_string_end = end
            at = end
            continue
        if c == "/" and text.startswith("//", at):  # a comment (it may hold braces and quotes)
            at = text.index("\n", at)
            continue
        if not c.isspace():
            last_string_end = None
        if c == "{":
            depth += 1
            if depth == 2:
                entries.append([])
                points.append(None)
        if depth == 2 and c.isdigit() and not text[at - 1].isalnum():  # the entry's points
            end = at
            while text[end].isdigit():
                end += 1
            points[-1] = int(text[at:end])
            at = end
            continue
        depth -= c == "}"
        at += 1
        if depth == 0:
            break
    match = re.search(r'\.recomp_achievements_id\s*=\s*"([^"]*)"', text)
    version = re.search(r'\.version\s*=\s*"([^"]*)"', text)
    return entries, match.group(1) if match else None, version.group(1).split(" ")[-1] if version else None, points


def version_tuple(v):
    return tuple(int(x) for x in v.split("."))


entries, game, version, game_points = game_info(os.path.join(ROOT, "src", "common", "game_info.cpp"))
ids = [e[0] for e in entries]
with open(os.path.join(ROOT, "tools", "recomp-achievements.json"), encoding="utf-8") as f:
    data = json.load(f)
achievements = data["achievements"]
events = [a.get("event") for a in achievements]
numbers = [a.get("id") for a in achievements]

check(len(ids) > 0 and len(set(ids)) == len(ids), "game_info.cpp lists %d achievements, each id once" % len(ids))
check(data.get("format") == 1 and data.get("source") == "events" and data.get("console") == "xbox",
      "the list is format 1, an events list for the xbox", "format %r source %r console %r" % (data.get("format"), data.get("source"), data.get("console")))
check(game is not None and data.get("game") == game, "the list's game is GameInfo::recomp_achievements_id (%s)" % game,
      "the list says %r" % data.get("game"))
check(sorted(numbers) == list(range(1, len(achievements) + 1)), "the list's ids are 1 to %d, each once" % len(achievements),
      "ids: %s" % numbers)
check(len(set(events)) == len(events) and None not in events, "each achievement has an event, each once")
check(set(events) == set(ids), "the events are the ids of game_info.cpp's achievements, exactly",
      "only in the list: %s; only in the game: %s" % (sorted(set(events) - set(ids)), sorted(set(ids) - set(events))))
check(events == ids, "and in the same order")
bad = [a.get("id") for a in achievements if a.get("points") not in POINTS]
check(not bad, "every achievement is worth 5, 10, 25 or 50 points", "ids %s" % bad)
bad = [a.get("id") for a in achievements if a.get("type") is not None and a.get("type") not in TYPES]
check(not bad, "every type is progression, win, missable or left out", "ids %s" % bad)
bad = [a.get("id") for a in achievements if not a.get("title") or not a.get("description")]
check(not bad, "every achievement has a title and a description", "ids %s" % bad)

by_id = {e[0]: e for e in entries}
bad = [a.get("id") for a in achievements if a.get("event") in by_id and len(by_id[a["event"]]) >= 3
       and (by_id[a["event"]][1], by_id[a["event"]][2]) != (a.get("title"), a.get("description"))]
bad += [a.get("id") for a in achievements if a.get("event") in by_id and len(by_id[a["event"]]) < 3]
check(not bad, "every title and description is the game's own (game_info.cpp)", "ids %s" % bad)
by_points = dict(zip(ids, game_points))
bad = [a.get("id") for a in achievements if a.get("event") in by_points and by_points[a["event"]] != a.get("points")]
check(not bad, "every achievement's points in game_info.cpp (the in-game menu shows them) are the list's", "ids %s" % bad)
versions = data.get("versions", "")
m = re.fullmatch(r">=\s*(\d+(?:\.\d+)*)", versions or "")
check(version is not None and m is not None and version_tuple(m.group(1)) <= version_tuple(version),
      "the list's versions (%s) take the game's version (%s)" % (versions, version),
      "it must be \">=X.Y.Z\" with X.Y.Z no later than the game's version")

sys.exit(1 if failed else 0)
