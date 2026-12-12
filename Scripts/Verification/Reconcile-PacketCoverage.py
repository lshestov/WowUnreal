"""Reconcile directional audit rows with the paired server and original client."""

import argparse
from collections import Counter, defaultdict
import json
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[4]
ORIGINAL_ENUM = Path("src/wowdecomp/WoW/Source/Net/Types.h")
ORIGINAL_ENTRY = re.compile(r"^\s*((?:[CSU]?MSG_)[A-Z0-9_]+)\s*=\s*(0x[\da-fA-F]+|\d+),")
ORIGINAL_HANDLER = re.compile(r"\bSetMessageHandler\(\s*((?:[CSU]?MSG_)[A-Z0-9_]+)\s*,")
ORIGINAL_WRITE = re.compile(r"\.(?:Put|PutUInt32|PutInt32)\(\s*(?:static_cast<\w+>\(\s*)?((?:[CU]?MSG_)[A-Z0-9_]+)\b")
OBSOLETE = re.compile(r"OBSOLETE|UNUSED|DEPRECATED")
RETIRED_DEBUG = re.compile(r"_CHEAT(?:_|$)|_TOGGLE_(?:FALL_)?LOGGING$")
SERVICE_OPCODES = {
    "SMSG_AUTH_CHALLENGE", "CMSG_AUTH_SESSION", "SMSG_AUTH_RESPONSE",
    "CMSG_PING", "SMSG_PONG", "CMSG_KEEP_ALIVE", "SMSG_ADDON_INFO",
    "SMSG_CLIENTCACHE_VERSION", "CMSG_READY_FOR_ACCOUNT_DATA_TIMES", "SMSG_ACCOUNT_DATA_TIMES",
    "CMSG_REQUEST_ACCOUNT_DATA", "SMSG_UPDATE_ACCOUNT_DATA", "CMSG_UPDATE_ACCOUNT_DATA",
    "SMSG_UPDATE_ACCOUNT_DATA_COMPLETE", "SMSG_TIME_SYNC_REQ", "CMSG_TIME_SYNC_RESP",
    "SMSG_MULTIPLE_PACKETS", "SMSG_COMPRESSED_MOVES", "SMSG_MULTIPLE_MOVES", "SMSG_COMBAT_LOG_MULTIPLE",
    "CMSG_BUG", "CMSG_QUERY_TIME", "SMSG_QUERY_TIME_RESPONSE", "CMSG_REALM_SPLIT", "SMSG_REALM_SPLIT",
}
FAMILIES = {
    "calendar": r"CALENDAR",
    "movement": r"MOVE_|FORCE_|TRANSPORT|TELEPORT|KNOCK_BACK|MONSTER_MOVE|ACTIVE_MOVER|COLLISION_HGT|SPLINE",
    "pets_vehicles": r"PET_|PETS|VEHICLE|MOUNT|DISMOUNT|COMPANION|CRITTER|PASSENGER|TOTEM|STABLE",
    "instances": r"INSTANCE|RAID_DIFFICULTY|DUNGEON_DIFFICULTY|PLAYERBOUND|RESET_FAILED_NOTIFY",
    "combat_spells": r"SPELL|AURA|ATTACK|COMBAT|DAMAGE|THREAT|DUEL|RUNE|COOLDOWN|RESURRECT|CORPSE|SPIRIT_HEALER|AI_REACTION|TARGET|SHEATHED|MISSILE|PROJECTILE|MIRRORIMAGE",
    "character_session": r"CHAR_|LOGOUT|LOGIN|ENTER_WORLD|WORLDPORT|AUTH_SESSION|PING|PONG|ACCOUNT_DATA|CACHE|TRANSFER|PLAY_TIME|REALM_SPLIT",
    "character_customization": r"BARBER|ALTER_APPEARANCE|DECLINED_NAMES|DANCE",
    "economy": r"AUCTION|MAIL|TRADE|BUY|SELL|LOOT|MONEY|PETITION|RANDOM_ROLL",
    "equipment_inventory": r"EQUIPMENT|ITEM|INVENTORY|BAG|BANK|DURABILITY|SOCKET_GEMS|ENCHANT|AMMO",
    "quests_npcs": r"QUEST|PUSHQUEST|GOSSIP|NPC_TEXT|TRAINER|VENDOR|CREATURE_QUERY|BINDER",
    "group_guild": r"LFG|LFR|PARTY|GROUP|RAID|GUILD|SUMMON",
    "social_chat": r"CHAT|EMOTE|FRIEND|IGNORE|CONTACT|CHANNEL|WHO|VOICE",
    "pvp": r"BATTLE|ARENA|RATED|HONOR|PVP|COMMENTATOR",
    "character_progress": r"SKILL|TALENT|ACHIEV|TITLE|REPUTATION|PROFICIENCY|XPGAIN|FACTION|GRANT_LEVEL|LEVEL_GRANT|ACTIONBAR",
    "world_interaction": r"GAMEOBJ|OBJECT_|TAXI|SOUND|CINEMATIC|WORLD_STATE|WEATHER|ZONE|STANDSTATE|GAMETIME|PAGE_TEXT|FISH|MUSIC|FAR_SIGHT|AREA_TRIGGER|LIGHT|PHASE_SHIFT|TRIGGER_MOVIE|CLIENT_CONTROL|ENABLETAXI|INEBRIATION",
}
RECEIVER_STATES = {"STATUS_AUTHED", "STATUS_LOGGEDIN", "STATUS_TRANSFER", "STATUS_LOGGEDIN_OR_RECENTLY_LOGGOUT"}
CLIENT_PATHS = {"send_path", "decoded_or_dispatched", "range_dispatch"}
ROUTE_CHECKS = {
    "ground": {
        "backward": ("tx MSG_MOVE_START_BACKWARD", "tx MSG_MOVE_STOP"),
        "observerReceivedEdges": ("rx MSG_MOVE_START_BACKWARD", "rx MSG_MOVE_STOP"),
        "forward": ("tx MSG_MOVE_START_FORWARD",),
        "strafe": ("tx MSG_MOVE_START_STRAFE_LEFT", "tx MSG_MOVE_STOP_STRAFE"),
        "jump": ("tx MSG_MOVE_JUMP", "tx MSG_MOVE_FALL_LAND"),
        "heartbeatWhileHeld": ("tx MSG_MOVE_HEARTBEAT",),
        "relayedWalkFlag": ("tx MSG_MOVE_SET_WALK_MODE", "rx MSG_MOVE_SET_WALK_MODE"),
        "relayedRunFlag": ("tx MSG_MOVE_SET_RUN_MODE", "rx MSG_MOVE_SET_RUN_MODE"),
        "relayedChangedHeading": ("tx MSG_MOVE_SET_FACING", "rx MSG_MOVE_SET_FACING"),
    },
    "flight": {
        "grantFields": ("rx SMSG_MOVE_SET_CAN_FLY", "tx CMSG_MOVE_SET_CAN_FLY_ACK"),
        "airborneUnsetFields": ("rx SMSG_MOVE_UNSET_CAN_FLY", "tx CMSG_MOVE_SET_CAN_FLY_ACK"),
        "normalMountAuraCancel": ("tx CMSG_CANCEL_AURA",),
    },
    "social": {
        "populatedContactList": ("rx SMSG_CONTACT_LIST",),
        "friendStatus": ("rx SMSG_FRIEND_STATUS",),
        "addedFriend": ("tx CMSG_ADD_FRIEND",),
        "updatedNoteAndRefetchedList": ("tx CMSG_SET_CONTACT_NOTES", "tx CMSG_CONTACT_LIST"),
        "removedFriend": ("tx CMSG_DEL_FRIEND",),
        "addedAndRemovedIgnore": ("tx CMSG_ADD_IGNORE", "tx CMSG_DEL_IGNORE"),
    },
}
GAMEPLAY_CHECKS = {
    "60-elwynn-death-release-and-reclaim.json": {"durabilityLossOnDeath", "ordinaryReleaseSpirit", "preResurrectOnRelease", "ordinaryCorpseReclaim"},
    "85-equipment-set-roundtrip.json": {
        "twoCreatesAndOneOverwrite", "twoNewSetAcknowledgements", "twoSetUses", "twoEquipAcknowledgements",
        "populatedRelogSetList", "reloadSetUse", "reloadSetUseResult", "removeSavedSet",
    },
    "86-world-session-packets.json": {"standStateWhileEatingAndMoving", "standOnMovementAndTwoXTransitions"},
    "87-ground-root-packets.json": {"forceRoot", "forceUnroot", "rootAck", "unrootAck"},
    "88-spell-failure-packets.json": {"castFailureWithExtraField", "cancelCast", "interruptedSpellFailure",
                                     "interruptedSpellFailureBroadcast", "cancelCombat"},
    "89-quest-reward-packets.json": {"questgiverOfferReward", "stockChooseReward", "fullQuestCompletionReceipt"},
    "90-mail-attachment-packets.json": {"listWithTwoAttachments", "takeMailItem", "mailResult"},
    "92-trainer-packets.json": {"populatedTrainerList", "trainerBuySpell", "trainerBuySucceeded", "castPurchasedSpell",
                               "serverCastCompleted"},
    "93-player-resurrection-packets.json": {"twoPlayerResurrectionRequests", "nineByteDeclineAndAccept"},
    "94-water-walking-packets.json": {"waterWalkOrder", "landWalkOrder", "bothWaterWalkAcks"},
    "95-who-and-level-up-packets.json": {"whoRequest", "populatedWhoResponse", "completeLevelUpReceipt",
                                        "localRunSpeedOrders", "localRunSpeedAcknowledgements", "runSpeedRelayedToObserver"},
    "96-hover-and-slow-fall-packets.json": {"hoverOrder", "unhoverOrder", "bothHoverAcks", "slowFallOrder",
                                          "normalFallOrder", "bothFallAcks"},
    "97-compound-aura-ack-packets.json": {"waterWalkingAckAfterLogin", "slowFallAckAfterLogin", "hoverAckAfterLogin"},
    "98-inventory-failure-packets.json": {"attemptRobeAutoEquip", "levelRestrictionFromServer",
                                         "attemptShirtIntoOffHand", "wrongEquipmentSlotFromServer"},
    "99-threat-and-reaction-packets.json": {"highestThreat", "threatRemoved"},
    "100-item-tooltip-metadata.json": {"receivedFullItemTemplates", "equippedTwoSetPieces"},
    "101-death-knight-rune-packets.json": {"castIcyTouchTwice", "serverSpellGo"},
    "102-melee-range-feedback.json": {"ordinaryAttackStart", "meleeOutOfRange"},
    "104-home-bind-and-direct-sound.json": {"changedAuthoritativeBindPoint", "oneBindNotice", "serverDirectSound", "usedRealHearthstone"},
    "105-corpse-loot-assignments.json": {"soloLootWithoutAssignedPlayer", "groupLootWithAssignedPlayer"},
    "106-companion-spline-gravity-packets.json": {"splineFlightSet", "splineFlightUnsetAfterDismount", "splineGravityDisabled", "splineGravityRestored"},
    "107-item-starting-quest.json": {"queriedQuestOnItem", "realQuestDetailsOpened", "acceptedQuestFromSameItem"},
    "108-duel-knockback-packets.json": {"knockbackOrder", "knockbackAcknowledgement", "observerKnockbackRelay", "ordinaryLandingAfterKnockback"},
    "109-fear-control-packets.json": {"relinquishAndRestoreControl", "restoreActiveMover", "movementResumesAfterFear"},
    "110-kill-experience-packets.json": {"ordinaryKillExperience"},
    "111-party-removal-feedback.json": {"realGroupLists", "kickedByPartyLeader"},
    "112-flight-master-discovery-marker.json": {"askedThorTaxiStatusOnce", "firstUnknownThenKnown", "newFlightPathNotification", "knownNodeAnsweredOnNewSession"},
    "113-arena-battlefield-feedback.json": {"realInstanceOwnership", "teammateJoined", "teammateLeft", "arenaUnitDestroyed",
                                           "emptyActiveArenaScoreRequest"},
    "114-quest-visible-spell-reward.json": {"realQuestRewardList", "nativeCompleteButton", "realQuestCompletionReceipt"},
    "115-stealth-cooldown-and-self-combo.json": {"releaseHeldStealthCooldown", "ordinaryRogueComboPoints", "petComboForSelfMover"},
    "116-potion-event-cooldown.json": {"drinkPotion", "releaseItemCooldown"},
    "117-character-list-pet-preview.json": {"realmPetLearnedSpell", "realCharacterListContainsWarlock"},
    "118-creature-query-classification.json": {"realCreatureTemplatesReceived"},
    "119-hidden-pet-stable-events.json": {"realPetActionBar"},
    "120-spell-modifier-packets.json": {"flatMageCastModifierAndRemoval", "percentMageRangeModifierAndRemoval"},
    "121-flight-mouse-look-packets.json": {"pitchUpAtRest", "observerReceivedPitchUp", "pitchDownAtRest", "observerReceivedPitchDown",
                                         "verticalAscentStarts", "observerReceivesAscent", "verticalAscentStops", "observerReceivesAscentStop",
                                         "verticalDescentStarts", "observerReceivesDescent", "verticalDescentStops", "observerReceivesDescentStop"},
    # Positive packet checks paired with a tested game action or an asserted state in the scenario.
    # Incidental object updates and zero-count checks do not establish that the client applied a packet.
    "122-pet-action-bar-order.json": {"initialRealmPetActionBar", "oneTwoSlotPetActionChange", "restoredRealmPetActionBar"},
    "123-random-roll-and-loot-option.json": {"rollRequests", "serverRolls", "lootOptionEnabledAndDisabled"},
    "124-voluntary-pvp.json": {"slashToggleHasNoPayload", "explicitDisableAndEnable"},
    "125-shaman-totem-packets.json": {"serverCreatesBothTotems", "clientDismissesActiveSlotOnly"},
    "126-completed-quest-history.json": {"completedQuestRequests", "emptyQuestHistory", "rewardedQuestHistory"},
    "127-bag-item-opening.json": {"openRations", "realmReturnsRations", "collectRations", "closeRations",
                                  "sendBothLockboxAttempts", "realmRejectsBothLockboxAttempts", "usePotionAsSpell"},
    "128-graveyard-spirit-healer.json": {"releaseSpirit", "graveyardOffers", "acceptExactlyOnce"},
    "129-quest-failures.json": {"acceptWithFullJournal", "realmJournalFull", "acceptWithLostPrerequisite",
                                "realmQuestInvalid", "realmQuestTimerFailed"},
    "130-quest-stay-alive.json": {"untimedQuestFailure"},
    "131-loot-item-requirements-and-labels.json": {"openEligibleBox", "twoOrMoreRationRows"},
    "132-book-and-world-pages.json": {"readBagSlots", "approveTheJournal", "denyTheLibram", "pageQueriesForBookAndMonument",
                                      "journalPairAndMonumentPage", "useMonument", "serverChoosesTheWorldObject"},
    "133-saved-mail-item-text.json": {"twoLettersInInbox", "savedBothMailBodies", "realmAcceptedBothSaves",
                                      "queryBlueLetterInstance", "receiveBlueLetterBody", "queryAmberLetterInstance",
                                      "receiveAmberLetterBody"},
    "134-party-quest-sharing.json": {"journalShareRequests", "primaryDeclineAndClose", "bothPlayersPartyResultMessages",
                                     "threeActualOffersFromPeer", "primaryAcceptedPeerQuest"},
    "135-item-socketing.json": {"installedThreeWithMismatchedColor", "realmConfirmedInactiveBonus",
                                "replacedOneGemInEquipment", "realmConfirmedActiveBonus"},
    "136-vehicle-gun-boarding.json": {"ordinaryClickBoardsTheGun", "realmGrantsControl", "realmAttachesRiderToGun",
                                     "realmProvidesGunActionBar", "riderAcknowledgesRealmSpline", "controllerDismissesThroughStockButton",
                                     "realmClearsGunActionBar", "playerStartsWalkingAfterExit", "playerStopsWalkingAfterExit"},
    "137-party-invite-decline.json": {"reasonWithName", "singleDeclineFromPopup", "retryAcceptedFromPopup", "twoIncomingInvitations"},
    "138-party-chopper-passenger.json": {"realmGivesLocalPlayerKit", "realmClearsLocalPlayerKit", "realmBroadcastsPeerKit",
                                        "normalRightClickRequestsPassengerSeat", "realmPlacesRiderInChopperSeat",
                                        "riderAcknowledgesRealmSpline", "stockLeaveButtonUsesPassengerExit",
                                        "playerStartsWalkingAfterExit", "playerStopsWalkingAfterExit"},
    "139-moving-controlled-vehicle.json": {"boardExactTemporaryVehicle", "realmSeatsDriver", "driverRespondsToSeatSpline",
                                          "stockPitchUpBegins", "stockPitchDownBegins", "stockPitchReleasesStop",
                                          "boulderThroughOriginalVehicleAction", "ramThroughOriginalVehicleAction",
                                          "repeatRamIsAnOrdinaryVehicleRequest", "realmReturnsPrivateVehicleCooldownFailure",
                                          "ordinaryControlledVehicleLeave"},
    "140-vehicle-seat-switch.json": {"controlledNext", "passengerPrevious", "controlledExplicit", "passengerNext",
                                     "controlledPrevious", "passengerExplicit", "nextStillWorksAfterExplicitReseat",
                                     "passengerExitsNormallyAfterReseating"},
    "141-temporary-weapon-enchants.json": {"mainHandTimer", "offHandTimer", "realmRestoresBothTimers",
                                           "mainHandCancellation", "offHandCancellation"},
    "142-feathermoon-ferry.json": {"ordinaryShipBoarding", "deckWalkingStarts", "deckWalkingStops",
                                   "ordinaryShipDisembark", "footMovementAfterFerry"},
    "143-thunder-bluff-mesa-elevator.json": {"ordinaryLiftBoarding", "platformWalkingStarts", "platformWalkingStops",
                                             "ordinaryLiftDisembark", "footMovementAfterLift"},
    "144-item-duration.json": {"questItemLifetime", "brewLifetime", "realmRestoresQuestItemLifetime"},
    "145-weapon-enchant-expiry.json": {"permanentEnchantAppliedFromItem", "drawDaggerThroughDefaultBinding",
                                       "scourgebaneAppliedFromInventory", "realmStartsFiveMinuteEnchant",
                                       "bindingCyclesToRanged", "bindingCyclesToSheathed"},
    "146-menethil-theramore-ship-transfer.json": {"boardTheLadyMehley", "transferNamesTheTransport",
                                                 "newWorldCarriesRelativePose", "clientAcknowledgesTheWorldport",
                                                 "deckWalkingStillWorksAfterTransfer", "disembarkInKalimdor",
                                                 "unattachedWalkingAtTheramore"},
}
# Archived scenario versions used a single cast and a different fear acknowledgement.
# Match these only when the archived recipe itself contains a positive check for it.
ARCHIVED_GAMEPLAY_CHECKS = {
    "101-death-knight-rune-packets.json": {"castIcyTouch"},
    "109-fear-control-packets.json": {"acknowledgeInactiveMover"},
}
FIELD_CHECKS = {
    "rootAcknowledgementUsedConfirmedVehicleAndSeat": ("rx SMSG_FORCE_MOVE_ROOT", "tx CMSG_FORCE_MOVE_ROOT_ACK"),
    "observerAppliedFlightPermission": ("rx MSG_MOVE_UPDATE_CAN_FLY",),
    "observerAppliedTakeoffRelay": ("rx CMSG_MOVE_SET_FLY",),
    "observerAppliedAirborneRevoke": ("rx MSG_MOVE_UPDATE_CAN_FLY",),
    "relayedWalkFlag": ("tx MSG_MOVE_SET_WALK_MODE", "rx MSG_MOVE_SET_WALK_MODE"),
    "relayedRunFlag": ("tx MSG_MOVE_SET_RUN_MODE", "rx MSG_MOVE_SET_RUN_MODE"),
    "relayedChangedHeading": ("tx MSG_MOVE_SET_FACING", "rx MSG_MOVE_SET_FACING"),
    "relayedAscendingFlag": ("tx MSG_MOVE_START_ASCEND", "rx MSG_MOVE_START_ASCEND"),
    "relayedAscentRelease": ("tx MSG_MOVE_STOP_ASCEND", "rx MSG_MOVE_STOP_ASCEND"),
    "relayedDescentRelease": ("tx MSG_MOVE_STOP_ASCEND", "rx MSG_MOVE_STOP_ASCEND"),
    "relayedDescendingFlag": ("tx MSG_MOVE_START_DESCEND", "rx MSG_MOVE_START_DESCEND"),
    "look-up-stationary-pitch-relayed": ("tx MSG_MOVE_SET_PITCH", "rx MSG_MOVE_SET_PITCH"),
    "look-down-stationary-pitch-relayed": ("tx MSG_MOVE_SET_PITCH", "rx MSG_MOVE_SET_PITCH"),
    "decodedGlobalMask": ("rx SMSG_ACCOUNT_DATA_TIMES",),
    "decodedCharacterMask": ("rx SMSG_ACCOUNT_DATA_TIMES",),
    "decodedInstanceDifficulty": ("rx SMSG_INSTANCE_DIFFICULTY",),
    "echoedRootWithRootFlag": ("rx SMSG_FORCE_MOVE_ROOT", "tx CMSG_FORCE_MOVE_ROOT_ACK"),
    "echoedUnrootWithClearFlags": ("rx SMSG_FORCE_MOVE_UNROOT", "tx CMSG_FORCE_MOVE_UNROOT_ACK"),
    "twoDistinctEchoedCollisionHeights": ("rx SMSG_MOVE_SET_COLLISION_HGT", "tx CMSG_MOVE_SET_COLLISION_HGT_ACK"),
    "compoundMovementChildren": ("rx SMSG_MULTIPLE_MOVES",),
    "decodedRealmAddonPolicy": ("rx SMSG_ADDON_INFO",),
    "decodedRealmCacheVersion": ("rx SMSG_CLIENTCACHE_VERSION",),
    "decodedLearnedDanceMask": ("rx SMSG_LEARNED_DANCE_MOVES",),
    "decodedLocalServerDismount": ("rx SMSG_DISMOUNT",),
    "decodedCreatureReaction": ("rx SMSG_AI_REACTION",),
    "decodedSplineSwimStartAndStop": ("rx SMSG_SPLINE_MOVE_START_SWIM", "rx SMSG_SPLINE_MOVE_STOP_SWIM"),
    "playedOriginalTrainingVisualKits": ("rx SMSG_PLAY_SPELL_VISUAL", "rx SMSG_PLAY_SPELL_IMPACT"),
    "matchedActualKnockbackAck": ("rx SMSG_MOVE_KNOCK_BACK", "tx CMSG_MOVE_KNOCK_BACK_ACK"),
    "observerDecodedSameKnockback": ("rx MSG_MOVE_KNOCK_BACK",),
    "decodedOrdinarySoloKillExperience": ("rx SMSG_LOG_XPGAIN",),
    "serverRelinquishedAndRestoredLocalControl": ("rx SMSG_CLIENT_CONTROL_UPDATE",),
    "decodedPreResurrectForOwnedPlayer": ("rx SMSG_PRE_RESURRECT",),
    "decodedDurabilityLoss": ("rx SMSG_DURABILITY_DAMAGE_DEATH",),
    "decodedSplineGravityDisabledAndRestored": ("rx SMSG_SPLINE_MOVE_GRAVITY_DISABLE", "rx SMSG_SPLINE_MOVE_GRAVITY_ENABLE"),
    "matchedFlightAndGravityOrdersForSameCompanion": ("rx SMSG_SPLINE_MOVE_SET_FLYING", "rx SMSG_SPLINE_MOVE_UNSET_FLYING"),
    "renderedPetFromOwnedRealmCharacter": ("rx SMSG_CHAR_ENUM",),
    "playedOriginalGameObjectDespawnAnimation": ("rx SMSG_GAMEOBJECT_DESPAWN_ANIM",),
}


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def originals(root):
    definitions, registrations, writes = {}, defaultdict(list), defaultdict(list)
    for line, text in enumerate((root / ORIGINAL_ENUM).read_text(encoding="utf-8-sig").splitlines(), 1):
        match = ORIGINAL_ENTRY.match(text)
        if match:
            opcode = int(match[2], 0)
            if opcode in definitions:
                raise ValueError(f"Duplicate original name for {opcode:#x}")
            definitions[opcode] = {"name": match[1], "site": f"{ORIGINAL_ENUM.as_posix()}:{line}"}
    name_to_id = {entry["name"]: opcode for opcode, entry in definitions.items()}
    for path in sorted((root / "src/wowdecomp/WoW/Source").rglob("*.cpp")):
        source = path.read_text(encoding="utf-8-sig", errors="replace")
        for pattern, sites in ((ORIGINAL_HANDLER, registrations), (ORIGINAL_WRITE, writes)):
            for match in pattern.finditer(source):
                if match[1] in name_to_id:
                    line = source.count("\n", 0, match.start(1)) + 1
                    sites[name_to_id[match[1]]].append(f"{path.relative_to(root).as_posix()}:{line}")
    return definitions, registrations, writes


def family(row):
    if row["channel"] == "auth":
        return "auth"
    name = row["name"]
    if "WARDEN" in name:
        return "protection_envelope"
    return next((name_group for name_group, pattern in FAMILIES.items()
                 if re.search(r"(?:^|_)(?:" + pattern + ")", name)), "other")


def server_applicability(row, reference, original):
    if row["channel"] == "auth":
        if row["reference"] == "legacy_patch_transfer":
            return "legacy_declared_no_paired_path"
        if row["reference"].startswith("reconnect_"):
            return "paired_optional_reconnect_path"
        return "paired_auth_exchange"
    if family(row) == "protection_envelope":
        return "envelope_only"
    # MovementHandler.cpp relays takeoff with the original CMSG opcode. Its applicability
    # does not depend on whether the selected routes included a second player taking off.
    takeoff_relay = (reference and row["direction"] == "rx" and row["opcode"] == 0x0346
                     and reference["name"] == "CMSG_MOVE_SET_FLY"
                     and any(site.get("target") == "HandleMovementOpcodes" and site.get("status") in RECEIVER_STATES
                             for site in reference["server"]["registrations"]))
    if not reference or (row["reference"] == "opposite_direction" and not takeoff_relay):
        return "direction_conflict_or_unmapped"
    if not original and row["name"].startswith("TC9_"):
        return "extension_outside_original_namespace"
    if row["direction"] == "tx":
        receiver = reference["server"]["registrations"]
        if any(site["kind"] == "socket_receiver" for site in receiver):
            return "paired_socket_receiver"
        if any(site.get("status") in RECEIVER_STATES and site.get("target") != "Handle_NULL" for site in receiver):
            return "paired_session_receiver"
        if row["reference"] == "registration_without_receiver":
            return "paired_tx_disabled_or_unimplemented"
        return "paired_tx_no_registration"
    if row["current"]:
        return "paired_rx_live"
    if row["historical"]:
        return "paired_rx_historically_observed"
    if row["server_sites"] or takeoff_relay:
        return "paired_rx_static_writer_candidate"
    if OBSOLETE.search(row["name"] + " " + (original or {}).get("name", "")):
        return "obsolete_marked_no_paired_writer"
    return "paired_rx_production_unconfirmed"


def implementation_scope(row, reference, original, applicability):
    name = row["name"]
    current_or_old = bool(row["current"] or row["historical"])
    registrations = reference["server"]["registrations"] if reference else []
    disabled = any(site["kind"] == "client_receiver" and site.get("status") == "STATUS_NEVER"
                   and site.get("target") == "Handle_NULL" for site in registrations)
    if applicability == "legacy_declared_no_paired_path":
        return "obsolete_or_legacy"
    if row["channel"] == "auth" or name in SERVICE_OPCODES or applicability in {
        "envelope_only", "extension_outside_original_namespace",
    } or re.match(r"(?:[CSU]?MSG_)GM(?:_|TICKET|RESPONSE|SURVEY)", name):
        return "service_or_envelope"
    marked = OBSOLETE.search(name + " " + (original or {}).get("name", ""))
    has_runtime_path = applicability in {"paired_rx_live", "paired_rx_historically_observed", "paired_rx_static_writer_candidate",
                                         "paired_session_receiver", "paired_socket_receiver"}
    if not current_or_old and not has_runtime_path and (marked or (disabled and RETIRED_DEBUG.search(name))):
        return "obsolete_or_legacy"
    if applicability in {"paired_tx_disabled_or_unimplemented", "paired_tx_no_registration"}:
        return "paired_direction_disabled_or_unregistered"
    if has_runtime_path:
        return "ordinary_active_or_source_candidate"
    return "producer_or_direction_unconfirmed"


def disposition(row, applicability, field):
    if applicability in {"envelope_only", "legacy_declared_no_paired_path", "paired_tx_disabled_or_unimplemented",
                         "obsolete_marked_no_paired_writer", "extension_outside_original_namespace",
                         "direction_conflict_or_unmapped"}:
        return applicability
    if field == "discrepancy":
        return "recorded_field_discrepancy"
    if row["channel"] == "auth":
        return "optional_client_exchange_missing" if row["client_state"] == "server_path_only" else "envelope_observed_or_static"
    if row["client_state"] in CLIENT_PATHS:
        return "client_path_with_reviewed_fields" if field == "reviewed_match" else "client_path_pending_field_review"
    if applicability in {"paired_session_receiver", "paired_socket_receiver", "paired_rx_live",
                         "paired_rx_historically_observed", "paired_rx_static_writer_candidate"}:
        return "paired_path_without_normal_client_coverage"
    return "applicability_unresolved"


def client_path(row):
    if row["client_state"] in {"send_path", "decoded_or_dispatched"}:
        return "normal_direct"
    if row["client_state"] == "range_dispatch":
        return "generic_range"
    return "no_regular_path"


def judgment(row, scope, disposition_value, field, behavior):
    if (row.get("shape_current") or {}).get("different_sizes") or field == "discrepancy":
        return "gap"
    if scope == "ordinary_active_or_source_candidate" and disposition_value == "paired_path_without_normal_client_coverage":
        return "gap"
    if field == "partial":
        return "fields-partial"
    if field == "reviewed_match" and behavior and row["current"]:
        return "closed"
    return "evidence-only"


def partial_group(details):
    if re.search(r"transpor|транспорт|mover|движени|vehicle|сплайн", details, re.I):
        return "movement_conditions_or_state"
    if re.search(r"optional|conditional|only|case|вариант|услов|только|ветв", details, re.I):
        return "optional_or_result_branch"
    if re.search(r"consum|ignor|skip|пропуск|потреб|расход", details, re.I):
        return "unconsumed_field_or_use"
    return "bounded_review"


def native_oracles(root, matrix, source_manifest):
    world = {f"{row['direction']} {row['name']}": row for row in matrix if row["channel"] == "world"}
    by_id = {(row["direction"], row["opcode"]): key for key, row in world.items()}
    evidence = {kind: defaultdict(list) for kind in ("behavior", "fields", "frames")}
    if not source_manifest.is_file():
        return evidence
    manifest = load(source_manifest)
    for route in manifest["routes"]:
        route_checks = ROUTE_CHECKS.get(route["route_type"], {})
        scenario_path = root / route["scenario"]
        scenario = load(scenario_path)
        gameplay_checks = GAMEPLAY_CHECKS.get(scenario_path.name, set()) | ARCHIVED_GAMEPLAY_CHECKS.get(scenario_path.name, set())
        for index, session in enumerate(route["sessions"]):
            receipt = load(root / session["receipt"])
            if (receipt["nativeRoutePassed"] is not True or receipt["nativeClientLog"]["status"] != "clean"
                    or receipt["runtimeSha256"].lower() != manifest["installed_runtime_sha256"].lower()
                    or receipt["checks"] != session["checks"]):
                raise ValueError(f"Route receipt fails behavior evidence check: {session['receipt']}")
            packets = {(row["direction"], int(row["opcode"], 16)) for row in receipt["packets"]
                       if row["channel"] == "world" and row["count"] > 0}
            frame_checks = scenario.get("qaRelogPacketFrames" if index else "qaPacketFrames", [])
            frames = {check["name"]: (by_id[check["direction"], int(check["opcode"], 16)],)
                      for check in frame_checks if int(check.get("minCount", 1)) > 0}
            gameplay = {**route_checks, **{key: value for key, value in frames.items() if key in gameplay_checks}}
            if receipt["checks"].get("echoedHeightsReachedCapsule") is True:
                gameplay["echoedHeightsReachedCapsule"] = FIELD_CHECKS["twoDistinctEchoedCollisionHeights"]
            if receipt["checks"].get("playedOriginalTrainingVisualKits") is True:
                gameplay["playedOriginalTrainingVisualKits"] = FIELD_CHECKS["playedOriginalTrainingVisualKits"]
            if receipt["checks"].get("splineSwimFlagMatchesState") is True:
                gameplay["splineSwimFlagMatchesState"] = FIELD_CHECKS["decodedSplineSwimStartAndStop"]
            if receipt["checks"].get("reattachedRiderAfterServerDismount") is True:
                gameplay["reattachedRiderAfterServerDismount"] = ("rx SMSG_DISMOUNT",)
            for check in ("observerAppliedFlightPermission", "observerAppliedTakeoffRelay", "observerAppliedAirborneRevoke"):
                if receipt["checks"].get(check) is True:
                    gameplay[check] = FIELD_CHECKS[check]
            if receipt["checks"].get("playedOriginalGameObjectDespawnAnimation") is True:
                gameplay["playedOriginalGameObjectDespawnAnimation"] = FIELD_CHECKS["playedOriginalGameObjectDespawnAnimation"]
            for kind, checks in (("behavior", gameplay), ("fields", FIELD_CHECKS), ("frames", frames)):
                for check, keys in checks.items():
                    if receipt["checks"].get(check) is not True:
                        continue
                    for key in keys:
                        row = world[key]
                        if not row["current"] or (row["direction"], row["opcode"]) not in packets:
                            raise ValueError(f"{session['receipt']} passed {check} without a live {key}")
                        evidence[kind][key].append(
                            {"check": check, "receipt": session["receipt"], "scenario": route["scenario"]})
    return evidence


def reconcile(matrix, world, stock, stock_rx, stock_tx, oracles):
    reference = {row["number"]: row for row in world["rows"]}
    rows = []
    for row in matrix:
        opcode, channel, direction = row["opcode"], row["channel"], row["direction"]
        server_row = reference.get(opcode) if channel == "world" else None
        original = stock.get(opcode) if channel == "world" else None
        applicability = server_applicability(row, server_row, original)
        scope = implementation_scope(row, server_row, original, applicability)
        review = row.get("field_review") or {}
        field = review.get("status", "unreviewed")
        if field == "reviewed_partial":  # Archived matrices predating the common ledger format.
            field = "partial"
        group = family(row)
        disp = disposition(row, applicability, field)
        stock_sites = stock_rx.get(opcode, []) if direction == "rx" and channel == "world" else []
        stock_writes = stock_tx.get(opcode, []) if direction == "tx" and channel == "world" else []
        evidence = [] if group == "protection_envelope" else row["server_sites"]
        behavior = oracles["behavior"].get(f"{direction} {row['name']}", []) if channel == "world" else []
        details = review.get("fields", "") if group != "protection_envelope" else ""
        if not isinstance(details, str):
            details = json.dumps(details, ensure_ascii=False)
        decision = judgment(row, scope, disp, field, behavior)
        shape_mismatches = (row.get("shape_current") or {}).get("different_sizes", {})
        if shape_mismatches:
            remaining = f"Observed body length outside selected contract: {shape_mismatches}."
        elif decision == "gap" and row["client_state"] == "qa_only":
            remaining = "Observed output originates in the QA observer setup. The ordinary client endpoint still needs implementation."
        elif decision == "gap" and field != "discrepancy":
            remaining = "No ordinary client endpoint was confirmed. Paired writer/reader evidence is linked separately."
        elif decision in {"gap", "fields-partial"}:
            remaining = details
        elif decision == "evidence-only" and field == "unreviewed":
            remaining = "Field order and ordinary effect have not been independently compared."
        else:
            remaining = ""
        rows.append({
            "channel": channel, "direction": direction, "opcode": opcode, "hex": row["hex"], "name": row["name"],
            "family": group, "implementation_scope": scope, "applicability": applicability,
            "disposition": disp, "judgment": decision, "client_path": client_path(row),
            "missing_field_or_effect": remaining,
            "partial_group": partial_group(details) if decision == "fields-partial" else None,
            "server_reference_kind": row["reference"], "server_sites": evidence,
            "original_definition": original, "original_rx_registry": stock_sites if group != "protection_envelope" else [],
            "original_tx_write_candidates": stock_writes if group != "protection_envelope" else [],
            "client_state": row["client_state"], "field": field, "field_sites": {
                side: review[side] for side in ("client", "server")
                if side in review and group != "protection_envelope"
            },
            "live_frames": (row.get("current") or {}).get("count", 0),
            "live_shape_frames": (row.get("shape_current") or {}).get("frames_checked", 0),
            "live_shape_discrepancies": shape_mismatches,
            "historical_frames": (row.get("historical") or {}).get("count", 0),
            "fixtures_passed": sorted({test["automation_test"] for test in row["fixtures"] if test["editor_state"] == "Success"})
                if group != "protection_envelope" else [],
            "ordinary_behavior_oracles": behavior,
            "native_field_oracles": oracles["fields"].get(f"{direction} {row['name']}", []) if channel == "world" else [],
            "native_frame_oracles": oracles["frames"].get(f"{direction} {row['name']}", []) if channel == "world" else [],
        })
    keys = {(row["channel"], row["direction"], row["opcode"]) for row in rows}
    if len(keys) != len(rows):
        raise ValueError("Duplicate audit direction")
    missing_directions = set(reference) - {row["opcode"] for row in rows if row["channel"] == "world"}
    if missing_directions != {0}:
        raise ValueError(f"Unexpected missing world IDs {missing_directions}")
    return rows


def counts(rows):
    return {
        "directions": len(rows),
        "live_directions": sum(bool(row["live_frames"]) for row in rows),
        "live_frames": sum(row["live_frames"] for row in rows),
        "historical_only_directions": sum(bool(row["historical_frames"]) and not row["live_frames"] for row in rows),
        "fixture_directions": sum(bool(row["fixtures_passed"]) for row in rows),
        "mapped_native_behavior_directions": sum(bool(row["ordinary_behavior_oracles"]) for row in rows),
        "mapped_native_field_directions": sum(bool(row["native_field_oracles"]) for row in rows),
        "mapped_native_frame_directions": sum(bool(row["native_frame_oracles"]) for row in rows),
        "field": Counter(row["field"] for row in rows),
        "judgment": Counter(row["judgment"] for row in rows),
        "client_path": Counter(row["client_path"] for row in rows),
        "partial_groups": Counter(row["partial_group"] for row in rows if row["partial_group"]),
        "applicability": Counter(row["applicability"] for row in rows),
        "implementation_scope": Counter(row["implementation_scope"] for row in rows),
        "disposition": Counter(row["disposition"] for row in rows),
        "live_shape_frames": sum(row["live_shape_frames"] for row in rows),
        "live_shape_mismatched_frames": sum(sum(row["live_shape_discrepancies"].values()) for row in rows),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--matrix-dir", type=Path, required=True)
    parser.add_argument("--root", type=Path, default=ROOT)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    stock, stock_rx, stock_tx = originals(args.root)
    world = load(args.matrix_dir / "world.json")
    matrix = load(args.matrix_dir / "matrix.json")
    oracles = native_oracles(args.root, matrix, args.matrix_dir / "sources.json")
    rows = reconcile(matrix, world, stock, stock_rx, stock_tx, oracles)
    world_ids = {row["number"] for row in world["rows"]} - {0}
    stock_ids = set(stock) - {0}
    groups = defaultdict(list)
    for row in rows:
        groups[row["family"]].append(row)
    ordinary = [row for row in rows if row["implementation_scope"] == "ordinary_active_or_source_candidate"]
    implemented = [row for row in ordinary if row["client_path"] != "no_regular_path"]
    implementation_groups = defaultdict(Counter)
    for row in ordinary:
        implementation_groups[row["family"]][row["disposition"]] += 1
    out = {
        "schema_version": 1,
        "source": args.matrix_dir.as_posix(),
        "builds": load(args.matrix_dir / "summary.json")["builds_observed"],
        "namespaces": {
            "paired_world_ids": len(world_ids), "original_world_ids": len(stock_ids),
            "shared_world_ids": len(world_ids & stock_ids),
            "name_differences_in_shared_world": sum(row["name"] != stock[row["number"]]["name"]
                for row in world["rows"] if row["number"] in world_ids & stock_ids),
            "paired_only_world_ids": sorted(world_ids - stock_ids), "original_only_world_ids": sorted(stock_ids - world_ids),
            "reserved_zero": 0,
        },
        "summary": counts(rows),
        "by_namespace_direction": {f"{channel}_{direction}": counts(
            [row for row in rows if row["channel"] == channel and row["direction"] == direction])
            for channel in ("world", "auth") for direction in ("tx", "rx")},
        "by_family": {name: counts(group) for name, group in sorted(groups.items())},
        "ordinary_client_paths": dict(Counter(row["client_path"] for row in ordinary)),
        "ordinary_implemented_fields": dict(Counter(row["field"] for row in implemented)),
        "ordinary_without_regular_path": len(ordinary) - len(implemented),
        "live_judgments_by_direction": {f"{channel}_{direction}": Counter(
            row["judgment"] for row in rows if row["channel"] == channel and row["direction"] == direction and row["live_frames"])
            for channel in ("world", "auth") for direction in ("tx", "rx")},
        "ordinary_implementation_by_family": dict(sorted(implementation_groups.items())),
        "rows": rows,
    }
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(json.dumps(out, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"{len(rows)} directions checked, {len(world_ids)} paired world IDs, {len(stock_ids)} original world IDs")


if __name__ == "__main__":
    main()
