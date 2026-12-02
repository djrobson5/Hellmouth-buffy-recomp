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


def game_info(path):
    """(the ids in `.achievements`, in order, and `.recomp_achievements_id`) of src/common/game_info.cpp"""
    with open(path, encoding="utf-8") as f:
        text = f.read()
    start = text.index(".achievements = {") + len(".achievements = ")
    ids, depth, at = [], 0, start
    while True:
        c = text[at]
        if c == '"':
            end = string_end(text, at)
            if depth == 2 and text[at - 1] == "{":  # the first string of an entry is its id
                ids.append(text[at + 1:end - 1])
            at = end
            continue
        if c == "/" and text.startswith("//", at):  # a comment (it may hold braces and quotes)
            at = text.index("\n", at)
            continue
        depth += c == "{"
        depth -= c == "}"
        at += 1
        if depth == 0:
            break
    match = re.search(r'\.recomp_achievements_id\s*=\s*"([^"]*)"', text)
    return ids, match.group(1) if match else None


ids, game = game_info(os.path.join(ROOT, "src", "common", "game_info.cpp"))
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

sys.exit(1 if failed else 0)
