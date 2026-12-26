"""Exercise the experience toggle on two isolated characters with known purses."""

import argparse
import json
from pathlib import Path


def click(text, label):
    return {"op": "dialog_button", "text": text, "label": label, "click": True, "timeout": 8}


def visible(text):
    return {"op": "wait_dialog_text", "text": text, "timeout": 8}


def capture(name):
    return {"op": "capture", "name": name}


def route(case):
    resume = case == "resume"
    low = case == "low"
    submit = case in ("stop", "resume")
    money = {"low": 99999, "cancel": 200000, "stop": 200000, "resume": 100000, "relog": 0}[case]
    character = "Bankkeeper" if low else "Banktester"
    option = "I wish to start gaining experience again." if resume else "I no longer wish to gain experience."
    question = ("Are you certain you wish to start gaining experience again?" if resume
                else "Are you certain you wish to stop gaining experience?")
    steps = [
        {"op": "wait_world", "map": 0, "timeout": 100},
        {"op": "wait_floor", "timeout": 40},
        {"op": "lua", "code": f"assert(UnitName('player')=='{character}' and GetMoney()=={money}); "
         "QAInsufficient=0; local f=CreateFrame('Frame'); f:RegisterEvent('UI_ERROR_MESSAGE'); "
         "f:SetScript('OnEvent',function(_,_,msg) if msg==ERR_NOT_ENOUGH_MONEY then QAInsufficient=QAInsufficient+1 end end)"},
        {"op": "select_entry", "entry": 35365, "timeout": 25},
        {"op": "approach", "range": 3.75, "timeout": 20},
        {"op": "interact"}, {"op": "wait_menu", "timeout": 15},
        visible(option), capture("01-menu"),
    ]
    if case != "relog":
        steps += [
            click(option, "paid-option"), visible(question), visible("Required Money"), visible("10"),
            {"op": "lua", "code": f"assert(GetMoney()=={money})"},
            capture("02-confirmation"),
            click("Cancel" if case == "cancel" else "Accept", "answer"),
        ]
        if submit:
            steps += [{"op": "wait_dialog_closed", "timeout": 8},
                      {"op": "lua_wait", "condition": f"GetMoney()=={money - 100000}", "timeout": 10}]
        else:
            steps += [visible(option)]
            if low:
                steps += [{"op": "lua_wait", "condition": "QAInsufficient==1", "timeout": 5}]
            steps += [{"op": "lua", "code": f"assert(GetMoney()=={money})"}]
        steps += [capture("03-result")]
    return {"character": character, "description": "Behsten experience toggle, " + case,
            "width": 1280, "height": 900, "steps": steps,
            "qaPacketFrames": [
                {"name": "open", "direction": "tx", "opcode": "017B", "minCount": 1, "maxCount": 1},
                {"name": "select", "direction": "tx", "opcode": "017C", "minCount": int(submit),
                 "maxCount": int(submit)},
                *([{"name": "selectionSize", "direction": "tx", "opcode": "017C", "minCount": 1,
                    "maxCount": 1, "minBytes": 16, "maxBytes": 16}] if submit else []),
            ]}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for name in ("cancel", "low", "stop", "resume", "relog"):
        (args.output / f"{name}.json").write_text(json.dumps(route(name), indent=2) + "\n", encoding="utf-8")
