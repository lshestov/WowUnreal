#pragma once
#include "CoreMinimal.h"

// WoW 3.3.5a (build 12340) opcodes — subset used by the client
// Reference: azerothcore-wotlk/src/server/game/Server/Protocol/Opcodes.h
namespace WowOpcode
{
    inline constexpr uint16 CMSG_GMTICKET_CREATE                = 0x0205;
    inline constexpr uint16 SMSG_GMTICKET_CREATE                = 0x0206;
    inline constexpr uint16 CMSG_GMTICKET_UPDATETEXT            = 0x0207;
    inline constexpr uint16 SMSG_GMTICKET_UPDATETEXT            = 0x0208;
    inline constexpr uint16 CMSG_GMTICKET_GETTICKET             = 0x0211;
    inline constexpr uint16 SMSG_GMTICKET_GETTICKET             = 0x0212;
    inline constexpr uint16 CMSG_GMTICKET_DELETETICKET          = 0x0217;
    inline constexpr uint16 SMSG_GMTICKET_DELETETICKET          = 0x0218;
    inline constexpr uint16 CMSG_GMTICKET_SYSTEMSTATUS          = 0x021A;
    inline constexpr uint16 SMSG_GMTICKET_SYSTEMSTATUS          = 0x021B;
    inline constexpr uint16 SMSG_GM_TICKET_STATUS_UPDATE        = 0x0328;
    inline constexpr uint16 SMSG_GMRESPONSE_DB_ERROR            = 0x04EE;
    inline constexpr uint16 SMSG_GMRESPONSE_RECEIVED            = 0x04EF;
    inline constexpr uint16 CMSG_GMSURVEY_SUBMIT               = 0x032A;
    inline constexpr uint16 CMSG_GMRESPONSE_RESOLVE             = 0x04F0;
    inline constexpr uint16 SMSG_GMRESPONSE_STATUS_UPDATE       = 0x04F1;
    inline constexpr uint16 CMSG_GM_REPORT_LAG                  = 0x0502;

    inline constexpr uint16 CMSG_CALENDAR_GET_CALENDAR    = 0x0429;
    inline constexpr uint16 CMSG_CALENDAR_GET_EVENT       = 0x042A;
    inline constexpr uint16 CMSG_CALENDAR_ADD_EVENT       = 0x042D;
    inline constexpr uint16 CMSG_CALENDAR_UPDATE_EVENT    = 0x042E;
    inline constexpr uint16 CMSG_CALENDAR_REMOVE_EVENT    = 0x042F;
    inline constexpr uint16 CMSG_CALENDAR_EVENT_INVITE    = 0x0431;
    inline constexpr uint16 CMSG_CALENDAR_EVENT_RSVP      = 0x0432;
    inline constexpr uint16 CMSG_CALENDAR_EVENT_REMOVE_INVITE = 0x0433;
    inline constexpr uint16 SMSG_CALENDAR_SEND_CALENDAR   = 0x0436;
    inline constexpr uint16 SMSG_CALENDAR_SEND_EVENT      = 0x0437;
    inline constexpr uint16 SMSG_CALENDAR_EVENT_INVITE    = 0x043A;
    inline constexpr uint16 SMSG_CALENDAR_EVENT_INVITE_REMOVED = 0x043B;
    inline constexpr uint16 SMSG_CALENDAR_EVENT_STATUS    = 0x043C;
    inline constexpr uint16 SMSG_CALENDAR_COMMAND_RESULT  = 0x043D;
    inline constexpr uint16 SMSG_CALENDAR_EVENT_INVITE_ALERT = 0x0440;
    inline constexpr uint16 SMSG_CALENDAR_EVENT_INVITE_REMOVED_ALERT = 0x0441;
    inline constexpr uint16 SMSG_CALENDAR_EVENT_REMOVED_ALERT = 0x0443;
    inline constexpr uint16 SMSG_CALENDAR_EVENT_UPDATED_ALERT = 0x0444;
    inline constexpr uint16 CMSG_CALENDAR_GET_NUM_PENDING = 0x0447;
    inline constexpr uint16 SMSG_CALENDAR_SEND_NUM_PENDING= 0x0448;
    inline constexpr uint16 SMSG_CALENDAR_RAID_LOCKOUT_UPDATED = 0x0471;
    inline constexpr uint16 SMSG_CALENDAR_CLEAR_PENDING_ACTION = 0x04BB;
    inline constexpr uint16 CMSG_SET_SAVED_INSTANCE_EXTEND = 0x0292;
    inline constexpr uint16 SMSG_RAID_INSTANCE_INFO = 0x02CC;
    inline constexpr uint16 CMSG_REQUEST_RAID_INFO = 0x02CD;

    // ── Client → Server ──────────────────────────────────────────────────────
    inline constexpr uint16 CMSG_CHAR_CREATE            = 0x0036;
    inline constexpr uint16 CMSG_CHAR_ENUM              = 0x0037;
    inline constexpr uint16 CMSG_CHAR_DELETE            = 0x0038;
    inline constexpr uint16 CMSG_PLAYER_LOGIN           = 0x003D;
    inline constexpr uint16 CMSG_LOGOUT_REQUEST         = 0x004B;
    inline constexpr uint16 SMSG_LOGOUT_RESPONSE        = 0x004C;
    inline constexpr uint16 SMSG_LOGOUT_COMPLETE        = 0x004D;
    inline constexpr uint16 CMSG_LOGOUT_CANCEL          = 0x004E;
    inline constexpr uint16 SMSG_LOGOUT_CANCEL_ACK      = 0x004F;
    inline constexpr uint16 CMSG_SET_SELECTION            = 0x013D;
    inline constexpr uint16 CMSG_MESSAGECHAT            = 0x0095;
    inline constexpr uint16 CMSG_CAST_SPELL             = 0x012E;
    inline constexpr uint16 CMSG_CANCEL_CAST            = 0x012F;
    inline constexpr uint16 CMSG_CANCEL_CHANNELLING     = 0x013B;
    inline constexpr uint16 CMSG_ATTACKSWING            = 0x0141;
    inline constexpr uint16 CMSG_ATTACKSTOP             = 0x0142;
    inline constexpr uint16 SMSG_ATTACKSTART            = 0x0143;
    inline constexpr uint16 SMSG_ATTACKSWING_NOTINRANGE = 0x0145;
    inline constexpr uint16 SMSG_ATTACKSWING_BADFACING  = 0x0146;
    inline constexpr uint16 SMSG_ATTACKSWING_DEADTARGET = 0x0148;
    inline constexpr uint16 SMSG_ATTACKSWING_CANT_ATTACK = 0x0149;
    inline constexpr uint16 SMSG_ATTACKSTOP             = 0x0144;
    inline constexpr uint16 SMSG_CANCEL_AUTO_REPEAT     = 0x029C;
    inline constexpr uint16 CMSG_CANCEL_AUTO_REPEAT_SPELL = 0x026D;
    inline constexpr uint16 CMSG_TEXT_EMOTE             = 0x0104;
    inline constexpr uint16 CMSG_SET_ACTION_BUTTON      = 0x0128;
    inline constexpr uint16 CMSG_AUTH_SESSION            = 0x01ED;
    inline constexpr uint16 CMSG_SET_ACTIVE_MOVER       = 0x026A;
    inline constexpr uint16 CMSG_FAR_SIGHT              = 0x027A;
    inline constexpr uint16 CMSG_MOVE_NOT_ACTIVE_MOVER  = 0x02D1;
    inline constexpr uint16 SMSG_CLIENT_CONTROL_UPDATE = 0x0159;
    inline constexpr uint16 SMSG_MOVE_KNOCK_BACK        = 0x00EF;
    inline constexpr uint16 CMSG_MOVE_KNOCK_BACK_ACK    = 0x00F0;
    inline constexpr uint16 MSG_MOVE_KNOCK_BACK         = 0x00F1;
    inline constexpr uint16 SMSG_PRE_RESURRECT         = 0x0494;
    inline constexpr uint16 SMSG_DURABILITY_DAMAGE_DEATH = 0x02BD;
    inline constexpr uint16 CMSG_MOVE_TIME_SKIPPED      = 0x02CE;
    inline constexpr uint16 CMSG_FORCE_MOVE_ROOT_ACK    = 0x00E9;
    inline constexpr uint16 CMSG_FORCE_MOVE_UNROOT_ACK  = 0x00EB;
    inline constexpr uint16 CMSG_MOVE_HOVER_ACK         = 0x00F6;
    inline constexpr uint16 CMSG_MOVE_FEATHER_FALL_ACK  = 0x02CF;
    inline constexpr uint16 CMSG_MOVE_WATER_WALK_ACK    = 0x02D0;
    inline constexpr uint16 CMSG_MOVE_SET_COLLISION_HGT_ACK = 0x0517;
    inline constexpr uint16 CMSG_MOVE_SET_CAN_FLY_ACK   = 0x0345;
    inline constexpr uint16 CMSG_MOVE_SET_FLY           = 0x0346;
    inline constexpr uint16 CMSG_MOVE_CHNG_TRANSPORT    = 0x038D;
    inline constexpr uint16 CMSG_TIME_SYNC_RESP          = 0x0391;
    inline constexpr uint16 CMSG_KEEP_ALIVE             = 0x0407;
    inline constexpr uint16 CMSG_WORLD_STATE_UI_TIMER_UPDATE = 0x04F6;
    inline constexpr uint16 CMSG_WARDEN_DATA             = 0x02E7;

    // ── Movement (bidirectional MSG) ─────────────────────────────────────────
    inline constexpr uint16 MSG_MOVE_START_FORWARD       = 0x00B5;
    inline constexpr uint16 MSG_MOVE_START_BACKWARD      = 0x00B6;
    inline constexpr uint16 MSG_MOVE_STOP                = 0x00B7;
    inline constexpr uint16 MSG_MOVE_START_STRAFE_LEFT   = 0x00B8;
    inline constexpr uint16 MSG_MOVE_START_STRAFE_RIGHT  = 0x00B9;
    inline constexpr uint16 MSG_MOVE_STOP_STRAFE         = 0x00BA;
    inline constexpr uint16 MSG_MOVE_JUMP                = 0x00BB;
    inline constexpr uint16 MSG_MOVE_START_TURN_LEFT     = 0x00BC;
    inline constexpr uint16 MSG_MOVE_START_TURN_RIGHT    = 0x00BD;
    inline constexpr uint16 MSG_MOVE_STOP_TURN           = 0x00BE;
    inline constexpr uint16 MSG_MOVE_START_PITCH_UP      = 0x00BF;
    inline constexpr uint16 MSG_MOVE_START_PITCH_DOWN    = 0x00C0;
    inline constexpr uint16 MSG_MOVE_STOP_PITCH          = 0x00C1;
    inline constexpr uint16 MSG_MOVE_SET_RUN_MODE        = 0x00C2;
    inline constexpr uint16 MSG_MOVE_SET_WALK_MODE       = 0x00C3;
    inline constexpr uint16 MSG_MOVE_TELEPORT            = 0x00C5;
    inline constexpr uint16 MSG_MOVE_TELEPORT_ACK        = 0x00C7;
    inline constexpr uint16 MSG_MOVE_FALL_LAND           = 0x00C9;
    inline constexpr uint16 MSG_MOVE_START_SWIM          = 0x00CA;
    inline constexpr uint16 MSG_MOVE_STOP_SWIM           = 0x00CB;
    inline constexpr uint16 MSG_MOVE_START_ASCEND        = 0x0359;
    inline constexpr uint16 MSG_MOVE_STOP_ASCEND         = 0x035A;
    inline constexpr uint16 MSG_MOVE_START_DESCEND       = 0x03A7;
    inline constexpr uint16 MSG_MOVE_UPDATE_CAN_FLY      = 0x03AD;
    inline constexpr uint16 MSG_MOVE_SET_RUN_SPEED       = 0x00CD;
    inline constexpr uint16 MSG_MOVE_SET_RUN_BACK_SPEED  = 0x00CF;
    inline constexpr uint16 MSG_MOVE_SET_WALK_SPEED      = 0x00D1;
    inline constexpr uint16 MSG_MOVE_SET_SWIM_SPEED      = 0x00D3;
    inline constexpr uint16 MSG_MOVE_SET_SWIM_BACK_SPEED = 0x00D5;
    inline constexpr uint16 MSG_MOVE_SET_TURN_RATE       = 0x00D8;
    inline constexpr uint16 CMSG_CANCEL_MOUNT_AURA       = 0x0375;
    inline constexpr uint16 CMSG_DISMISS_CRITTER         = 0x048D;
    inline constexpr uint16 MSG_MOVE_SET_FLIGHT_SPEED      = 0x037E;
    inline constexpr uint16 MSG_MOVE_SET_FLIGHT_BACK_SPEED = 0x0380;
    inline constexpr uint16 MSG_MOVE_SET_PITCH_RATE        = 0x045B;
    inline constexpr uint16 MSG_MOVE_SET_FACING          = 0x00DA;
    inline constexpr uint16 MSG_MOVE_SET_PITCH           = 0x00DB;
    inline constexpr uint16 MSG_MOVE_WORLDPORT_ACK       = 0x00DC;
    inline constexpr uint16 MSG_MOVE_ROOT                = 0x00EC;
    inline constexpr uint16 MSG_MOVE_UNROOT              = 0x00ED;
    inline constexpr uint16 MSG_MOVE_HEARTBEAT           = 0x00EE;
    inline constexpr uint16 MSG_MOVE_HOVER               = 0x00F7;
    inline constexpr uint16 MSG_MOVE_FEATHER_FALL        = 0x02B0;
    inline constexpr uint16 MSG_MOVE_WATER_WALK          = 0x02B1;
    inline constexpr uint16 MSG_MOVE_SET_COLLISION_HGT   = 0x0518;

    // ── Server → Client ──────────────────────────────────────────────────────
    inline constexpr uint16 SMSG_MESSAGECHAT             = 0x0096;
    inline constexpr uint16 CMSG_COMPLAIN                = 0x03C7;
    inline constexpr uint16 SMSG_COMPLAIN_RESULT         = 0x03C8;
    inline constexpr uint16 SMSG_FEATURE_SYSTEM_STATUS   = 0x03C9;
    inline constexpr uint16 SMSG_UPDATE_OBJECT           = 0x00A9;
    inline constexpr uint16 SMSG_DESTROY_OBJECT          = 0x00AA;
    inline constexpr uint16 SMSG_GAMEOBJECT_CUSTOM_ANIM = 0x00B3;
    inline constexpr uint16 SMSG_GAMEOBJECT_DESPAWN_ANIM = 0x0215;
    inline constexpr uint16 SMSG_MONSTER_MOVE            = 0x00DD;
    inline constexpr uint16 SMSG_MONSTER_MOVE_TRANSPORT  = 0x02AE;
    inline constexpr uint16 SMSG_BREAK_TARGET           = 0x0152;
    inline constexpr uint16 SMSG_ON_CANCEL_EXPECTED_RIDE_VEHICLE_AURA = 0x049D;
    inline constexpr uint16 CMSG_SPELLCLICK              = 0x03F8;
    inline constexpr uint16 CMSG_REQUEST_VEHICLE_EXIT    = 0x0476;
    inline constexpr uint16 CMSG_REQUEST_VEHICLE_PREV_SEAT = 0x0477;
    inline constexpr uint16 CMSG_REQUEST_VEHICLE_NEXT_SEAT = 0x0478;
    inline constexpr uint16 CMSG_REQUEST_VEHICLE_SWITCH_SEAT = 0x0479;
    inline constexpr uint16 CMSG_CHANGE_SEATS_ON_CONTROLLED_VEHICLE = 0x049B;
    inline constexpr uint16 CMSG_DISMISS_CONTROLLED_VEHICLE = 0x046D;
    inline constexpr uint16 CMSG_MOVE_SPLINE_DONE        = 0x02C9;
    inline constexpr uint16 SMSG_PLAYER_VEHICLE_DATA     = 0x04A7;
    inline constexpr uint16 CMSG_PLAYER_VEHICLE_ENTER    = 0x04A8;
    inline constexpr uint16 CMSG_CONTROLLER_EJECT_PASSENGER = 0x04A9;
    inline constexpr uint16 SMSG_MOVE_WATER_WALK         = 0x00DE;
    inline constexpr uint16 SMSG_MOVE_LAND_WALK          = 0x00DF;
    inline constexpr uint16 SMSG_MOVE_FEATHER_FALL       = 0x00F2;
    inline constexpr uint16 SMSG_MOVE_NORMAL_FALL        = 0x00F3;
    inline constexpr uint16 SMSG_MOVE_SET_HOVER          = 0x00F4;
    inline constexpr uint16 SMSG_MOVE_UNSET_HOVER        = 0x00F5;
    inline constexpr uint16 SMSG_FORCE_MOVE_ROOT        = 0x00E8;
    inline constexpr uint16 SMSG_FORCE_MOVE_UNROOT      = 0x00EA;
    inline constexpr uint16 SMSG_SPLINE_SET_RUN_SPEED    = 0x02FE;
    inline constexpr uint16 SMSG_SPLINE_SET_RUN_BACK_SPEED = 0x02FF;
    inline constexpr uint16 SMSG_SPLINE_SET_SWIM_SPEED   = 0x0300;
    inline constexpr uint16 SMSG_SPLINE_SET_WALK_SPEED   = 0x0301;
    inline constexpr uint16 SMSG_SPLINE_SET_SWIM_BACK_SPEED = 0x0302;
    inline constexpr uint16 SMSG_SPLINE_SET_TURN_RATE    = 0x0303;
    inline constexpr uint16 SMSG_SPLINE_MOVE_UNROOT      = 0x0304;
    inline constexpr uint16 SMSG_SPLINE_MOVE_FEATHER_FALL = 0x0305;
    inline constexpr uint16 SMSG_SPLINE_MOVE_NORMAL_FALL = 0x0306;
    inline constexpr uint16 SMSG_SPLINE_MOVE_SET_HOVER   = 0x0307;
    inline constexpr uint16 SMSG_SPLINE_MOVE_UNSET_HOVER = 0x0308;
    inline constexpr uint16 SMSG_SPLINE_MOVE_WATER_WALK  = 0x0309;
    inline constexpr uint16 SMSG_SPLINE_MOVE_LAND_WALK   = 0x030A;
    inline constexpr uint16 SMSG_SPLINE_MOVE_START_SWIM  = 0x030B;
    inline constexpr uint16 SMSG_SPLINE_MOVE_STOP_SWIM   = 0x030C;
    inline constexpr uint16 SMSG_SPLINE_MOVE_SET_RUN_MODE = 0x030D;
    inline constexpr uint16 SMSG_SPLINE_MOVE_SET_WALK_MODE = 0x030E;
    inline constexpr uint16 SMSG_SPLINE_MOVE_ROOT        = 0x031A;
    inline constexpr uint16 SMSG_SPLINE_MOVE_SET_FLYING   = 0x0422;
    inline constexpr uint16 SMSG_SPLINE_MOVE_UNSET_FLYING = 0x0423;
    inline constexpr uint16 SMSG_SPLINE_MOVE_GRAVITY_DISABLE = 0x04D3;
    inline constexpr uint16 SMSG_SPLINE_MOVE_GRAVITY_ENABLE  = 0x04D4;
    inline constexpr uint16 SMSG_SPLINE_SET_FLIGHT_SPEED = 0x0385;
    inline constexpr uint16 SMSG_SPLINE_SET_FLIGHT_BACK_SPEED = 0x0386;
    inline constexpr uint16 SMSG_SPLINE_SET_PITCH_RATE   = 0x045E;
    inline constexpr uint16 SMSG_MOVE_SET_COLLISION_HGT  = 0x0516;
    inline constexpr uint16 SMSG_MULTIPLE_MOVES          = 0x051E;
    inline constexpr uint16 SMSG_MOVE_SET_CAN_FLY         = 0x0343;
    inline constexpr uint16 SMSG_MOVE_UNSET_CAN_FLY       = 0x0344;
    inline constexpr uint16 SMSG_EMOTE                   = 0x0103;
    inline constexpr uint16 SMSG_TEXT_EMOTE              = 0x0105;
    inline constexpr uint16 SMSG_TRIGGER_CINEMATIC      = 0x00FA;
    inline constexpr uint16 CMSG_NEXT_CINEMATIC_CAMERA  = 0x00FB;
    inline constexpr uint16 CMSG_COMPLETE_CINEMATIC     = 0x00FC;
    inline constexpr uint16 SMSG_TUTORIAL_FLAGS          = 0x00FD;
    inline constexpr uint16 CMSG_TUTORIAL_FLAG           = 0x00FE;
    inline constexpr uint16 CMSG_TUTORIAL_CLEAR          = 0x00FF;
    inline constexpr uint16 CMSG_TUTORIAL_RESET          = 0x0100;
    inline constexpr uint16 SMSG_ACTION_BUTTONS          = 0x0129;
    inline constexpr uint16 SMSG_INITIAL_SPELLS          = 0x012A;
    inline constexpr uint16 SMSG_SET_PROFICIENCY         = 0x0127;
    inline constexpr uint16 SMSG_SPELL_START             = 0x0131;
    inline constexpr uint16 SMSG_SPELL_GO                = 0x0132;
    inline constexpr uint16 SMSG_CONVERT_RUNE            = 0x0486;
    inline constexpr uint16 SMSG_RESYNC_RUNES            = 0x0487;
    inline constexpr uint16 SMSG_ADD_RUNE_POWER          = 0x0488;
    inline constexpr uint16 SMSG_AUTH_CHALLENGE          = 0x01EC;
    inline constexpr uint16 SMSG_AUTH_RESPONSE           = 0x01EE;
    inline constexpr uint16 SMSG_COMPRESSED_UPDATE_OBJECT = 0x01F6;
    inline constexpr uint16 SMSG_DISMOUNT = 0x03AC;
    inline constexpr uint16 SMSG_CLIENTCACHE_VERSION = 0x04AB;
    inline constexpr uint16 SMSG_LEARNED_DANCE_MOVES = 0x0455;
    inline constexpr uint16 SMSG_AI_REACTION = 0x013C;
    inline constexpr uint16 SMSG_HIGHEST_THREAT_UPDATE = 0x0482;
    inline constexpr uint16 SMSG_THREAT_UPDATE = 0x0483;
    inline constexpr uint16 SMSG_THREAT_REMOVE = 0x0484;
    inline constexpr uint16 SMSG_THREAT_CLEAR = 0x0485;
    inline constexpr uint16 SMSG_ACCOUNT_DATA_TIMES      = 0x0209;
    inline constexpr uint16 CMSG_READY_FOR_ACCOUNT_DATA_TIMES = 0x04FF;
    inline constexpr uint16 SMSG_INSTANCE_DIFFICULTY     = 0x033B;
    inline constexpr uint16 SMSG_STANDSTATE_UPDATE       = 0x029D;
    inline constexpr uint16 CMSG_STANDSTATECHANGE        = 0x0101;
    inline constexpr uint16 CMSG_ALTER_APPEARANCE        = 0x0426;
    inline constexpr uint16 SMSG_ENABLE_BARBER_SHOP      = 0x0427;
    inline constexpr uint16 SMSG_BARBER_SHOP_RESULT      = 0x0428;
    inline constexpr uint16 SMSG_CANCEL_COMBAT           = 0x014E;
    inline constexpr uint16 SMSG_PLAY_OBJECT_SOUND       = 0x0278;
    inline constexpr uint16 SMSG_FISH_NOT_HOOKED          = 0x01C8;
    inline constexpr uint16 SMSG_FISH_ESCAPED             = 0x01C9;
    inline constexpr uint16 SMSG_PLAY_SPELL_VISUAL        = 0x01F3;
    inline constexpr uint16 SMSG_PLAY_SPELL_IMPACT        = 0x01F7;
    inline constexpr uint16 SMSG_PLAY_SOUND              = 0x02D2;
    inline constexpr uint16 CMSG_TRAINER_LIST            = 0x01B0;
    inline constexpr uint16 SMSG_TRAINER_LIST            = 0x01B1;
    inline constexpr uint16 CMSG_TRAINER_BUY_SPELL       = 0x01B2;
    inline constexpr uint16 SMSG_TRAINER_BUY_SUCCEEDED   = 0x01B3;
    inline constexpr uint16 SMSG_TRAINER_BUY_FAILED      = 0x01B4;
    inline constexpr uint16 SMSG_SEND_UNLEARN_SPELLS     = 0x041E;
    inline constexpr uint16 SMSG_SPELL_FAILED_OTHER      = 0x02A6;
    inline constexpr uint16 SMSG_LOGIN_SETTIMESPEED      = 0x0042;
    inline constexpr uint16 SMSG_LOGIN_VERIFY_WORLD      = 0x0236;
    inline constexpr uint16 SMSG_ADDON_INFO              = 0x02EF;
    inline constexpr uint16 SMSG_WARDEN_DATA             = 0x02E6;
    inline constexpr uint16 SMSG_MOTD                    = 0x033D;
    inline constexpr uint16 CMSG_QUERY_TIME              = 0x01CE;
    inline constexpr uint16 SMSG_QUERY_TIME_RESPONSE     = 0x01CF;
    inline constexpr uint16 SMSG_TIME_SYNC_REQ           = 0x0390;
    inline constexpr uint16 SMSG_POWER_UPDATE            = 0x0480;
    inline constexpr uint16 SMSG_UPDATE_COMBO_POINTS     = 0x039D;
    inline constexpr uint16 SMSG_AURA_UPDATE_ALL         = 0x0495;
    inline constexpr uint16 SMSG_AURA_UPDATE             = 0x0496;
    inline constexpr uint16 SMSG_ATTACKERSTATEUPDATE     = 0x014A;
    inline constexpr uint16 SMSG_SPELL_FAILURE           = 0x0133;
    inline constexpr uint16 SMSG_CAST_FAILED             = 0x0130;
    inline constexpr uint16 SMSG_PET_CAST_FAILED         = 0x0138;
    inline constexpr uint16 SMSG_SPELL_COOLDOWN          = 0x0134;
    inline constexpr uint16 SMSG_COOLDOWN_EVENT          = 0x0135;
    inline constexpr uint16 SMSG_SET_FLAT_SPELL_MODIFIER = 0x0266;
    inline constexpr uint16 SMSG_SET_PCT_SPELL_MODIFIER  = 0x0267;
    inline constexpr uint16 SMSG_PET_UPDATE_COMBO_POINTS = 0x0492;
    inline constexpr uint16 SMSG_CLEAR_COOLDOWN          = 0x01DE;
    inline constexpr uint16 SMSG_MODIFY_COOLDOWN         = 0x0491;
    inline constexpr uint16 SMSG_CHAR_CREATE              = 0x003A;
    inline constexpr uint16 SMSG_CHAR_ENUM               = 0x003B;
    inline constexpr uint16 SMSG_CHAR_DELETE              = 0x003C;
    inline constexpr uint16 SMSG_TRANSFER_PENDING        = 0x003F;
    inline constexpr uint16 SMSG_TRANSFER_ABORTED        = 0x0040;
    inline constexpr uint16 SMSG_CHARACTER_LOGIN_FAILED  = 0x0041;
    inline constexpr uint16 SMSG_AREA_TRIGGER_MESSAGE    = 0x02B8;
    inline constexpr uint16 SMSG_NEW_WORLD               = 0x003E;
    inline constexpr uint16 CMSG_INSTANCE_LOCK_RESPONSE  = 0x013F;
    inline constexpr uint16 SMSG_INSTANCE_LOCK_WARNING_QUERY = 0x0147;

    // Player progression opcodes
    inline constexpr uint16 SMSG_LEVELUP_INFO            = 0x01D4;
    inline constexpr uint16 SMSG_LOG_XPGAIN              = 0x01D0;
    inline constexpr uint16 SMSG_EXPLORATION_EXPERIENCE  = 0x01F8;
    inline constexpr uint16 SMSG_ENVIRONMENTAL_DAMAGE_LOG = 0x01FC;
    inline constexpr uint16 SMSG_START_MIRROR_TIMER      = 0x01D9;
    inline constexpr uint16 SMSG_PAUSE_MIRROR_TIMER      = 0x01DA;
    inline constexpr uint16 SMSG_STOP_MIRROR_TIMER       = 0x01DB;
    inline constexpr uint16 SMSG_BINDPOINTUPDATE         = 0x0155;
    inline constexpr uint16 SMSG_PLAYERBOUND             = 0x0158;
    inline constexpr uint16 CMSG_BINDER_ACTIVATE         = 0x01B5;
    inline constexpr uint16 SMSG_BINDER_CONFIRM          = 0x02EB;
    inline constexpr uint16 CMSG_PLAYED_TIME             = 0x01CC;
    inline constexpr uint16 SMSG_PLAYED_TIME             = 0x01CD;

    // World state opcodes
    inline constexpr uint16 SMSG_WEATHER                 = 0x02F4;
    inline constexpr uint16 SMSG_INIT_WORLD_STATES       = 0x02C2;
    inline constexpr uint16 SMSG_UPDATE_WORLD_STATE      = 0x02C3;

    // Party opcodes
    inline constexpr uint16 SMSG_PARTY_MEMBER_STATS      = 0x007E;

    // Inventory system opcodes
    inline constexpr uint16 CMSG_USE_ITEM               = 0x00AB;
    inline constexpr uint16 CMSG_OPEN_ITEM              = 0x00AC;
    inline constexpr uint16 SMSG_ITEM_COOLDOWN          = 0x00B0;
    inline constexpr uint16 CMSG_SET_TITLE              = 0x0374;
    inline constexpr uint16 CMSG_AUTOEQUIP_ITEM          = 0x010A;
    inline constexpr uint16 CMSG_AUTOSTORE_BAG_ITEM      = 0x010B;
    inline constexpr uint16 CMSG_SWAP_ITEM               = 0x010C;
    inline constexpr uint16 CMSG_SWAP_INV_ITEM           = 0x010D;
    inline constexpr uint16 CMSG_AUTOEQUIP_ITEM_SLOT     = 0x010F;
    inline constexpr uint16 CMSG_SPLIT_ITEM              = 0x010E;
    inline constexpr uint16 CMSG_AUTOSTORE_LOOT_ITEM     = 0x0108;
    inline constexpr uint16 CMSG_DESTROYITEM             = 0x0111;
    inline constexpr uint16 SMSG_INVENTORY_CHANGE_FAILURE = 0x0112;
    inline constexpr uint16 SMSG_ITEM_TIME_UPDATE       = 0x01EA;
    inline constexpr uint16 SMSG_ITEM_ENCHANT_TIME_UPDATE = 0x01EB;
    inline constexpr uint16 CMSG_CANCEL_TEMP_ENCHANTMENT = 0x0379;
    inline constexpr uint16 CMSG_SET_SHEATHED            = 0x01E0;
    inline constexpr uint16 SMSG_EQUIPMENT_SET_SAVED     = 0x0137;
    inline constexpr uint16 CMSG_DELETEEQUIPMENT_SET     = 0x013E;
    inline constexpr uint16 SMSG_EQUIPMENT_SET_LIST      = 0x04BC;
    inline constexpr uint16 CMSG_EQUIPMENT_SET_SAVE      = 0x04BD;
    inline constexpr uint16 CMSG_EQUIPMENT_SET_USE       = 0x04D5;
    inline constexpr uint16 SMSG_EQUIPMENT_SET_USE_RESULT = 0x04D6;
    inline constexpr uint16 CMSG_LOOT                    = 0x015D;
    inline constexpr uint16 CMSG_LOOT_MONEY              = 0x015E;
    inline constexpr uint16 CMSG_LOOT_RELEASE            = 0x015F;
    inline constexpr uint16 SMSG_LOOT_RESPONSE           = 0x0160;
    inline constexpr uint16 SMSG_LOOT_LIST               = 0x03F9;
    inline constexpr uint16 SMSG_LOOT_RELEASE_RESPONSE   = 0x0161;
    inline constexpr uint16 SMSG_LOOT_REMOVED            = 0x0162;
    inline constexpr uint16 SMSG_LOOT_CLEAR_MONEY        = 0x0165;
    inline constexpr uint16 CMSG_ITEM_QUERY_SINGLE       = 0x0056;
    inline constexpr uint16 SMSG_ITEM_QUERY_SINGLE_RESPONSE = 0x0058;
    inline constexpr uint16 SMSG_ITEM_PUSH_RESULT        = 0x0166;

    // Trade opcodes
    inline constexpr uint16 CMSG_INITIATE_TRADE          = 0x0116;
    inline constexpr uint16 CMSG_BEGIN_TRADE             = 0x0117;
    inline constexpr uint16 CMSG_BUSY_TRADE              = 0x0118;
    inline constexpr uint16 CMSG_IGNORE_TRADE            = 0x0119;
    inline constexpr uint16 CMSG_ACCEPT_TRADE            = 0x011A;
    inline constexpr uint16 CMSG_UNACCEPT_TRADE          = 0x011B;
    inline constexpr uint16 CMSG_CANCEL_TRADE            = 0x011C;
    inline constexpr uint16 CMSG_SET_TRADE_ITEM          = 0x011D;
    inline constexpr uint16 CMSG_CLEAR_TRADE_ITEM        = 0x011E;
    inline constexpr uint16 CMSG_SET_TRADE_GOLD          = 0x011F;
    inline constexpr uint16 SMSG_TRADE_STATUS            = 0x0120;
    inline constexpr uint16 SMSG_TRADE_STATUS_EXTENDED   = 0x0121;

    // Duel opcodes
    inline constexpr uint16 SMSG_DUEL_REQUESTED          = 0x0167;
    inline constexpr uint16 SMSG_DUEL_OUTOFBOUNDS        = 0x0168;
    inline constexpr uint16 SMSG_DUEL_INBOUNDS           = 0x0169;
    inline constexpr uint16 SMSG_DUEL_COMPLETE           = 0x016A;
    inline constexpr uint16 SMSG_DUEL_WINNER             = 0x016B;
    inline constexpr uint16 CMSG_DUEL_ACCEPTED           = 0x016C;
    inline constexpr uint16 CMSG_DUEL_CANCELLED          = 0x016D;
    inline constexpr uint16 SMSG_DUEL_COUNTDOWN          = 0x02B7;

    // Pet opcodes
    inline constexpr uint16 SMSG_PET_TAME_FAILURE       = 0x0173;
    inline constexpr uint16 CMSG_PET_SET_ACTION          = 0x0174;
    inline constexpr uint16 CMSG_PET_ACTION              = 0x0175;
    inline constexpr uint16 CMSG_PET_ABANDON             = 0x0176;
    inline constexpr uint16 CMSG_PET_RENAME              = 0x0177;
    inline constexpr uint16 SMSG_PET_NAME_INVALID        = 0x0178;
    inline constexpr uint16 SMSG_PET_SPELLS              = 0x0179;
    inline constexpr uint16 SMSG_PET_MODE                = 0x017A;
    inline constexpr uint16 SMSG_PET_LEARNED_SPELL       = 0x0499;
    inline constexpr uint16 SMSG_PET_UNLEARNED_SPELL     = 0x049A;
    inline constexpr uint16 CMSG_PET_CAST_SPELL          = 0x01F0;
    inline constexpr uint16 CMSG_REQUEST_PET_INFO        = 0x0279;
    inline constexpr uint16 SMSG_PET_ACTION_FEEDBACK     = 0x02C6;
    inline constexpr uint16 CMSG_PET_STOP_ATTACK         = 0x02EA;
    inline constexpr uint16 CMSG_PET_SPELL_AUTOCAST      = 0x02F3;

    // Vendor opcodes
    inline constexpr uint16 SMSG_LIST_INVENTORY          = 0x019F;
    inline constexpr uint16 CMSG_SELL_ITEM               = 0x01A0;
    inline constexpr uint16 SMSG_SELL_ITEM               = 0x01A1;
    inline constexpr uint16 CMSG_BUY_ITEM                = 0x01A2;
    inline constexpr uint16 CMSG_LIST_INVENTORY          = 0x019E;
    inline constexpr uint16 CMSG_BUY_ITEM_IN_SLOT         = 0x01A3;
    inline constexpr uint16 SMSG_BUY_ITEM                = 0x01A4;
    inline constexpr uint16 SMSG_BUY_FAILED              = 0x01A5;
    inline constexpr uint16 CMSG_BUYBACK_ITEM            = 0x0290;
    inline constexpr uint16 CMSG_REPAIR_ITEM             = 0x02A8;

    // NPC interaction opcodes
    inline constexpr uint16 CMSG_GOSSIP_HELLO            = 0x017B;
    inline constexpr uint16 SMSG_GOSSIP_MESSAGE          = 0x017D;
    inline constexpr uint16 CMSG_GOSSIP_SELECT_OPTION    = 0x017C;
    inline constexpr uint16 SMSG_GOSSIP_COMPLETE         = 0x017E;
    inline constexpr uint16 CMSG_NPC_TEXT_QUERY          = 0x017F;
    inline constexpr uint16 SMSG_NPC_TEXT_UPDATE         = 0x0180;

    // Quest system opcodes
    inline constexpr uint16 CMSG_QUESTGIVER_HELLO        = 0x0184;
    inline constexpr uint16 SMSG_QUESTGIVER_STATUS       = 0x0183;
    inline constexpr uint16 SMSG_QUESTGIVER_QUEST_LIST   = 0x0185;
    inline constexpr uint16 CMSG_QUESTGIVER_QUERY_QUEST = 0x0186;
    inline constexpr uint16 SMSG_QUESTGIVER_QUEST_DETAILS = 0x0188;
    inline constexpr uint16 CMSG_QUESTGIVER_ACCEPT_QUEST = 0x0189;
    inline constexpr uint16 CMSG_QUESTGIVER_COMPLETE_QUEST = 0x018A;
    inline constexpr uint16 SMSG_QUESTGIVER_REQUEST_ITEMS = 0x018B;
    inline constexpr uint16 CMSG_QUESTGIVER_REQUEST_REWARD = 0x018C;
    inline constexpr uint16 SMSG_QUESTGIVER_OFFER_REWARD = 0x018D;
    inline constexpr uint16 CMSG_QUESTGIVER_CHOOSE_REWARD = 0x018E;
    inline constexpr uint16 SMSG_QUESTGIVER_QUEST_INVALID = 0x018F;
    inline constexpr uint16 SMSG_QUESTGIVER_QUEST_COMPLETE = 0x0191;
    inline constexpr uint16 SMSG_QUESTGIVER_QUEST_FAILED = 0x0192;
    inline constexpr uint16 SMSG_QUESTLOG_FULL           = 0x0195;
    inline constexpr uint16 SMSG_QUESTUPDATE_FAILEDTIMER = 0x0197;
    inline constexpr uint16 SMSG_QUEST_UPDATE_COMPLETE   = 0x0198;
    inline constexpr uint16 SMSG_QUEST_UPDATE_ADD_KILL   = 0x0199;
    inline constexpr uint16 CMSG_QUEST_CONFIRM_ACCEPT    = 0x019B;
    inline constexpr uint16 SMSG_QUEST_CONFIRM_ACCEPT    = 0x019C;
    inline constexpr uint16 CMSG_PUSHQUESTTOPARTY        = 0x019D;
    inline constexpr uint16 MSG_QUEST_PUSH_RESULT        = 0x0276;
    inline constexpr uint16 CMSG_QUEST_QUERY             = 0x005C;
    inline constexpr uint16 SMSG_QUEST_QUERY_RESPONSE    = 0x005D;
    inline constexpr uint16 CMSG_PAGE_TEXT_QUERY         = 0x005A;
    inline constexpr uint16 SMSG_PAGE_TEXT_QUERY_RESPONSE = 0x005B;
    inline constexpr uint16 CMSG_READ_ITEM               = 0x00AD;
    inline constexpr uint16 SMSG_READ_ITEM_OK            = 0x00AE;
    inline constexpr uint16 SMSG_READ_ITEM_FAILED        = 0x00AF;
    inline constexpr uint16 CMSG_SOCKET_GEMS             = 0x0347;
    inline constexpr uint16 SMSG_SOCKET_GEMS_RESULT       = 0x050B;
    inline constexpr uint16 SMSG_GAMEOBJECT_PAGETEXT      = 0x01DF;
    inline constexpr uint16 CMSG_QUERY_QUESTS_COMPLETED  = 0x0500;
    inline constexpr uint16 SMSG_QUERY_QUESTS_COMPLETED_RESPONSE = 0x0501;

    inline constexpr uint16 SMSG_TOTEM_CREATED          = 0x0413;
    inline constexpr uint16 CMSG_TOTEM_DESTROYED         = 0x0414;

    // Talent system opcodes
    inline constexpr uint16 SMSG_LEARNED_SPELL           = 0x012B;
    inline constexpr uint16 SMSG_SUPERCEDED_SPELL        = 0x012C;
    inline constexpr uint16 SMSG_REMOVED_SPELL           = 0x0203;
    inline constexpr uint16 CMSG_LEARN_TALENT            = 0x0251;
    inline constexpr uint16 SMSG_TALENTS_INFO            = 0x04C0;
    inline constexpr uint16 CMSG_LEARN_TALENTS_MULTIPLE  = 0x04C1;

    // Guild and arena charters
    inline constexpr uint16 CMSG_PETITION_SHOWLIST          = 0x01BB;
    inline constexpr uint16 SMSG_PETITION_SHOWLIST          = 0x01BC;
    inline constexpr uint16 CMSG_PETITION_BUY               = 0x01BD;
    inline constexpr uint16 CMSG_PETITION_SHOW_SIGNATURES   = 0x01BE;
    inline constexpr uint16 SMSG_PETITION_SHOW_SIGNATURES   = 0x01BF;
    inline constexpr uint16 CMSG_PETITION_SIGN              = 0x01C0;
    inline constexpr uint16 SMSG_PETITION_SIGN_RESULTS      = 0x01C1;
    inline constexpr uint16 MSG_PETITION_DECLINE            = 0x01C2;
    inline constexpr uint16 CMSG_OFFER_PETITION             = 0x01C3;
    inline constexpr uint16 CMSG_TURN_IN_PETITION           = 0x01C4;
    inline constexpr uint16 SMSG_TURN_IN_PETITION_RESULTS   = 0x01C5;
    inline constexpr uint16 CMSG_PETITION_QUERY             = 0x01C6;
    inline constexpr uint16 SMSG_PETITION_QUERY_RESPONSE    = 0x01C7;
    inline constexpr uint16 MSG_PETITION_RENAME             = 0x02C1;
    inline constexpr uint16 SMSG_OFFER_PETITION_ERROR      = 0x038F;

    // ── Social / Guild / Friends ────────────────────────────────────────────────
    inline constexpr uint16 SMSG_FRIEND_LIST             = 0x0067;
    inline constexpr uint16 SMSG_FRIEND_STATUS           = 0x0068;
    inline constexpr uint16 CMSG_FRIEND_LIST             = 0x0066;
    inline constexpr uint16 CMSG_ADD_FRIEND              = 0x0069;
    inline constexpr uint16 CMSG_DEL_FRIEND              = 0x006A;
    inline constexpr uint16 CMSG_ADD_IGNORE              = 0x006C;
    inline constexpr uint16 CMSG_DEL_IGNORE              = 0x006D;
    inline constexpr uint16 CMSG_SET_CONTACT_NOTES       = 0x006B;
    inline constexpr uint16 CMSG_GUILD_INFO              = 0x0087;
    inline constexpr uint16 SMSG_GUILD_INFO              = 0x0088;
    inline constexpr uint16 SMSG_GUILD_ROSTER            = 0x008A;
    inline constexpr uint16 SMSG_GUILD_EVENT             = 0x0092;
    inline constexpr uint16 CMSG_GUILD_ROSTER            = 0x0089;
    inline constexpr uint16 CMSG_GUILD_BANKER_ACTIVATE   = 0x03E6;
    inline constexpr uint16 CMSG_GUILD_BANK_QUERY_TAB    = 0x03E7;
    inline constexpr uint16 SMSG_GUILD_BANK_LIST         = 0x03E8;
    inline constexpr uint16 CMSG_GUILD_BANK_SWAP_ITEMS   = 0x03E9;
    inline constexpr uint16 CMSG_GUILD_BANK_BUY_TAB      = 0x03EA;
    inline constexpr uint16 CMSG_GUILD_BANK_UPDATE_TAB   = 0x03EB;
    inline constexpr uint16 CMSG_GUILD_BANK_DEPOSIT_MONEY = 0x03EC;
    inline constexpr uint16 CMSG_GUILD_BANK_WITHDRAW_MONEY = 0x03ED;
    inline constexpr uint16 MSG_GUILD_BANK_LOG_QUERY    = 0x03EE;
    inline constexpr uint16 MSG_GUILD_PERMISSIONS        = 0x03FD;
    inline constexpr uint16 MSG_GUILD_BANK_MONEY_WITHDRAWN = 0x03FE;
    inline constexpr uint16 MSG_QUERY_GUILD_BANK_TEXT    = 0x040A;
    inline constexpr uint16 CMSG_SET_GUILD_BANK_TEXT     = 0x040B;
    inline constexpr uint16 SMSG_CHANNEL_NOTIFY          = 0x0099;
    inline constexpr uint16 CMSG_DECLINE_CHANNEL_INVITE  = 0x0410;
    inline constexpr uint16 SMSG_WHO                     = 0x0063;
    inline constexpr uint16 MSG_RANDOM_ROLL              = 0x01FB;
    inline constexpr uint16 CMSG_TOGGLE_PVP              = 0x0253;
    inline constexpr uint16 CMSG_CANCEL_AURA              = 0x0136;
    inline constexpr uint16 CMSG_AREA_SPIRIT_HEALER_QUERY  = 0x02E2;
    inline constexpr uint16 CMSG_AREA_SPIRIT_HEALER_QUEUE  = 0x02E3;
    inline constexpr uint16 SMSG_AREA_SPIRIT_HEALER_TIME   = 0x02E4;
    inline constexpr uint16 CMSG_SPIRIT_HEALER_ACTIVATE   = 0x021C;
    inline constexpr uint16 SMSG_SPIRIT_HEALER_CONFIRM   = 0x0222;
    inline constexpr uint16 CMSG_ITEM_TEXT_QUERY         = 0x0243;
    inline constexpr uint16 SMSG_ITEM_TEXT_QUERY_RESPONSE = 0x0244;
    inline constexpr uint16 CMSG_OPT_OUT_OF_LOOT         = 0x0409;
    inline constexpr uint16 CMSG_WHO                     = 0x0062;
    inline constexpr uint16 SMSG_GROUP_LIST              = 0x007D;
    inline constexpr uint16 SMSG_PARTY_COMMAND_RESULT    = 0x007F;
    inline constexpr uint16 SMSG_NAME_QUERY_RESPONSE     = 0x0051;
    inline constexpr uint16 CMSG_PET_NAME_QUERY          = 0x0052;
    inline constexpr uint16 SMSG_PET_NAME_QUERY_RESPONSE = 0x0053;
    inline constexpr uint16 SMSG_CREATURE_QUERY_RESPONSE = 0x0061;
    inline constexpr uint16 CMSG_GROUP_INVITE            = 0x006E;
    inline constexpr uint16 SMSG_GROUP_INVITE            = 0x006F;
    inline constexpr uint16 CMSG_GROUP_ACCEPT            = 0x0072;
    inline constexpr uint16 CMSG_GROUP_DECLINE           = 0x0073;
    inline constexpr uint16 SMSG_GROUP_DECLINE           = 0x0074;
    inline constexpr uint16 CMSG_GROUP_UNINVITE          = 0x0075;
    inline constexpr uint16 SMSG_GROUP_UNINVITE          = 0x0077;
    inline constexpr uint16 CMSG_GROUP_DISBAND           = 0x007B;
    inline constexpr uint16 SMSG_RAID_GROUP_ONLY         = 0x0286;
    inline constexpr uint16 MSG_RAID_TARGET_UPDATE       = 0x0321;
    inline constexpr uint16 MSG_RAID_READY_CHECK         = 0x0322;
    inline constexpr uint16 MSG_RAID_READY_CHECK_CONFIRM = 0x03AE;
    inline constexpr uint16 MSG_RAID_READY_CHECK_FINISHED = 0x03C6;
    inline constexpr uint16 SMSG_RAID_READY_CHECK_ERROR  = 0x0408;
    inline constexpr uint16 CMSG_NAME_QUERY              = 0x0050;
    inline constexpr uint16 CMSG_CREATURE_QUERY          = 0x0060;

    // ── Taxi / Flight Path System ───────────────────────────────────────────
    inline constexpr uint16 SMSG_SHOWTAXINODES          = 0x01A9;
    inline constexpr uint16 SMSG_ACTIVATETAXIREPLY      = 0x01AE;
    inline constexpr uint16 CMSG_ACTIVATETAXI           = 0x01AD;
    inline constexpr uint16 SMSG_NEW_TAXI_PATH          = 0x01AF;
    inline constexpr uint16 CMSG_TAXINODE_STATUS_QUERY = 0x01AA;
    inline constexpr uint16 SMSG_TAXINODE_STATUS        = 0x01AB;
    inline constexpr uint16 SMSG_BATTLEGROUND_PLAYER_JOINED = 0x02EC;
    inline constexpr uint16 SMSG_BATTLEGROUND_PLAYER_LEFT = 0x02ED;
    inline constexpr uint16 SMSG_ARENA_UNIT_DESTROYED   = 0x04C7;
    inline constexpr uint16 CMSG_RESET_INSTANCES        = 0x031D;
    inline constexpr uint16 SMSG_INSTANCE_RESET         = 0x031E;
    inline constexpr uint16 SMSG_INSTANCE_RESET_FAILED  = 0x031F;
    inline constexpr uint16 SMSG_UPDATE_LAST_INSTANCE   = 0x0320;
    inline constexpr uint16 SMSG_UPDATE_INSTANCE_OWNERSHIP = 0x032B;
    inline constexpr uint16 CMSG_ACTIVATETAXIEXPRESS    = 0x0312;

    // ── Death / Corpse / Resurrection ────────────────────────────────────────
    inline constexpr uint16 CMSG_REPOP_REQUEST          = 0x015A;
    inline constexpr uint16 CMSG_RECLAIM_CORPSE         = 0x01D2;
    inline constexpr uint16 CMSG_SELF_RES               = 0x02B3;
    inline constexpr uint16 SMSG_CORPSE_RECLAIM_DELAY   = 0x0269;
    inline constexpr uint16 CMSG_SET_AMMO = 0x0268;
    inline constexpr uint16 MSG_LIST_STABLED_PETS = 0x026F;
    inline constexpr uint16 CMSG_STABLE_PET = 0x0270;
    inline constexpr uint16 CMSG_UNSTABLE_PET = 0x0271;
    inline constexpr uint16 CMSG_BUY_STABLE_SLOT = 0x0272;
    inline constexpr uint16 SMSG_STABLE_RESULT = 0x0273;
    inline constexpr uint16 CMSG_STABLE_SWAP_PET = 0x0275;
    inline constexpr uint16 MSG_TALENT_WIPE_CONFIRM = 0x02AA;
    inline constexpr uint16 SMSG_SUMMON_REQUEST = 0x02AB;
    inline constexpr uint16 CMSG_SUMMON_RESPONSE = 0x02AC;
    inline constexpr uint16 SMSG_RESURRECT_REQUEST      = 0x015B;
    inline constexpr uint16 CMSG_RESURRECT_RESPONSE     = 0x015C;

    // ── Mail System ─────────────────────────────────────────────────────────
    inline constexpr uint16 CMSG_SEND_MAIL             = 0x0238;
    inline constexpr uint16 CMSG_GET_MAIL_LIST         = 0x023A;
    inline constexpr uint16 SMSG_MAIL_LIST_RESULT      = 0x023B;
    inline constexpr uint16 SMSG_SHOW_MAILBOX          = 0x0297;

    inline constexpr uint16 MSG_AUCTION_HELLO                  = 0x0255;
    inline constexpr uint16 CMSG_AUCTION_SELL_ITEM             = 0x0256;
    inline constexpr uint16 CMSG_AUCTION_REMOVE_ITEM           = 0x0257;
    inline constexpr uint16 CMSG_AUCTION_LIST_ITEMS            = 0x0258;
    inline constexpr uint16 CMSG_AUCTION_LIST_OWNER_ITEMS      = 0x0259;
    inline constexpr uint16 CMSG_AUCTION_PLACE_BID             = 0x025A;
    inline constexpr uint16 SMSG_AUCTION_COMMAND_RESULT       = 0x025B;
    inline constexpr uint16 SMSG_AUCTION_LIST_RESULT          = 0x025C;
    inline constexpr uint16 SMSG_AUCTION_OWNER_LIST_RESULT    = 0x025D;
    inline constexpr uint16 SMSG_AUCTION_BIDDER_NOTIFICATION  = 0x025E;
    inline constexpr uint16 SMSG_AUCTION_OWNER_NOTIFICATION   = 0x025F;
    inline constexpr uint16 CMSG_AUCTION_LIST_BIDDER_ITEMS     = 0x0264;
    inline constexpr uint16 SMSG_AUCTION_BIDDER_LIST_RESULT   = 0x0265;
    inline constexpr uint16 SMSG_AUCTION_REMOVED_NOTIFICATION = 0x028D;
    inline constexpr uint16 CMSG_AUCTION_LIST_PENDING_SALES    = 0x048F;
    inline constexpr uint16 SMSG_AUCTION_LIST_PENDING_SALES   = 0x0490;

    // ── GameObject Interaction ─────────────────────────────────────────────
    inline constexpr uint16 CMSG_GAMEOBJ_USE           = 0x00B1;
    inline constexpr uint16 CMSG_GAMEOBJ_REPORT_USE    = 0x0481;
    inline constexpr uint16 CMSG_AREATRIGGER           = 0x00B4;

    // ── Bank System ────────────────────────────────────────────────────────
    inline constexpr uint16 CMSG_BANKER_ACTIVATE       = 0x01B7;
    inline constexpr uint16 SMSG_SHOW_BANK             = 0x01B8;

    // Auth result codes
    inline constexpr uint8 AUTH_OK = 0x0C;

    // Helper to check if an opcode is a movement MSG
    inline bool IsMovementOpcode(uint16 Op)
    {
        return (Op >= MSG_MOVE_START_FORWARD && Op <= MSG_MOVE_SET_PITCH)
            || Op == MSG_MOVE_START_ASCEND || Op == MSG_MOVE_STOP_ASCEND || Op == MSG_MOVE_START_DESCEND
            || Op == MSG_MOVE_UPDATE_CAN_FLY || Op == CMSG_MOVE_SET_FLY
            || Op == MSG_MOVE_ROOT || Op == MSG_MOVE_UNROOT || Op == MSG_MOVE_HEARTBEAT;
    }

    // Opcode name for logging
    const TCHAR* GetName(uint16 Opcode);
}
