"""Physical A/B/A survey handover check for the offline Earth range.

The existing away probe visits the same point twice, at (+4720,+4720)
metres. This origin puts the player in Chiyoda and the destination in
Ikebukuro. No network, external controls, or new map assets are needed.
"""
from __future__ import annotations

import re
import time

from streamworld_fringe_analyze import RAY

SETTINGS = ("EarthRange=1","EarthLatitude=35.6883","EarthLongitude=139.7582")
SURVEY = re.compile(r"SWPROP Earth survey=(\w+) buildings=(\d+) props=(\d+) fars=(\d+)")
LEAVE = re.compile(r"SWPROP Earth leaving=(\d+) entering=(\d+) blocks=(\d+) states=(\d+)")
ACTIVE = re.compile(r"SWPROP Earth active=(\d+) props=(\d+) previous=(\d+) states=(\d+) ground_blocks=(\d+)")
GONE = re.compile(r"SWPROP gone block=[^\n]+own_bodies=(\d+) stuck=(\d+)")
READY = re.compile(r"SWPROP ready block=[^\n]+ singles=(\d+) fars=(\d+) skipped=\d+ failed=(\d+)")
LEGS = ("departure","return","quick out","quick back")
NAMES = ("AF_PLACE_CHIYODA","AF_PLACE_IKEBUKURO","AF_PLACE_CHIYODA")


DAMAGE = re.compile(r"SWPTEST survey target=(\d+) model=(bd_chiyoda_\w+) survey=(\d+) distance=([\d.]+)")
INDEX_TIME = re.compile(r"SWPROP Earth active=(\d+)[^\n]*? worker_index_ms=([\d.]+) activate_us=([\d.]+)")


def verify_damage(text, legs, result):
    problems = result["problems"]
    hits = list(DAMAGE.finditer(text))
    if len(hits)!=1 or text.count("SWPTEST destroyed id=")!=1 or hits[0].start()>=legs[0]:
        problems.append("expected one controlled Chiyoda building before departure")
        return
    shot = hits[0]
    ident = shot[1]
    first = text[shot.start():legs[0]]
    destroyed = re.search(r"SWPTEST destroyed id="+ident+r" block=(\(-?\d+,-?\d+\)) group=(\d+) flag=(\d+) gr=(\d+)",first)
    event = re.search(r"SWPROP state id="+ident+r" kind=3 .*?seq=([1-9]\d*)",first)
    if (not destroyed or not event or destroyed[3]!="1" or not 80.<=float(shot[4])<=320. or
            not re.search(r"SWPROP fell id="+ident+r" block=",first)):
        problems.append("missing native collapse, destruction flag or persisted event")
        return
    block = destroyed[1]
    damage = dict(id=ident,model=shot[2],survey=int(shot[3]),distance=float(shot[4]),sequence=int(event[1]),block=block)
    result["damage"] = damage
    out = text[legs[0]:legs[1]]
    if not re.search(r"SWPROP gone block="+re.escape(block)+r"[^\n]*own_bodies=0 stuck=0",out):
        problems.append("the original damaged block did not release its bodies")
    # Inspect every activation, including a second completed quick visit.
    # A cancelled read has no native activation and creates no extra replay.
    activation = list(ACTIVE.finditer(text))
    damage["replays"] = []
    damage["away_observations"] = 0
    for i,entry in enumerate(activation):
        stop = activation[i+1].start() if i+1<len(activation) else len(text)
        segment = text[entry.end():stop]
        if entry[1]!=shot[3]:
            if re.search(r"SWPROP replay id="+ident+r" block=",segment):
                problems.append("a second town inherited the damaged building")
            observations = re.findall(r"SWPTEST watch id="+ident+r" st=-1 alive=0 [^\n]*state_destroyed=1\b",segment)
            damage["away_observations"] += len(observations)
            continue
        replay = re.search(r"SWPROP replay id="+ident+r" block="+re.escape(block)+r" destroyed=1 none=([01])([^\r\n]*)",segment)
        if not replay or (replay[1]=="1" and destroyed[4]!="0") or (replay[1]=="0" and
                ("flag=1" not in replay[2] or "ok=1" not in replay[2])):
            problems.append("the returned building was not replayed in its destroyed state")
        else:
            damage["replays"].append(replay[0])
    if damage["replays"]:
        damage["replay"] = damage["replays"][0]
    else:
        problems.append("no destroyed model replay on the original survey")
    if not damage["away_observations"]:
        problems.append("no evidence that the object was gone while its destruction state persisted")
    for step in result["transitions"]:
        if min(step["before"],step["after"])<1:
            problems.append("the destruction ledger was empty at handover")


def analyze_trip(text: str, damage: bool=False) -> dict:
    problems = []
    surveys = [dict(name=m[1],buildings=int(m[2]),props=int(m[3]),fars=int(m[4])) for m in SURVEY.finditer(text)]
    result = dict(surveys=surveys,transitions=[],ground=[],problems=problems)
    result["indexes"] = [dict(survey=int(m[1]),worker_ms=float(m[2]),activation_us=float(m[3]))
                         for m in INDEX_TIME.finditer(text)]
    if "SWPROP Earth prepare failed" in text or "SWPROP Earth: survey transition not completed" in text:
        problems.append("a survey index could not be prepared or activated")
    if [s["name"] for s in surveys[:3]] != list(NAMES):
        problems.append("missing the Chiyoda to Ikebukuro to Chiyoda survey sequence")
    if any(min(item["buildings"],item["props"],item["fars"]) <= 0 for item in surveys):
        problems.append("an empty building or far-model catalogue")
    if len(surveys)>=3 and surveys[0]!=surveys[2]:
        problems.append("the returning catalogue lost models")
    legs = [text.find("SWBATTLE "+leg+" to ") for leg in LEGS]
    end = text.find("SWBATTLE over")
    if min(legs)<0 or sorted([*legs,end])!=[*legs,end]:
        problems.append("the physical departure, return and quick revisit did not complete")
        return result
    commits = list(ACTIVE.finditer(text))
    for departure,arrival in zip(legs[:2],legs[1:3]):
        if not any(departure<event.start()<arrival for event in commits):
            problems.append("missing a completed survey handover")
    # A quick return can cancel a read. If a catalogue actually became
    # active, even for one frame, its predecessor must be fully retired.
    start = legs[0]
    for after in commits:
        before_rows = list(LEAVE.finditer(text,start,after.start()))
        if not before_rows:
            problems.append("a survey was published without retiring its predecessor")
            continue
        before = before_rows[-1]
        gone = list(GONE.finditer(text,before.end(),after.start()))
        transition = dict(source=int(before[1]),destination=int(after[1]),released=len(gone),expected=int(before[3]),
                          previous=int(after[3]),props=int(after[2]),before=int(before[4]),after=int(after[4]),
                          live_blocks=int(after[5]),rapid=after.start()>=legs[2])
        start = after.end()
        result["transitions"].append(transition)
        if before[2]!=after[1] or before[1]==before[2] or min(transition["props"],transition["live_blocks"])<=0:
            problems.append("new survey was not published on the live terrain")
        if len(gone)!=int(before[3]) or any(int(m[1]) or int(m[2]) for m in gone):
            problems.append("native bodies or blocks survived their catalogue")
        if transition["after"]<transition["before"]:
            problems.append("prop state ledger shrank at handover")
    chain = result["transitions"]
    for a,b in zip(chain,chain[1:]):
        if (a["source"],a["destination"],a["previous"],a["props"])!=(b["destination"],b["source"],b["props"],b["previous"]):
            problems.append("the original near/far catalogue did not return")
        if b["before"]<a["after"]:
            problems.append("prop states were reset between surveys")
    if chain and chain[0]["source"]!=chain[-1]["destination"]:
        problems.append("the quick revisit left a stale survey active")
    for i,(start,stop) in enumerate(((0,legs[0]),(legs[0],legs[1]),(legs[1],legs[2]),(end,len(text)))):
        section = text[start:stop]
        rays = list(RAY.finditer(section))
        if not rays:
            problems.append(f"missing floor observation at stage {i}")
            continue
        m = rays[-1]
        sample = dict(x=float(m[1]),z=float(m[2]),ray=float(m[3]),surface=float(m[6]),feet=float(m[9]))
        result["ground"].append(sample)
        if m[4]!="a pool block" or abs(sample["surface"]-sample["ray"])>.12 or abs(sample["feet"]-sample["surface"])>.5:
            problems.append(f"player is not supported by the measured terrain at stage {i}")
        if i==1 and max(abs(sample[k]-4720.) for k in ("x","z"))>100.:
            problems.append("the second measurement is outside the destination block")
        if i<3:
            ready = list(READY.finditer(section))
            if not any(int(v[1]) for v in ready) or not any(int(v[2]) for v in ready) or any(int(v[3]) for v in ready):
                problems.append(f"missing native near or far models at stage {i}")
    if len(result["ground"])==4:
        first = result["ground"][0]
        for home in result["ground"][2:]:
            if max(abs(home[k]-first[k]) for k in ("x","z"))>30.:
                problems.append("player did not return to the original block")
    if damage:
        verify_damage(text,legs,result)
    elif DAMAGE.search(text):
        problems.append("unexpected damage probe in a passive trip")
    return result


def travel(send, read, alive, timeout: float, strike=None) -> dict:
    """Issue status queries only after the loader has published the new catalogue."""
    deadline = time.monotonic()+timeout
    offset = 0

    def wait(pattern):
        nonlocal offset
        while alive() and time.monotonic()<deadline:
            text = read().decode("utf-8","replace")
            found = pattern.search(text,offset)
            if found:
                offset = found.end()
                return found
            failure = re.search(r"SWPTEST (?:survey|request|destroy) refused|SWRUN (?:stop:|refused:)[^\n]*|CRASH unhandled[^\n]*",text[offset:])
            if failure:
                raise RuntimeError(failure[0])
            time.sleep(.2)
        raise RuntimeError(f"survey trip did not observe {pattern.pattern}")

    def status():
        time.sleep(2.)
        send("status")
        wait(RAY)

    wait(SURVEY)
    wait(READY)
    status()
    if strike is not None:
        strike()
        shot = wait(DAMAGE)
        wait(re.compile(r"SWPROP state id="+shot[1]+r" kind=3 [^\n]*seq=[1-9]\d*"))
    send("away")
    for leg in LEGS[:2]:
        wait(re.compile("SWBATTLE "+leg+" to "))
        wait(ACTIVE)
        wait(READY)
        status()
    wait(re.compile("SWBATTLE quick out to "))
    wait(re.compile("SWBATTLE quick back to "))
    wait(re.compile("SWBATTLE over"))
    status()
    if strike is not None:
        text = read().decode("utf-8","replace")
        activation = list(ACTIVE.finditer(text))
        replay = re.compile(r"SWPROP replay id="+shot[1]+r" block=")
        if activation and (activation[-1][1]!=shot[3] or not replay.search(text,activation[-1].end())):
            wait(replay)
    return analyze_trip(read().decode("utf-8","replace"),strike is not None)
