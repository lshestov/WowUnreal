#include "WowEventSystem.h"
#include "WowFrameTypes.h"
#include "WowLuaVM.h"
#include "LuaApi/LuaApiRegistry.h"

#if __has_include("lua.h")
extern "C" {
#include "lua.h"
#include "lauxlib.h"
}

namespace
{
// Per-VM closures retain only playing groups. No addon globals or source overrides.
const char* AnimationRuntime=R"LUA(
local active={}
local poses={}
local function callback(o,event,...)
    local f=o.scripts[event]; if f then f(o,...) end
end
local common={}
function common:GetName() return self.__name end
function common:GetParent() return self.parent end
function common:GetRegionParent() return self.kind=='AnimationGroup' and self.parent or self.parent.parent end
function common:GetObjectType() return self.kind end
function common:IsObjectType(t) return t==self.kind or (self.kind~='AnimationGroup' and t=='Animation') end
function common:SetScript(event,f) self.scripts[event]=f end
function common:GetScript(event) return self.scripts[event] end
function common:HookScript(event,f)
    local old=self.scripts[event]; self.scripts[event]=function(...) if old then old(...) end; f(...) end
end
local anim=setmetatable({}, {__index=common}); anim.__index=anim
function anim:SetDuration(v) self.duration=math.max(0,tonumber(v) or 0) end
function anim:GetDuration() return self.duration end
function anim:SetStartDelay(v) self.startDelay=math.max(0,tonumber(v) or 0) end
function anim:GetStartDelay() return self.startDelay end
function anim:SetEndDelay(v) self.endDelay=math.max(0,tonumber(v) or 0) end
function anim:GetEndDelay() return self.endDelay end
function anim:SetOrder(v) self.order=math.max(1,math.floor(v)) end
function anim:GetOrder() return self.order end
function anim:SetOffset(x,y) self.x=x; self.y=y end
function anim:GetOffset() return self.x,self.y end
function anim:SetChange(v) self.change=v end
function anim:GetChange() return self.change end
function anim:SetSmoothing(v) self.smoothing=v end
function anim:GetSmoothing() return self.smoothing end
function anim:Play() self.parent:Play() end
function anim:Stop() self.parent:Stop() end
function anim:Pause() self.parent:Pause() end
function anim:IsPlaying() return self.parent:IsPlaying() and self.started==true and not self.finished end
function anim:IsStopped() return self.parent:IsStopped() end
function anim:IsPaused() return self.parent:IsPaused() end
function anim:GetProgress() return self.progress or 0 end
function anim:GetSmoothProgress() return self.smoothProgress or 0 end
function anim:SetSmoothProgress(v) self.smoothProgress=assert(tonumber(v),'Expected animation progress') end
local group=setmetatable({}, {__index=common}); group.__index=group
local function named(o,parent,name,key)
    o.parent=parent
    if name and name~='' then
        o.__name=name
        if name:sub(1,7):lower()=='$parent' then
            local ancestor,ownerName=parent,'Top'
            while ancestor do
                local candidate=ancestor:GetName()
                if candidate and candidate~='' then ownerName=candidate; break end
                ancestor=ancestor:GetParent()
            end
            o.__name=ownerName..name:sub(8)
        end
        _G[o.__name]=o
    end
    if key and key~='' then parent[key]=o end
end
local function applyPose(region)
    local pose=poses[region]
    if not pose then return end
    local alpha,x,y=pose.baseAlpha or 0,0,0
    local hasAlpha,hasTranslation=false,false
    for _,g in ipairs(region.__animationGroups) do
        if g.alphaContribution~=nil then
            alpha=alpha+g.alphaContribution
            hasAlpha=true
        end
        if g.translationX~=nil then
            x=x+g.translationX
            y=y+g.translationY
            hasTranslation=true
        end
    end
    if pose.baseAlpha~=nil then
        alpha=math.max(0,math.min(1,alpha))
        if region:GetAlpha()~=alpha then region:SetAlpha(alpha) end
        if not hasAlpha then pose.baseAlpha=nil end
    end
    if pose.points then
        if x~=pose.x or y~=pose.y then
            region:ClearAllPoints()
            for _,p in ipairs(pose.points) do region:SetPoint(p[1],p[2],p[3],p[4]+x,p[5]+y) end
            pose.x,pose.y=x,y
        end
        if not hasTranslation then pose.points=nil end
    end
    if not hasAlpha and not hasTranslation then poses[region]=nil end
end
local function attachPose(g)
    local region=g.parent
    for _,a in ipairs(g.children) do
        if a.kind=='Alpha' then g.alphaContribution=0
        elseif a.kind=='Translation' then g.translationX,g.translationY=0,0 end
    end
    if g.alphaContribution==nil and g.translationX==nil then return end
    local pose=poses[region] or {}
    poses[region]=pose
    if g.alphaContribution~=nil and pose.baseAlpha==nil then pose.baseAlpha=region:GetAlpha() end
    if g.translationX~=nil and not pose.points then
        pose.points={}; pose.x,pose.y=0,0
        for i=1,region:GetNumPoints() do pose.points[i]={region:GetPoint(i)} end
    end
end
local function detachPose(g)
    if g.alphaContribution==nil and g.translationX==nil then return end
    g.alphaContribution,g.translationX,g.translationY=nil,nil,nil
    applyPose(g.parent)
end
function group:CreateAnimation(kind,name,template,order)
    kind=kind or 'Animation'
    assert(kind=='Animation' or kind=='Alpha' or kind=='Translation','Unsupported animation type: '..tostring(kind))
    local a=setmetatable({kind=kind,duration=0,startDelay=0,endDelay=0,order=order or 1,
        change=0,x=0,y=0,smoothing='NONE',scripts={}},anim)
    named(a,self,name); self.children[#self.children+1]=a; return a
end
function group:GetAnimations() return unpack(self.children) end
function group:SetLooping(v) self.looping=v end
function group:GetLooping() return self.looping end
local function animationDuration(a)
    return a.startDelay+a.duration+a.endDelay
end
local function schedule(g)
    local orders,keys,stages={},{},{}
    for _,a in ipairs(g.children) do
        if not orders[a.order] then
            orders[a.order]={}
            keys[#keys+1]=a.order
        end
        local stage=orders[a.order]
        stage[#stage+1]=a
    end
    table.sort(keys)
    for _,k in ipairs(keys) do stages[#stages+1]=orders[k] end
    return stages
end
local function totalDuration(stages)
    local duration=0
    for _,stage in ipairs(stages) do
        local longest=0
        for _,a in ipairs(stage) do longest=math.max(longest,animationDuration(a)) end
        duration=duration+longest
    end
    return duration
end
function group:GetDuration() return totalDuration(schedule(self)) end
function group:IsPlaying() return self.playing==true end
function group:IsStopped() return not self.playing and not self.paused end
function group:IsPaused() return self.paused==true end
local function playing(g,version) return g.playing and g.version==version end
local function resetPass(g)
    g.stage=g.reverse and #g.stages or 1
    for _,a in ipairs(g.children) do
        a.elapsed=0; a.progress=0; a.started=false; a.finished=false; a.sampled=false
    end
end
local function startStage(g,backwards,version)
    local stage=g.stages[g.stage]
    for i=1,#stage do
        local a=stage[backwards and #stage+1-i or i]
        if not a.finished then
            a.started=true
            callback(a,'OnPlay')
            if not playing(g,version) then return end
        end
    end
end
function group:Pause()
    if self.playing then
        self.playing=false; self.paused=true; active[self]=nil; self.version=(self.version or 0)+1
        for _,a in ipairs(self.children) do if a.started and not a.finished then callback(a,'OnPause') end end
        callback(self,'OnPause')
    end
end
function group:Stop()
    if not self.playing and not self.paused then return end
    self.playing=false; self.paused=false; active[self]=nil
    self.version=(self.version or 0)+1
    self.finishRequested=false
    detachPose(self)
    for _,a in ipairs(self.children) do if a.started and not a.finished then callback(a,'OnStop') end end
    callback(self,'OnStop')
end
function group:Finish()
    if (self.playing or self.paused) and self:GetDuration()>.0001 then self.finishRequested=true end
end
function group:Play()
    if self.playing or #self.children==0 then return end
    self.version=(self.version or 0)+1
    local version=self.version
    if not self.paused then
        attachPose(self)
        self.stages=schedule(self); self.reverse=false; self.finishRequested=false
        for _,a in ipairs(self.children) do a.smoothProgress=0 end
        resetPass(self)
    end
    self.paused=false; self.playing=true; active[self]=true
    startStage(self,self.reverse,version)
    if playing(self,version) then callback(self,'OnPlay') end
end
local function applyAnimationPose(g)
    if g.alphaContribution==nil and g.translationX==nil then return end
    local alpha,x,y=0,0,0
    for _,a in ipairs(g.children) do
        local v=a.sampled and a.smoothProgress or (g.reverse and 1 or 0)
        if a.kind=='Alpha' then alpha=alpha+a.change*v
        elseif a.kind=='Translation' then x=x+a.x*v; y=y+a.y*v end
    end
    if g.alphaContribution~=nil then g.alphaContribution=alpha end
    if g.translationX~=nil then g.translationX,g.translationY=x,y end
    applyPose(g.parent)
end
local function sample(a,reverse,total)
    local delay=reverse and a.endDelay or a.startDelay
    local v=1
    if a.elapsed<total and a.duration>=.00000023841858 then
        v=math.max(0,math.min(1,(a.elapsed-delay)/a.duration))
    end
    a.progress=v
    if reverse then v=1-v end
    if a.smoothing=='IN' then v=1-math.cos(v*math.pi*.5)
    elseif a.smoothing=='OUT' then v=math.sin(v*math.pi*.5)
    elseif a.smoothing=='IN_OUT' then v=.5-.5*math.cos(v*math.pi) end
    a.smoothProgress=v; a.sampled=true
end
local function updateStage(g,remaining,version)
    local stage=g.stages[g.stage]
    local consumed,finished=0,true
    for i=1,#stage do
        local a=stage[g.reverse and #stage+1-i or i]
        if not a.finished then
            local total=animationDuration(a)
            local elapsed=math.min(total,a.elapsed+remaining)
            consumed=math.max(consumed,elapsed-a.elapsed)
            a.elapsed=elapsed
            sample(a,g.reverse,total)
            callback(a,'OnUpdate',remaining)
            if not playing(g,version) then return consumed,false end
            if elapsed>=total then
                a.finished=true
                if a.scripts.OnFinished then
                    applyAnimationPose(g)
                    callback(a,'OnFinished')
                    if not playing(g,version) then return consumed,false end
                end
            else
                finished=false
            end
        end
    end
    applyAnimationPose(g)
    return consumed,finished
end
local function advanceStage(g,delta,version)
    local nextStage=g.stage+(g.reverse and -1 or 1)
    if g.stages[nextStage] then
        g.stage=nextStage
        startStage(g,false,version)
    elseif g.finishRequested or (g.looping~='REPEAT' and g.looping~='BOUNCE') then
        local requested=g.finishRequested
        callback(g,'OnUpdate',delta)
        if not playing(g,version) then return end
        g.playing=false; g.finishRequested=false; active[g]=nil
        detachPose(g)
        callback(g,'OnFinished',requested==true)
    else
        if g.looping=='BOUNCE' then g.reverse=not g.reverse end
        resetPass(g)
        startStage(g,false,version)
        if playing(g,version) then callback(g,'OnLoop',g.reverse and 'REVERSE' or 'FORWARD') end
    end
end
local function update(g,delta)
    local version=g.version
    if totalDuration(g.stages)<=.0001 then return end
    local remaining=math.min(60,math.max(0,delta))
    -- Limit script work for add-on loops with tiny positive durations.
    for _=1,1024 do
        local consumed,finished=updateStage(g,remaining,version)
        if not playing(g,version) then return end
        if not finished then break end
        remaining=remaining-consumed
        advanceStage(g,delta,version)
        if not playing(g,version) then return end
        if remaining<=.0001 then break end
    end
    callback(g,'OnUpdate',delta)
end
local function create(parent,name,key)
    local g=setmetatable({kind='AnimationGroup',children={},scripts={},looping='NONE'},group)
    named(g,parent,name,key); parent.__animationGroups=parent.__animationGroups or {}; table.insert(parent.__animationGroups,g); return g
end
local function tick(delta)
    local snapshot={}; for g in pairs(active) do snapshot[#snapshot+1]=g; snapshot[#snapshot+1]=g.version end
    for i=1,#snapshot,2 do
        if playing(snapshot[i],snapshot[i+1]) then update(snapshot[i],delta) end
    end
end
return create,tick
)LUA";

void PopulateAnimation(lua_State* L,const FWowAnimationDef& Def)
{
    const int32 Object=lua_gettop(L);
    const auto Number=[&](const char* Key,double Value) { lua_pushnumber(L,Value); lua_setfield(L,Object,Key); };
    const auto String=[&](const char* Key,const FString& Value) { if(!Value.IsEmpty()) { lua_pushstring(L,TCHAR_TO_UTF8(*Value)); lua_setfield(L,Object,Key); } };
    Number("duration",Def.Duration); Number("startDelay",Def.StartDelay); Number("endDelay",Def.EndDelay); Number("order",Def.Order);
    Number("change",Def.Change); Number("x",Def.X); Number("y",Def.Y); String("looping",Def.Looping); String("smoothing",Def.Smoothing);
    lua_getfield(L,Object,"scripts");
    for(const auto& Script:Def.Scripts)
    {
        const FString Argument=Script.Key==TEXT("OnUpdate")?TEXT("elapsed"):Script.Key==TEXT("OnLoop")?TEXT("loopState"):TEXT("requested");
        const FString Code=TEXT("return function(self,")+Argument+TEXT(",...) ")+Script.Value+TEXT(" end"); FTCHARToUTF8 Utf8(*Code);
        if(luaL_loadbuffer(L,Utf8.Get(),Utf8.Length(),"XML animation handler")==0 && lua_pcall(L,0,1,0)==0)
            lua_setfield(L,-2,TCHAR_TO_UTF8(*Script.Key));
        else { UE_LOG(LogTemp,Warning,TEXT("Animation script compile error: %s"),UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_pop(L,1); }
    }
    lua_pop(L,1);
    for(const auto& Child:Def.Children)
    {
        lua_getfield(L,Object,"CreateAnimation"); lua_pushvalue(L,Object); lua_pushstring(L,TCHAR_TO_UTF8(*Child.Type)); lua_pushstring(L,TCHAR_TO_UTF8(*Child.Name));
        if(lua_pcall(L,3,1,0)==0)
        {
            if(!Child.ParentKey.IsEmpty()) { lua_pushvalue(L,-1); lua_setfield(L,Object,TCHAR_TO_UTF8(*Child.ParentKey)); }
            PopulateAnimation(L,Child); lua_pop(L,1);
        }
        else { UE_LOG(LogTemp,Warning,TEXT("Animation creation error: %s"),UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_pop(L,1); }
    }
    lua_getfield(L,Object,"scripts"); lua_getfield(L,-1,"OnLoad"); lua_remove(L,-2);
    if(lua_isfunction(L,-1))
    {
        lua_pushvalue(L,Object);
        if(lua_pcall(L,1,0,0)!=0) { UE_LOG(LogTemp,Warning,TEXT("Animation OnLoad error: %s"),UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_pop(L,1); }
    }
    else lua_pop(L,1);
}
}
#endif

bool FWowEventSystem::CreateAnimationGroup(const FWowAnimationDef& Definition)
{
#if __has_include("lua.h")
    if(!LuaVM || !LuaVM->GetState()) return false;
    auto* L=LuaVM->GetState(); const int32 Parent=lua_gettop(L);
    if(AnimationFactoryRef==LUA_NOREF)
    {
        if(luaL_loadbuffer(L,AnimationRuntime,FCStringAnsi::Strlen(AnimationRuntime),"Native UI animation runtime")!=0 || lua_pcall(L,0,2,0)!=0)
        { UE_LOG(LogTemp,Error,TEXT("Animation runtime failed: %s"),UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_settop(L,Parent); return false; }
        AnimationTickRef=luaL_ref(L,LUA_REGISTRYINDEX); AnimationFactoryRef=luaL_ref(L,LUA_REGISTRYINDEX);
    }
    lua_rawgeti(L,LUA_REGISTRYINDEX,AnimationFactoryRef); lua_pushvalue(L,Parent);
    lua_pushstring(L,TCHAR_TO_UTF8(*Definition.Name)); lua_pushstring(L,TCHAR_TO_UTF8(*Definition.ParentKey));
    if(lua_pcall(L,3,1,0)!=0) { lua_settop(L,Parent); return false; }
    PopulateAnimation(L,Definition); return true;
#else
    return false;
#endif
}

void FWowEventSystem::TickAnimations(float DeltaTime)
{
#if __has_include("lua.h")
    if(!LuaVM || AnimationTickRef==LUA_NOREF) return;
    auto* L=LuaVM->GetState(); lua_rawgeti(L,LUA_REGISTRYINDEX,AnimationTickRef); lua_pushnumber(L,DeltaTime);
    if(lua_pcall(L,1,0,0)!=0)
    { UE_LOG(LogTemp,Warning,TEXT("Animation update error: %s"),UTF8_TO_TCHAR(lua_tostring(L,-1))); lua_pop(L,1); }
#endif
}
