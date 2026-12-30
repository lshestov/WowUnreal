#include "LuaApiRegistry.h"
#include "WowLuaVM.h"

void WowLuaApi::InstallUnitMenuGuards(FWowLuaVM& Lua)
{
    Lua.ExecuteString(TEXT(R"LUA(
        local showMenu, clickMenu, updateMenu = UnitPopup_ShowMenu, UnitPopup_OnClick, UnitPopup_OnUpdate
        local confirm = StaticPopupDialogs and StaticPopupDialogs.CONFIRM_GUILD_PROMOTE
        if not (showMenu and clickMenu and updateMenu and confirm) then return end

        local boundUnits = setmetatable({}, {__mode="k"})
        local menuGuilds = setmetatable({}, {__mode="k"})
        local menuMemberships = setmetatable({}, {__mode="k"})
        local menuTeams = setmetatable({}, {__mode="k"})
        local confirmations = setmetatable({}, {__mode="k"})
        local teamDialogs = {
            TEAM_PROMOTE="CONFIRM_TEAM_PROMOTE",
            TEAM_KICK="CONFIRM_TEAM_KICK",
            TEAM_LEAVE="CONFIRM_TEAM_LEAVE",
        }
        local guildLeave = "CONFIRM_GUILD_LEAVE"

        UnitPopup_ShowMenu = function(menu, which, unit, ...)
            local topLevel = UIDROPDOWNMENU_MENU_LEVEL == 1
            local result = showMenu(menu, which, unit, ...)
            if topLevel then
                boundUnits[menu] = unit and {token=unit,guid=UnitGUID(unit)} or nil
                menuGuilds[menu] = which == "FRIEND" and IsGuildLeader() and {id=IdleWowGuildId(), name=menu.name} or nil
                menuMemberships[menu] = which == "FRIEND" and IdleWowGuildId() or nil
                menuTeams[menu] = nil
                if which == "TEAM" and PVPTeamDetails.team and menu.name then
                    local slot = PVPTeamDetails.team
                    local id = IdleWowArenaTeamId(slot)
                    if id then
                        menuTeams[menu] = {slot=slot,id=id,name=menu.name,
                                           member=IdleWowArenaMemberGuid(slot, menu.name)}
                    end
                end
            end
            return result
        end

        -- Party and raid tokens can be rebound while FrameXML keeps the menu open.
        local function unitChanged(menu)
            local bound = boundUnits[menu]
            return bound and (menu.unit ~= bound.token or not bound.guid or UnitGUID(bound.token) ~= bound.guid)
        end
        UnitPopup_OnUpdate = function(...)
            if DropDownList1:IsShown() and unitChanged(UIDROPDOWNMENU_OPEN_MENU) then
                CloseDropDownMenus()
                return
            end
            return updateMenu(...)
        end

        local function canTransfer(guild, name)
            return guild and guild == IdleWowGuildId() and IsGuildLeader() and name and
                   name ~= UnitName("player") and UnitIsInMyGuild(name)
        end

        local function teamCurrent(team, action)
            if not team or team.id ~= IdleWowArenaTeamId(team.slot) then return false end
            if action == "TEAM_LEAVE" then return team.name == UnitName("player") end
            return team.name ~= UnitName("player") and team.member and IsArenaTeamCaptain(team.slot) and
                   team.member == IdleWowArenaMemberGuid(team.slot, team.name)
        end

        local function confirmationCurrent(dialog, binding)
            if binding.action == "GUILD_PROMOTE" then
                return binding.name == dialog.data and canTransfer(binding.guild, binding.name)
            end
            if binding.guild then return binding.guild == IdleWowGuildId() end
            local team = binding.team
            return dialog.data == team.slot and
                   (binding.action == "TEAM_LEAVE" or dialog.data2 == team.name) and
                   teamCurrent(team, binding.action)
        end

        local function protectConfirmation(which)
            local definition = StaticPopupDialogs[which]
            if not definition then return end
            local accept, update, hide = definition.OnAccept, definition.OnUpdate, definition.OnHide
            definition.OnAccept = function(dialog, ...)
                local binding = confirmations[dialog]
                if not binding or confirmationCurrent(dialog, binding) then return accept(dialog, ...) end
            end
            definition.OnUpdate = function(dialog, ...)
                local binding = confirmations[dialog]
                if binding and not confirmationCurrent(dialog, binding) then
                    dialog:Hide()
                    return
                end
                if update then return update(dialog, ...) end
            end
            definition.OnHide = function(dialog, ...)
                confirmations[dialog] = nil
                if hide then return hide(dialog, ...) end
            end
        end
        protectConfirmation("CONFIRM_GUILD_PROMOTE")
        protectConfirmation(guildLeave)
        for _, which in pairs(teamDialogs) do protectConfirmation(which) end

        local function showGuildLeave(menu)
            local guild = menuMemberships[menu]
            if not (guild and guild == IdleWowGuildId() and GuildFrame:IsShown() and
                    menu.name == UnitName("player")) then return end
            local name = GetGuildInfo("player")
            if not name then return end
            local dialog = StaticPopup_Show(guildLeave, name)
            if dialog then confirmations[dialog] = {guild=guild} end
        end

        local function showArenaDialog(menu, action)
            local team = menuTeams[menu]
            if not (team and PVPTeamDetails:IsShown() and PVPTeamDetails.team == team.slot and
                    teamCurrent(team, action)) then return end
            local teamName = GetArenaTeam(team.slot)
            if not teamName then return end
            local dialog
            if action == "TEAM_LEAVE" then
                dialog = StaticPopup_Show(teamDialogs[action], teamName)
            else
                dialog = StaticPopup_Show(teamDialogs[action], team.name, teamName)
            end
            if not dialog then return end
            dialog.data = team.slot
            dialog.data2 = action ~= "TEAM_LEAVE" and team.name or nil
            confirmations[dialog] = {team=team,action=action}
        end

        UnitPopup_OnClick = function(self, ...)
            local menu = UIDROPDOWNMENU_INIT_MENU
            if unitChanged(menu) then
                CloseDropDownMenus()
                return
            end
            local action = self.value
            if action == "GUILD_LEAVE" then return showGuildLeave(menu) end
            if teamDialogs[action] then return showArenaDialog(menu, action) end
            if action ~= "GUILD_PROMOTE" then return clickMenu(self, ...) end

            local guild = menuGuilds[menu]
            if not (guild and guild.name == menu.name and GuildFrame:IsShown() and
                    canTransfer(guild.id, guild.name)) then return end
            local dialog = StaticPopup_Show("CONFIRM_GUILD_PROMOTE", guild.name)
            if dialog then
                dialog.data = guild.name
                confirmations[dialog] = {action=action, guild=guild.id, name=guild.name}
            end
        end
    )LUA"), TEXT("Unit menu guards"));
}
