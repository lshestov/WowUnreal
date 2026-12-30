# FrameXML method inventory for build 12340

The initial HUD scan found the same 54 missing names on six generic test
objects. GetRegions and SetFrameStack have since been verified on their
[stock receivers](InterfaceStatus.md#regions-and-the-frame-stack).
The tables identify the receivers used in the stock interface.
Source references in the call column are relative to Interface. Evidence
uses the original 12340 client, its Lua modules and the Unreal client.

## Native methods from the original audit

| Method | Classification | Receiver | Stock call | Evidence |
| --- | --- | --- | --- | --- |
| `AllowAttributeChanges` | Dormant | new child of SecureGroupHeaderTemplate | FrameXML/SecureTemplates.lua:692 | 12340 CSimpleFrame_Scripts.cpp:625. The method is restricted to untainted execution. No concrete stock secure group header instance in this export. |
| `EnableSubtitles` | Conditional | MovieFrame | FrameXML/MovieFrame.lua:30 | 12340 CSimpleMovieFrame_Scripts.cpp:52. The stock MovieFrame invokes it on show. No MovieFrame renderer/type in current WowUI. |
| `GetRegions` | Implemented | WorldMapDebugObjectTemplate Frame | FrameXML/WorldMapFrameTemplates.xml:144 | 12340 CSimpleFrame_Scripts.cpp:249 returns ordered direct regions as multiple results. GetNumMapDebugObjects returns 0 in both WorldMap_Scripts.cpp:345 and LuaWorldMapApi.cpp:171. |
| `SetFrameStack` | Implemented | FrameStackTooltip GameTooltip | AddOns/Blizzard_DebugTools/Blizzard_DebugTools.lua:535 | 12340 Tooltip_Scripts.cpp:2499, Tooltip.cpp:7655. Stock /fstack opens the tooltip and updates it every .1 s. LuaFrameApi.cpp dispatches to TooltipSetFrameStack. |
| `StartMovie` | Conditional | MovieFrame specialized widget | FrameXML/MovieFrame.lua:20 | 12340 CSimpleMovieFrame_Scripts.cpp:23. The stock MovieFrame calls it after PLAY_MOVIE. No MovieFrame renderer/type in current WowUI. |
| `StopMovie` | Conditional | MovieFrame specialized widget | FrameXML/MovieFrame.lua:35,62 | 12340 CSimpleMovieFrame_Scripts.cpp:43. Stock OnHide and keyboard skip call it. No MovieFrame renderer/type in current WowUI. |
| `ToggleInputLanguage` | Conditional | EditBox above the $parentLanguage button | FrameXML/ChatFrame.xml:119 | 12340 CSimpleEditBox_Scripts.cpp:561. CHAT_SHOW_IME defaults to false. Current LuaFrameApi.cpp:4161 only reports ROMAN. |

## Methods on specialized objects

| Method | Classification | Receiver | Stock call | Evidence |
| --- | --- | --- | --- | --- |
| `GetColorRGB` | Specialized object | ColorPickerFrame ColorSelect | FrameXML/ArenaRegistrarFrame.lua:86, ChatConfigFrame.lua:1336 | ColorSelectMethods in LuaFrameApi.cpp:4597, attached to ColorSelect at object creation. |
| `GetRegionParent` | Specialized object | Animation object (Alpha in alert) | FrameXML/AlertFrames.xml:64 | WowAnimationSystem.cpp:24. Returns the owning region through the group. |
| `GetSmoothProgress` | Specialized object | CalendarViewEventFlashTimer Animation | AddOns/Blizzard_Calendar/Blizzard_Calendar.lua:3135 | WowAnimationSystem.cpp:54. The Calendar animation updates the texture alpha from this method. |
| `SetColorRGB` | Specialized object | ColorPickerFrame ColorSelect | FrameXML/ArenaRegistrarFrame.lua:136, UIDropDownMenu.lua:995 | ColorSelectMethods in LuaFrameApi.cpp:4583, attached to ColorSelect at object creation. |
| `SetDuration` | Specialized object | Glyph sparkle Translation Animation | AddOns/Blizzard_GlyphUI/Blizzard_GlyphUI.lua:408 | WowAnimationSystem.cpp:33. Implemented on the animation child. |
| `SetOffset` | Specialized object | Glyph sparkle Translation Animation | AddOns/Blizzard_GlyphUI/Blizzard_GlyphUI.lua:407 | WowAnimationSystem.cpp:41. The stock glyph sparkle sets it on Translation. |
| `SetStartDelay` | Specialized object | Alert/BNet out Animation | FrameXML/AlertFrames.lua:34 | WowAnimationSystem.cpp:35. The stock alert and Battle.net toast set it on the outgoing child. |

## Lua implementations

| Method | Classification | Receiver | Stock call | Evidence |
| --- | --- | --- | --- | --- |
| `Animate` | Lua method | Sparkle object | FrameXML/SparkleFrame.lua:208 | SparkleFrame.lua:233 assigns implementation from Sparkle[animationType] |
| `Collapse` | Lua method | achievement row | AddOns/Blizzard_AchievementUI/Blizzard_AchievementUI.lua:752 | Blizzard_AchievementUI.lua:937 assigns AchievementButton_Collapse |
| `Desaturate` | Lua method | achievement rows and icon/shield/compare widgets | AddOns/Blizzard_AchievementUI/Blizzard_AchievementUI.lua:899 | Achievement XML OnLoad binds custom functions on individual instances. AchievementIcon_Desaturate at Blizzard_AchievementUI.lua:769 uses SetVertexColor. Additional bindings at 787,806,940,2751,2792. |
| `Expand` | Lua method | achievement row | AddOns/Blizzard_AchievementUI/Blizzard_AchievementUI.lua:1095 | Blizzard_AchievementUI.lua:938 binds AchievementButton_Expand |
| `Free` | Lua method | Sparkle object | FrameXML/SparkleFrame.lua:209 | SparkleFrame.lua:33 defines Sparkle:Free |
| `GetCurrentValue` | Lua callback | options slider with opt-in callback | FrameXML/OptionsPanelTemplates.lua:47 | VideoOptionsPanels.xml:380,549,685 assign callbacks, absent callbacks fall back to cvar |
| `GetFrame` | Lua method | UIFrameCache object | FrameXML/WatchFrame.lua:65 | UIPanelTemplates.lua:458 defines UIFrameCache:GetFrame |
| `GetFunctionName` | Lua method | DebugTools dump context table | AddOns/Blizzard_DebugTools/Dump.lua:86 | Dump.lua:358 assigns cache callback |
| `GetInventorySlot` | Lua method | BankFrame item button | FrameXML/BankFrame.lua:26 | BankFrame.lua:8 binds ButtonInventorySlot |
| `GetTableName` | Lua method | DebugTools dump context table | AddOns/Blizzard_DebugTools/Dump.lua:101 | Dump.lua:356 assigns cache callback |
| `GetUIPanel` | Lua method | private FramePositionDelegate | FrameXML/UIParent.lua:1342 | UIParent.lua:1646 defines delegate method |
| `GetUserdataName` | Lua method | DebugTools dump context table | AddOns/Blizzard_DebugTools/Dump.lua:94 | Dump.lua:360 assigns data callback |
| `HideUIPanel` | Lua method | private FramePositionDelegate | FrameXML/UIParent.lua:1315 | UIParent.lua:1602 defines delegate method |
| `MoveUIPanel` | Lua method | private FramePositionDelegate | FrameXML/UIParent.lua:1396 | UIParent.lua:1586 defines delegate method |
| `New` | Lua method | SparkleFrame, Sparkle, UIFrameCache classes | AddOns/Blizzard_GlyphUI/Blizzard_GlyphUI.lua:304 | SparkleFrame.lua:6,174 and UIPanelTemplates.lua:435 define local constructors |
| `OnFinished` | Lua callback | Sparkle instance callback | FrameXML/SparkleFrame.lua:36 | SparkleFrame.lua:72 assigns callback and Free guards it |
| `RefreshValue` | Lua callback | options dropdown with adapter | FrameXML/OptionsPanelTemplates.lua:180 | AudioOptionsPanels.lua:154 and InterfaceOptionsPanels.lua:154 bind callbacks, optional check surrounds call |
| `ReleaseFrame` | Lua method | UIFrameCache object | FrameXML/WatchFrame.lua:84 | UIPanelTemplates.lua:473 defines cache release |
| `Reset` | Lua method | WatchFrame line | FrameXML/WatchFrame.lua:156 | WatchFrame.lua:1174,1188 bind WatchFrameLineTemplate_Reset |
| `Result` | Lua callback | DebugTools dump context table | AddOns/Blizzard_DebugTools/Dump.lua:335 | Dump.lua:334,344 guard callback, default context at 351–362 does not set it |
| `Reuse` | Lua method | Sparkle object in pool | FrameXML/SparkleFrame.lua:9 | SparkleFrame.lua:61 defines Sparkle:Reuse |
| `Saturate` | Lua method | achievement icon/shield/row/compare widgets | AddOns/Blizzard_AchievementUI/Blizzard_AchievementUI.lua:882 | Achievement XML OnLoad binds custom functions on individual instances. AchievementIcon_Saturate at Blizzard_AchievementUI.lua:775 uses SetVertexColor. Additional bindings at 788,807,939,2750,2791. |
| `SetDisplayValue` | Lua callback | initialized options slider | FrameXML/InterfaceOptionsPanels.xml:3011 | InterfaceOptionsPanels.xml:3009 and 3117 assign local alias to SetValue |
| `SetSelection` | Lua method | GearManagerDialogPopup button selection | FrameXML/PaperDollFrame.lua:2378 | PaperDollFrame.lua:2353 assigns function within popup initialization |
| `SetUIPanel` | Lua method | private FramePositionDelegate | FrameXML/UIParent.lua:1344 | UIParent.lua:1522 defines delegate method |
| `ShowUIPanel` | Lua method | private FramePositionDelegate | FrameXML/UIParent.lua:1311 | UIParent.lua:1327 defines delegate method |
| `ShowUIPanelFailed` | Lua method | private FramePositionDelegate | FrameXML/UIParent.lua:1331 | UIParent.lua:1515 defines delegate method |
| `UIParentManageFramePositions` | Lua method | private FramePositionDelegate | FrameXML/UIParent.lua:1320 | UIParent.lua:1747 defines delegate method |
| `UpdateTooltip` | Lua callback | owner of GameTooltip, such as a bag item | FrameXML/GameTooltip.lua:195 | GameTooltip.lua:193–195 checks the owner callback before calling it. ContainerFrame.lua:620 assigns it. ActionButton.lua:431–433 assigns or clears it. |
| `UpdateUIPanelPositions` | Lua method | private FramePositionDelegate | FrameXML/UIParent.lua:1318 | UIParent.lua:1654 defines delegate method |
| `Write` | Lua method | DebugTools dump context table | AddOns/Blizzard_DebugTools/Dump.lua:254 | Dump.lua:362 assigns DevTools_Write |
| `find` | String method | string title | FrameXML/PaperDollFrame.lua:2683 | Lua string method |
| `format` | String method | literal format string | AddOns/Blizzard_CombatLog/Blizzard_CombatLog.lua:1798 | Lua string method on literal %.2x... |
| `gsub` | String method | unit token string | FrameXML/RestrictedEnvironment.lua:216 | Lua string method |
| `len` | String method | message string | FrameXML/FriendsFrame.lua:1991 | Lua string method |
| `lower` | String method | mod token string | FrameXML/SecureTemplates.lua:32 | Lua string method |
| `match` | String method | unit or other string | AddOns/Blizzard_RaidUI/Blizzard_RaidUI.lua:1078 | Lua string method |
| `showTooltipFunc` | Lua callback | achievement category button | AddOns/Blizzard_AchievementUI/Blizzard_AchievementUI.lua:443 | Blizzard_AchievementUI.lua:408,414,416 assign or clear, call guarded |
| `toggleFunc` | Lua method | options list button | FrameXML/OptionsFrameTemplates.lua:179 | OptionsFrameTemplates.lua:135 binds provided or default callback |
| `update` | Lua method | options category frame | FrameXML/OptionsFrameTemplates.lua:125 | OptionsFrameTemplates.xml:392 and InterfaceOptionsFrame.xml:141,160 set callbacks |
