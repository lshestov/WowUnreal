#pragma once
namespace WowMacroRuntime
{
inline constexpr const char* Source=R"LUA(
local function store(character)
    local key=character and 'IdleWowCharacterMacros' or 'IdleWowAccountMacros'
    if type(_G[key])~='table' then _G[key]={rows={}} end
    if type(_G[key].rows)~='table' then _G[key].rows={} end
    return _G[key]
end
local function row(id)
    if type(id)=='string' then id=GetMacroIndexByName(id) end
    if type(id)~='number' or id<1 or id>54 or id~=math.floor(id) then return end
    return store(id>36).rows[id>36 and id-36 or id],id
end
function _IdleWowMacroByWire(uid)
    for _,character in ipairs({false,true}) do
        for i,value in ipairs(store(character).rows) do
            if value.uid==uid then return value,i+(character and 36 or 0) end
        end
    end
end
function GetNumMacros() return #store(false).rows,#store(true).rows end
function GetMacroIndexByName(name)
    for _,character in ipairs({false,true}) do
        for i,value in ipairs(store(character).rows) do if value.name==name then return i+(character and 36 or 0) end end
    end
    return 0
end
local function validate(name,body)
    if type(name)~='string' or #name==0 or _IdleWowTextLength(name)>16 then error('Macro name must contain 1 to 16 characters',3) end
    if type(body)~='string' or _IdleWowTextLength(body)>255 then error('Macro body exceeds 255 characters',3) end
end
local function icon(value)
    if type(value)=='number' then return GetMacroIconInfo(value) or GetMacroIconInfo(1) end
    if type(value)=='string' and #value>0 then return value end
    return GetMacroIconInfo(1)
end
function CreateMacro(name,image,body,character)
    character=character~=nil and character~=false and character~=0
    body=body or ''; validate(name,body)
    local rows=store(character).rows
    if #rows>=(character and 18 or 36) then error('Macro slots are full',2) end
    local account=store(false)
    local uid=math.max(4096,tonumber(account.nextUid) or 4096)
    if uid>=16777216 then error('Macro identifier space is exhausted',2) end
    account.nextUid=uid+1
    rows[#rows+1]={name=name,icon=icon(image),body=body,uid=uid}
    _IdleWowMacrosChanged()
    return #rows+(character and 36 or 0)
end
function EditMacro(id,name,image,body,character)
    local value,index=row(id); if not value then return end
    name=name or value.name; body=body or value.body; validate(name,body)
    if character~=nil then
        character=character~=false and character~=0
        if character~=(index>36) then
            local destination=store(character).rows
            if #destination>=(character and 18 or 36) then error('Macro slots are full',2) end
            table.remove(store(index>36).rows,index>36 and index-36 or index)
            destination[#destination+1]=value; index=#destination+(character and 36 or 0)
        end
    end
    value.name=name; value.body=body; if image~=nil then value.icon=icon(image) end
    _IdleWowMacrosChanged(); return index
end
function DeleteMacro(id)
    local value,index=row(id); if not value then return end
    table.remove(store(index>36).rows,index>36 and index-36 or index)
    _IdleWowMacrosChanged(value.uid)
end
function GetMacroBody(id) local value=row(id); return value and value.body end

local displayCommands={
    ['/cast']='action', ['/spell']='action', ['/use']='action',
    ['/castsequence']='sequence', ['/castrandom']='random', ['/userandom']='random',
    ['/equip']='equip', ['/eq']='equip', ['/equipslot']='equipslot',
    ['#show']='show', ['#showtooltip']='show',
}

local function displayItem(action)
    local link=action:match('item:(%d+)')
    if link then return tonumber(link) end
    local bag,slot=action:match('^(%d+)%s+(%d+)$')
    if bag then return GetContainerItemID(tonumber(bag),tonumber(slot)) end
    local inventorySlot=action:match('^(%d+)$')
    if inventorySlot then return GetInventoryItemID('player',tonumber(inventorySlot)) end
    return _IdleWowResolveMacroItem(action)
end

local function displayAction(body)
    local action,command,detailed,dynamic,conditional,target
    for line in body:gmatch('[^\r\n]+') do
        local token,args=line:match('^%s*(%S+)%s*(.-)%s*$')
        token=token and token:lower()
        local kind=displayCommands[token]
        if token=='#showtooltip' then detailed=true end
        if kind and args~='' then
            if args=='none' then break end
            if not action then
                local option,unit=SecureCmdOptionParse(args)
                if option and option~='' then action,command,target=option,kind,unit end
            end
            conditional=conditional or args:sub(1,1)=='['
            dynamic=dynamic or conditional or args:match('^%d') or kind=='sequence'
            if kind=='show' or not dynamic then break end
        end
    end
    return action,command,detailed,conditional,target
end

local function resolveDisplayAction(value,action,command)
    if value.spell then return value.spell end
    if value.item then
        local item=_IdleWowResolveMacroItem(tostring(value.item))
        if item then return nil,item end
    end
    if not action then return end

    if command=='sequence' and type(QueryCastSequence)=='function' then
        local _,item,spell=QueryCastSequence(action)
        if item then return nil,displayItem(item) end
        if spell then return _IdleWowResolveMacroSpell(spell) end
        return
    end
    if command=='sequence' then action=action:gsub('^reset=[^%s]+%s*','') end
    if command=='sequence' or command=='random' then action=action:match('^%s*([^,]-)%s*,') or action end
    if command=='equipslot' then action=action:match('^%d+%s+(.+)$') end
    if not action or action=='' then return end
    local item=displayItem(action)
    if item or action:match('^%d') or command=='equip' or command=='equipslot' then return nil,item end
    return _IdleWowResolveMacroSpell(action)
end

local function presentation(value)
    local action,command,detailed,conditional,target=displayAction(value.body)
    local spell,item=resolveDisplayAction(value,action,command)
    return spell,item,detailed,conditional,target
end

function _IdleWowMacroTooltip(wire)
    local value=_IdleWowMacroByWire(wire)
    if not value then return end
    local spell,item,detailed=presentation(value)
    if detailed then return value.name,spell,item end
    return value.name
end

function GetMacroSpell(id)
    local value=row(id); if not value then return end
    local spell=presentation(value)
    if spell then local name,rank=GetSpellInfo(spell); return name,rank,spell end
end
function GetMacroItem(id)
    local value=row(id); if not value then return end
    local _,item=presentation(value)
    if item then local name,link=GetItemInfo(item); return name,link end
end
function SetMacroSpell(id,spell) local value=row(id); if value then value.spell=spell and _IdleWowResolveMacroSpell(tostring(spell)); _IdleWowMacrosChanged() end end
function SetMacroItem(id,item) local value=row(id); if value then value.item=item; _IdleWowMacrosChanged() end end
local function displayIcon(value,spell,item)
    if spell then return select(3,GetSpellInfo(spell)) or value.icon end
    if item then return select(10,GetItemInfo(item)) or value.icon end
    return value.icon
end
function GetMacroInfo(id)
    local value=row(id); if not value then return end
    local texture=value.icon
    if texture==GetMacroIconInfo(1) then
        local spell,item=presentation(value)
        texture=displayIcon(value,spell,item)
    end
    return value.name,texture,value.body
end
function PickupMacro(id) local value=row(id); if value then _IdleWowPickupMacro(value.uid) end end
function SaveMacros() _IdleWowSaveMacros() end
function GetMacroIconIndex(id) local value=row(id); if value then for i=1,GetNumMacroIcons() do if GetMacroIconInfo(i)==value.icon then return i end end end end

local function truth(value) return value~=nil and value~=false and value~=0 end
local function macroInCombat()
    return truth(UnitAffectingCombat('player')) or truth(UnitAffectingCombat('pet'))
end
local function condition(text,target)
    local key,arg=text:match('^([^:]+):?(.*)$'); if not key then return false end; key=key:lower()
    if key:sub(1,1)=='@' then return true end
    if key=='target' then return true end
    local negate=key:sub(1,2)=='no'; if negate then key=key:sub(3) end
    local result
    if key=='exists' then result=UnitExists(target)
    elseif key=='help' then result=UnitCanAssist('player',target)
    elseif key=='harm' then result=UnitCanAttack('player',target)
    elseif key=='dead' then result=UnitIsDeadOrGhost(target)
    elseif key=='party' then result=not truth(UnitIsUnit('player',target)) and UnitInParty(target)
    elseif key=='raid' then result=UnitInRaid(target)
    elseif key=='combat' then result=macroInCombat()
    elseif key=='mod' or key=='modifier' then
        if arg=='' then
            result=IsModifiedClick()
        else
            for value in arg:gmatch('[^/]+') do
                local action=value:match('^%s*(.-)%s*$')
                if action~='' and truth(IsModifiedClick(action)) then result=true; break end
            end
        end
    elseif key=='stance' or key=='form' then
        local form=GetShapeshiftForm()
        if arg=='' then result=form>0 else for value in arg:gmatch('[^/]+') do if tonumber(value)==form then result=true end end end
    elseif key=='pet' then
        result=UnitExists('pet'); if arg~='' then result=false; local name,family=UnitName('pet'),UnitCreatureFamily('pet'); for value in arg:gmatch('[^/]+') do if name and name:lower()==value:lower() or family and family:lower()==value:lower() then result=true end end end
    elseif key=='flyable' then result=IsFlyableArea()
    elseif key=='button' or key=='btn' then
        local button=_IdleWowMacroButton(); local number=({LeftButton=1,RightButton=2,MiddleButton=3,Button4=4,Button5=5})[button] or tonumber(button)
        if arg=='' then result=number~=nil else for value in arg:gmatch('[^/]+') do if tonumber(value)==number or value:lower()==tostring(button):lower() then result=true end end end
    elseif key=='actionbar' or key=='bar' or key=='bonusbar' or key=='spec' then
        local current=key=='bonusbar' and GetBonusBarOffset() or key=='spec' and GetActiveTalentGroup() or GetActionBarPage()
        if arg=='' then result=current and current>0 else for value in arg:gmatch('[^/]+') do if tonumber(value)==current then result=true end end end
    elseif key=='equipped' or key=='worn' then for value in arg:gmatch('[^/]+') do if IsEquippedItemType(value) then result=true end end
    elseif key=='channeling' then
        local name=UnitChannelInfo('player'); result=name~=nil
        if arg~='' then result=false; for value in arg:gmatch('[^/]+') do if name and (name:lower()==value:lower() or name==GetSpellInfo(tonumber(value) or 0)) then result=true end end end
    elseif key=='vehicleui' then result=UnitHasVehicleUI('player')
    elseif key=='unithasvehicleui' then result=UnitHasVehicleUI(target)
    elseif key=='cursor' then local kind=GetCursorInfo(); result=kind~=nil; if arg~='' then result=false; for value in arg:gmatch('[^/]+') do if kind and kind:lower()==value:lower() then result=true end end end
    elseif key=='mounted' then result=IsMounted()
    elseif key=='stealth' then result=IsStealthed()
    elseif key=='swimming' then result=IsSwimming()
    elseif key=='flying' then result=IsFlying()
    elseif key=='indoors' then result=IsIndoors()
    elseif key=='outdoors' then result=IsOutdoors()
    elseif key=='group' then
        if arg=='' then result=GetNumPartyMembers()>0 or GetNumRaidMembers()>0
        else for value in arg:lower():gmatch('[^/]+') do
            if value=='raid' and GetNumRaidMembers()>0 or value=='party' and GetNumPartyMembers()>0 and GetNumRaidMembers()==0 then result=true end
        end end
    else return false end
    result=truth(result); return negate and not result or not negate and result
end
)LUA"
R"LUA(
function SecureCmdOptionParse(options)
    options=tostring(options or '')
    for clause in (options..';'):gmatch('(.-);') do
        clause=clause:match('^%s*(.-)%s*$')
        if clause:sub(1,1)~='[' then return clause end
        local groups={}
        while clause:sub(1,1)=='[' do
            local group,rest=clause:match('^%[(.-)%](.*)$')
            if not group then return end
            groups[#groups+1]=group; clause=rest:match('^%s*(.-)%s*$')
        end
        local action=clause
        for _,group in ipairs(groups) do
            -- The unit used to test predicates is not an explicit command target.
            -- Returning "target" for []/[combat]/[nomod] bypasses modified casts
            -- and changes the original /assist handler's interpretation of its text.
            local target
            for value in group:gmatch('[^,]+') do
                value=value:match('^%s*(.-)%s*$')
                target=value:match('^@([^,%s]+)$') or value:match('^target=([^,%s]+)$') or target
            end
            local valid=true
            for value in group:gmatch('[^,]+') do
                value=value:match('^%s*(.-)%s*$')
                if not value:match('^target=') and not condition(value,target or 'target') then valid=false; break end
            end
            if valid then return action:match('^%s*(.-)%s*$'),target end
        end
    end
end

local running={}
function StopMacro() if running[#running] then running[#running].stop=true end end
function GetRunningMacro() return running[#running] and running[#running].index end
function RunScript(script)
    local fn,message=loadstring(script,'=MacroScript'); if not fn then error(message,2) end
    return fn()
end
local function execute(body,index)
    if type(body)~='string' then return end
    if #running>=8 then error('Macro recursion limit exceeded',2) end
    local current={index=index}; running[#running+1]=current
    local ok,message=pcall(function()
        for line in body:gmatch('[^\r\n]+') do
            if current.stop then break end
            line=line:match('^%s*(.-)%s*$')
            if line:sub(1,1)=='/' then _IdleWowExecuteMacroLine(line) end
        end
    end)
    running[#running]=nil
    if not ok then error(message,2) end
end
function RunMacro(id) local value,index=row(id); if value then execute(value.body,index) end end
function RunMacroText(body)
    if type(body)~='string' or _IdleWowTextLength(body)>1023 then error('Macro text exceeds 1023 characters',2) end
    execute(body)
end
function _IdleWowRunMacroWire(uid) local value,index=_IdleWowMacroByWire(uid); if not value then return false end; execute(value.body,index); return true end

local oldInfo,oldTexture,oldText,oldHas,oldCooldown,oldCount,oldUsable,oldCursor=GetActionInfo,GetActionTexture,GetActionText,HasAction,GetActionCooldown,GetActionCount,IsUsableAction,GetCursorInfo
local oldRange=IsActionInRange
local function actionMacro(slot)
    local kind,uid=oldInfo(slot)
    if kind=='macro' then local value,index=_IdleWowMacroByWire(uid); return value,index,true end
end

local conditionalSlots={}
local conditionListener,lastModifiers,lastCombat
local function conditionState() return _IdleWowModifierMask(),macroInCombat() end
local function refreshConditionalSlots()
    local changed={}
    for slot,previous in pairs(conditionalSlots) do
        local value=actionMacro(slot)
        if not value or value.uid~=previous.uid then
            conditionalSlots[slot]=nil
        else
            local spell,item,_,conditional=presentation(value)
            if not conditional then
                conditionalSlots[slot]=nil
            elseif spell~=previous.spell or item~=previous.item then
                previous.spell,previous.item=spell,item
                changed[#changed+1]=slot
            end
        end
    end
    if not next(conditionalSlots) then conditionListener:Hide() end
    -- FrameXML reads the texture again inside the slot notification.
    for _,slot in ipairs(changed) do _IdleWowMacroSlotChanged(slot) end
end
local function watchConditionalSlot(slot,value,spell,item,conditional)
    slot=tonumber(slot)
    if not slot then return end
    if not conditional then
        if conditionalSlots[slot] then
            conditionalSlots[slot]=nil
            if conditionListener and not next(conditionalSlots) then conditionListener:Hide() end
        end
        return
    end
    local state=conditionalSlots[slot]
    if not state or state.uid~=value.uid or state.body~=value.body then
        conditionalSlots[slot]={uid=value.uid,body=value.body,spell=spell,item=item}
    end
    if not conditionListener and type(CreateFrame)=='function' then
        conditionListener=CreateFrame('Frame',nil,UIParent)
        if not conditionListener then return end
        lastModifiers,lastCombat=conditionState()
        local elapsed=0
        conditionListener:RegisterEvent('PLAYER_TARGET_CHANGED')
        conditionListener:SetScript('OnEvent',refreshConditionalSlots)
        conditionListener:SetScript('OnUpdate',function(_,dt)
            elapsed=elapsed+dt
            if elapsed<0.05 then return end
            elapsed=0
            -- The pet's combat flag can change without a player combat or pet-bar event.
            local modifiers,combat=conditionState()
            if modifiers==lastModifiers and combat==lastCombat then return end
            lastModifiers,lastCombat=modifiers,combat
            refreshConditionalSlots()
        end)
    elseif conditionListener and not conditionListener:IsShown() then
        lastModifiers,lastCombat=conditionState()
        conditionListener:Show()
    end
end

function GetActionInfo(slot)
    local value,index,macro=actionMacro(slot)
    if macro then if value then return 'macro',index end; return end
    return oldInfo(slot)
end
function HasAction(slot) local value,_,macro=actionMacro(slot); if macro then return value~=nil end; return oldHas(slot) end
function GetActionTexture(slot)
    local value,_,macro=actionMacro(slot)
    local automatic=value and value.icon==GetMacroIconInfo(1)
    if value and (automatic or value.body:find('[',1,true)) then
        local spell,item,_,conditional=presentation(value)
        watchConditionalSlot(slot,value,spell,item,conditional)
        return automatic and displayIcon(value,spell,item) or value.icon
    end
    watchConditionalSlot(slot)
    if value then return value.icon end
    if not macro then return oldTexture(slot) end
end
function GetActionText(slot) local value,_,macro=actionMacro(slot); if macro then return value and value.name or '' end; return oldText(slot) end
function GetActionCooldown(slot)
    local value,_,macro=actionMacro(slot)
    if macro then
        if value then
            local spell,item=presentation(value)
            if spell then return GetSpellCooldown(spell) end
            if item then return GetItemCooldown(item) end
        end
        return 0,0,1
    end
    return oldCooldown(slot)
end
function GetActionCount(slot)
    local value,_,macro=actionMacro(slot)
    if not macro then return oldCount(slot) end
    if not value then return 0 end
    local _,item=presentation(value)
    return item and GetItemCount(item) or 0
end
function IsActionInRange(slot,unit)
    local value,_,macro=actionMacro(slot)
    if not macro then return oldRange(slot,unit) end
    if not value then return nil end
    local spell,item,_,_,target=presentation(value)
    if not spell and not item then return nil end
    return _IdleWowMacroActionInRange(spell,item,unit,target)
end
function IsUsableAction(slot) local value,index,macro=actionMacro(slot); if macro then local _,_,spell=GetMacroSpell(index); if spell then return IsUsableSpell(spell) end; return value~=nil,false end; return oldUsable(slot) end
function GetCursorInfo() local kind,id,detail=oldCursor(); if kind=='macro' then local _,index=_IdleWowMacroByWire(id); return kind,index end; return kind,id,detail end
)LUA";
}
