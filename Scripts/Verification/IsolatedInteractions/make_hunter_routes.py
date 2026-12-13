"""Generate the three disposable Banktester hunter menu verification routes."""

import argparse
import json
from pathlib import Path


HERE = Path(__file__).resolve().parent
OLD = "Trailwolf"
NEW = "Ashrunner"
STORED = "Bramble"


def lua(code):
    return {"op": "lua", "code": code}


def wait(condition, timeout=14):
    return {"op": "lua_wait", "condition": condition, "timeout": timeout}


def capture(name):
    return {"op": "capture", "name": name}


def phase(name):
    return lua(f"print('QA_MOVE hunter-{name}')")


def packet(name, direction, opcode, count, size=None, stage=None):
    result = {"name": name, "direction": direction, "opcode": opcode, "minCount": count, "maxCount": count}
    if size is not None:
        result.update(minBytes=size, maxBytes=size)
    if stage:
        result["phase"] = f"hunter-{stage}"
    return result


def stock_menu(action, screenshot=None):
    steps = [
        {"op": "click_frame", "name": "PetFrame", "button": "RightButton", "xFraction": 0.19, "timeout": 8},
        wait(f"QAPetMenuButton('{action}')", 6),
    ]
    if screenshot:
        steps.append(capture(screenshot))
    return steps + [lua("assert(QAPetMenuChoice:IsVisible()); QAPetMenuChoice:Click('LeftButton')")]


def dialog(which, button):
    return [wait(f"QAPetPopup('{which}', {button})", 6),
            {"op": "click_frame", "nameFromGlobal": "QAPetPopupButton", "timeout": 8}]


def active(name, can_rename):
    rename_flag = "PetCanBeRenamed()" if can_rename else "not PetCanBeRenamed()"
    return (f"UnitName('pet')=='{name}' and PetName:GetText()=='{name}' and PetFrame:IsVisible() "
            f"and PetHasActionBar() and PetCanBeAbandoned() and {rename_flag}")


def empty():
    return "not UnitExists('pet') and not PetFrame:IsVisible() and not PetHasActionBar() and not PetActionBarFrame:IsVisible()"


def stable(current, screenshot):
    current_name = f"'{current}'" if current else "nil"
    return [
        {"op": "select_entry", "entry": 6749, "timeout": 15},
        {"op": "approach", "range": 3.25, "timeout": 15},
        {"op": "interact"},
        {"op": "wait_menu", "timeout": 12},
        {"op": "gossip_option", "textContains": "I'd like to stable my pet here.", "timeout": 12},
        wait("PetStableFrame:IsVisible() and IsAtStableMaster() and GetNumStableSlots()==1 and GetNumStablePets()==1 "
             f"and select(2,GetStablePetInfo(0))=={current_name} and select(2,GetStablePetInfo(1))=='{STORED}'"),
        capture(screenshot),
        lua("HideUIPanel(PetStableFrame)"),
        wait("not PetStableFrame:IsVisible() and not IsAtStableMaster()"),
    ]


def route(description, steps, frames):
    return {
        "description": description,
        "character": "Banktester",
        "width": 1280,
        "height": 900,
        "qaPacketFrames": frames,
        "steps": [
            {"op": "wait_world", "timeout": 120},
            {"op": "wait_floor", "timeout": 16},
            lua("""
                assert(UnitName('player')=='Banktester' and select(2, UnitClass('player'))=='HUNTER')
                local watcher = CreateFrame('Frame')
                watcher:RegisterEvent('UI_ERROR_MESSAGE')
                watcher:SetScript('OnEvent', function(_, _, message) QAHunterLastError = message end)
                function QAPetMenuButton(value)
                    for i=1,32 do
                        local button = _G['DropDownList1Button'..i]
                        if button and button:IsVisible() and button.value==value then
                            QAPetMenuChoice=button
                            return true
                        end
                    end
                    return false
                end
                function QAPetPopup(which, button)
                    for i=1,STATICPOPUP_NUMDIALOGS do
                        local name = 'StaticPopup'..i
                        local frame = _G[name]
                        if frame and frame:IsVisible() and frame.which==which then
                            QAPetDialog=frame
                            QAPetPopupButton=name..'Button'..button
                            return true
                        end
                    end
                    return false
                end
            """),
            *steps,
        ],
    }


def enter_rename(name, menu_capture=None):
    return [
        *stock_menu("PET_RENAME", menu_capture),
        wait("QAPetPopup('RENAME_PET', 1)", 6),
        {"op": "input_text", "text": name},
        lua(f"assert(QAPetDialog.editBox:GetText()=='{name}')"),
        *dialog("RENAME_PET", 1),
        wait(f"QAPetPopup('PETRENAMECONFIRM', 1) and QAPetDialog.data=='{name}'", 6),
    ]


def rename_route():
    return route("Rename the disposable wolf through the stock pet portrait menu", [
        wait(active(OLD, True)),
        lua("QAActivePetGuid=UnitGUID('pet')"),
        phase("rename-cancel"),
        *enter_rename(NEW, "01-stock-pet-menu"),
        capture("02-rename-confirmation"),
        *dialog("PETRENAMECONFIRM", 2),
        wait(f"not QAPetPopup('PETRENAMECONFIRM', 1) and {active(OLD, True)}"),
        phase("rename-invalid"),
        *enter_rename("A"),
        lua("QAHunterLastError=nil"),
        *dialog("PETRENAMECONFIRM", 1),
        wait(f"QAHunterLastError==ERR_NAME_TOO_SHORT and {active(OLD, True)} and UnitGUID('pet')==QAActivePetGuid"),
        capture("03-rejected-short-name"),
        phase("rename-valid"),
        *enter_rename(NEW),
        *dialog("PETRENAMECONFIRM", 1),
        wait(f"{active(NEW, False)} and UnitGUID('pet')==QAActivePetGuid"),
        capture("04-renamed-portrait"),
        phase("rename-stable"),
        *stable(NEW, "05-renamed-and-stored"),
    ], [
        packet("cancel-no-rename", "tx", "0177", 0, stage="rename-cancel"),
        packet("invalid-rename", "tx", "0177", 1, 11, "rename-invalid"),
        packet("invalid-name-reply", "rx", "0178", 1, 7, "rename-invalid"),
        packet("valid-rename", "tx", "0177", 1, 10 + len(NEW), "rename-valid"),
        packet("query-authoritative-name", "tx", "0052", 1, 12, "rename-valid"),
        packet("receive-authoritative-name", "rx", "0053", 1, 10 + len(NEW), "rename-valid"),
        packet("exact-total-renames", "tx", "0177", 2),
        packet("one-rejection-only", "rx", "0178", 1),
        packet("no-abandon", "tx", "0176", 0),
    ])


def abandon_route():
    return route("Relog with the renamed disposable wolf, then cancel and confirm its abandonment", [
        wait(active(NEW, False)),
        lua("QAActivePetGuid=UnitGUID('pet')"),
        capture("01-relogged-portrait"),
        *stable(NEW, "02-relogged-stable"),
        phase("abandon-cancel"),
        *stock_menu("PET_ABANDON", "03-relogged-pet-menu"),
        wait("QAPetPopup('ABANDON_PET', 2)", 6),
        capture("04-abandon-confirmation"),
        *dialog("ABANDON_PET", 2),
        wait(f"not QAPetPopup('ABANDON_PET', 2) and {active(NEW, False)} and UnitGUID('pet')==QAActivePetGuid"),
        phase("abandon-confirm"),
        *stock_menu("PET_ABANDON"),
        *dialog("ABANDON_PET", 1),
        wait(empty()),
        capture("05-no-active-pet"),
        phase("abandon-stable"),
        *stable(None, "06-only-stored-pet"),
    ], [
        packet("cancel-no-abandon", "tx", "0176", 0, stage="abandon-cancel"),
        packet("confirm-abandon", "tx", "0176", 1, 8, "abandon-confirm"),
        # Removing the last minion clears the bar in SetMinion and again in Player::RemovePet.
        packet("server-clears-pet-bar", "rx", "0179", 2, 8, "abandon-confirm"),
        packet("only-one-abandon", "tx", "0176", 1),
        packet("no-rename", "tx", "0177", 0),
    ])


def cleanup_route():
    return route("Relog after abandonment and check the remaining pet in the stable", [
        wait(empty()),
        capture("01-no-pet-after-login"),
        *stable(None, "02-stored-pet-after-login"),
    ], [packet("no-repeat-abandon", "tx", "0176", 0), packet("no-repeat-rename", "tx", "0177", 0),
        packet("select-erma-service", "tx", "017C", 1, 16), packet("stable-list", "rx", "026F", 1)])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, default=HERE / "hunter")
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    for name, spec in (("rename", rename_route()), ("abandon", abandon_route()), ("cleanup", cleanup_route())):
        for index, step in enumerate(spec["steps"], start=1):
            step.setdefault("label", f"hunter-{name}-{index:02d}-{step['op']}")
        (args.output / f"{name}.json").write_text(json.dumps(spec, indent=2) + "\n", encoding="utf-8")
