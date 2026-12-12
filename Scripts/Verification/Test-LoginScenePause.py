"""Verify the offline login replay's clock, actual mixer output, and M2 cue order."""

import argparse
import array
import json
import math
import re
import sys
import wave
from pathlib import Path


WRATH_LOOP_MS = 66_667
WRATH_CUES = [(7_000, 14143), (10_533, 14144), (15_067, 14145), (26_233, 14146)]
MARKER = re.compile(r"LOGIN_REPLAY_SCENE: (\w+) ageMs=([0-9.]+)")
CUE = re.compile(r"GLUE_MODEL_CUE: id=(\d+) atMs=([0-9.]+) ageMs=([0-9.]+)")
SOUND = re.compile(r"GLUE_MODEL_SOUND: id=(\d+) duration=([0-9.]+)")
PCM = re.compile(r"startFrame=(\d+) rate=(\d+) remaining=([0-9.]+)")


def cues_in_interval(previous, current):
    """CM2Model processes the elapsed interval in chronological order."""
    return [sound for sound, _ in cue_times_in_interval(previous, current)]


def cue_times_in_interval(previous, current):
    events = []
    for cycle in range(max(0, int(previous // WRATH_LOOP_MS)), int(current // WRATH_LOOP_MS) + 1):
        events.extend((sound, cycle * WRATH_LOOP_MS + stamp) for stamp, sound in WRATH_CUES
                      if previous < cycle * WRATH_LOOP_MS + stamp <= current)
    return events


def current_cues(previous, current):
    """AWowLoginScene's existing First calculation, in M2 table order."""
    return [sound for stamp, sound in WRATH_CUES
            if max(0, math.floor((previous - stamp) / WRATH_LOOP_MS) + 1)
            * WRATH_LOOP_MS + stamp <= current]


def extract_log_sections(log):
    sections = [[]]
    cue_sections = [[]]
    mix_sections = [[]]
    markers = []
    for line in log.splitlines():
        marker = MARKER.search(line)
        if marker:
            action, age = marker.groups()
            markers.append((action, float(age)))
            sections.append([])
            cue_sections.append([])
            mix_sections.append([])
        cue = CUE.search(line)
        if cue:
            cue_sections[-1].append((int(cue[1]), float(cue[2]), float(cue[3])))
        sound = SOUND.search(line)
        if sound:
            sections[-1].append(int(sound[1]))
            pcm = PCM.search(line)
            if pcm:
                mix_sections[-1].append(dict(id=int(sound[1]), duration=float(sound[2]),
                                              frame=int(pcm[1]), rate=int(pcm[2]), remaining=float(pcm[3])))
    return markers, sections, cue_sections, mix_sections


def verify_voice(voice, cue):
    sound, _, age_ms = cue
    assert voice["id"] == sound and voice["rate"] > 0, voice
    start_seconds = voice["frame"] / voice["rate"]
    assert abs(start_seconds - age_ms / 1000.0) <= 1 / voice["rate"] + .000001, (voice, cue)
    assert abs(voice["duration"] - start_seconds - voice["remaining"]) <= .0011, (voice, cue)


def verify_mix(path, rows):
    with wave.open(str(path), "rb") as wav:
        assert wav.getsampwidth() == 2 and wav.getnchannels() == 2, "Expected 16-bit stereo mix"
        rate = wav.getframerate()
        duration = wav.getnframes() / rate
        assert 150 < duration < 180, f"Unexpected recording duration {duration}"

        # The recorder stops on the tick following the last step. Align windows
        # from that end and sample comfortably away from each pause boundary.
        last_elapsed = rows[-1]["elapsed"]
        levels = {}
        for label, elapsed in (
            ("beforePause", rows[1]["elapsed"] - 4),
            ("midPause", rows[2]["elapsed"]),
            ("beforeResume", rows[3]["elapsed"] - 4),
            ("afterResume", rows[3]["elapsed"] + 1),
        ):
            start = duration - (last_elapsed - elapsed)
            wav.setpos(round(start * rate))
            samples = array.array("h", wav.readframes(2 * rate))
            assert len(samples) == 4 * rate
            if sys.byteorder == "big":
                samples.byteswap()
            levels[label] = math.sqrt(sum(x * x for x in samples) / len(samples)) / 32768
        assert min(levels.values()) > .0001, f"Silent mixer window {levels}"
        return levels


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", required=True, type=Path)
    baseline = parser.add_mutually_exclusive_group()
    baseline.add_argument("--expect-current", action="store_true",
                          help="Require the original four-sound baseline")
    baseline.add_argument("--expect-dispatch-only", action="store_true",
                          help="Require all six full voices from the chronology-only baseline")
    args = parser.parse_args()
    report = json.loads((args.run / "runtime.json").read_text(encoding="utf-8-sig"))
    assert report["passed"] and not report["networkLogin"], report["failure"]
    rows = report["steps"]
    assert [row["action"] for row in rows] == [
        "capture", "pauseScene", "inspectScene", "resumeScene", "inspectScene",
        "inspectScene", "options", "control",
    ]
    assert [row["sceneTicking"] for row in rows] == [True, False, False, True, True, True, True, True]
    assert [row["rendererTicking"] for row in rows] == [row["sceneTicking"] for row in rows]
    assert all(row["scenes"] == 1 and row["previews"] == 0 for row in rows)
    assert all(row["track"] == "WotLK_main_title.mp3" and row["playing"] and row["gain"] > 0
               and row["pcmBytes"] > 0 for row in rows), "The Wrath theme stopped or changed"
    assert rows[1]["camera"] == rows[2]["camera"] == rows[3]["camera"], "Camera moved during pause"
    assert rows[4]["camera"] != rows[3]["camera"], "Camera did not update after resume"
    assert rows[1]["particles"] == rows[2]["particles"] == rows[3]["particles"]
    pause_seconds = rows[3]["elapsed"] - rows[1]["elapsed"]
    assert 80 <= pause_seconds <= 83, f"Unexpected wall pause {pause_seconds}"
    pcm_seconds = (rows[3]["pcmBytes"] - rows[1]["pcmBytes"]) / 192_000
    assert abs(pcm_seconds - pause_seconds) < 2.5, (pause_seconds, pcm_seconds)
    assert rows[4]["pcmBytes"] > rows[3]["pcmBytes"] and rows[5]["pcmBytes"] > rows[4]["pcmBytes"]

    log = (args.run / "client.log").read_text(encoding="utf-8-sig")
    markers, sections, cue_sections, mix_sections = extract_log_sections(log)
    assert [action for action, _ in markers] == [row["action"] for row in rows[1:6]], markers
    ages = [age for _, age in markers]
    for age, (low, high) in zip(ages, [(74850, 76000), (114500, 115500), (155667, 156000),
                                      (156200, 157500), (160000, 161000)], strict=True):
        assert low - 0.1 <= age < high, f"Stage missed its sampling window: {age}"
    assert sections[0] == cues_in_interval(-1, ages[0]), sections[0]
    assert sections[1] == sections[2] == [], "A model sound played while the scene was suspended"
    assert sections[4] == cues_in_interval(ages[3], ages[4]) == [14146], sections[4]
    assert not sections[5], sections[5]

    reference = cues_in_interval(ages[0], ages[2])
    current = current_cues(ages[0], ages[2])
    assert reference == [14144, 14145, 14146, 14143, 14144, 14145]
    assert current == [14143, 14144, 14145, 14146]
    levels = verify_mix(args.run / "mixer.wav", rows)
    observed = sections[3]
    if args.expect_current or args.expect_dispatch_only:
        expected = current if args.expect_current else reference
        assert observed == expected, f"Resume played {observed}, expected {expected}"
    else:
        expected_times = cue_times_in_interval(ages[0], ages[2])
        assert [(sound, at_ms) for sound, at_ms, _ in cue_sections[3]] == expected_times, cue_sections[3]
        assert all(ages[2] - 1 <= at_ms + age_ms < ages[3] for _, at_ms, age_ms in cue_sections[3])
        assert observed == [14145] and len(mix_sections[3]) == 1, (observed, mix_sections[3])
        verify_voice(mix_sections[3][0], cue_sections[3][-1])
        assert 3.0 < mix_sections[3][0]["remaining"] < 3.6, mix_sections[3][0]
        assert [(sound, at_ms) for sound, at_ms, _ in cue_sections[4]] == [(14146, 159567)], cue_sections[4]
        assert len(mix_sections[4]) == 1
        verify_voice(mix_sections[4][0], cue_sections[4][0])
        assert 0 <= cue_sections[4][0][2] < 200, cue_sections[4]
        assert cue_sections[1] == cue_sections[2] == cue_sections[5] == []
    result = {"pauseSeconds": pause_seconds, "generatedPcmSeconds": pcm_seconds,
              "mixerRms": levels, "steadyCues": sections[0], "resumeCues": cue_sections[3],
              "resumeVoices": observed, "resumePcm": mix_sections[3],
              "sourceReference": reference, "currentDispatcher": current, "nextCue": sections[4]}
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()
