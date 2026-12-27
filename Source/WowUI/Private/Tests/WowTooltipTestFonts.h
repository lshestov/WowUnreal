#pragma once

#include "Misc/AutomationTest.h"
#include "Mpq/MpqManager.h"
#include "WowEventSystem.h"
#include "WowFontManager.h"
#include "WowFrameManager.h"
#include "WowFrameXmlParser.h"
#include "WowLuaVM.h"

namespace WowTooltipTest
{
inline bool LoadFonts(FAutomationTestBase& Test, FWowLuaVM& Lua, FMpqManager& Mpq,
    FWowFrameManager& Frames, FWowFontManager& Fonts)
{
    if (!Test.TestTrue(TEXT("Initialize the tooltip font manager"), Fonts.Initialize(&Mpq))) return false;
    Frames.SetFontManager(&Fonts);

    for (const TCHAR* Name : {TEXT("Fonts.xml"), TEXT("FontStyles.xml")})
    {
        const FString Path = FString(TEXT("Interface\\FrameXML\\")) + Name;
        TArray<uint8> Bytes;
        if (!Test.TestTrue(FString::Printf(TEXT("Read stock %s"), Name), Mpq.ReadFile(Path, Bytes))) return false;

        int32 FontCount = 0;
        for (const auto& Definition : FWowFrameXmlParser::ParseXml(Bytes, Path))
        {
            if (Definition.Type == FWowXmlDirective::EType::Font)
            {
                FWowEventSystem::RegisterFontDefinition(&Lua, &Fonts, Definition);
                ++FontCount;
            }
            else if (Definition.Type == FWowXmlDirective::EType::Script && !Definition.ScriptCode.IsEmpty())
            {
                if (!Test.TestTrue(FString::Printf(TEXT("Execute inline script from %s"), Name),
                    Lua.ExecuteString(Definition.ScriptCode, Path))) return false;
            }
        }
        if (!Test.TestTrue(FString::Printf(TEXT("Parse font definitions from %s"), Name), FontCount > 0)) return false;
    }

    return Test.TestTrue(TEXT("Stock tooltip title and body fonts have a face and height"), Lua.ExecuteString(TEXT(R"lua(
        local function check(font)
            assert(font and font:GetObjectType() == 'Font')
            local path, height = font:GetFont()
            assert(type(path) == 'string' and path ~= '' and height > 0)
        end
        check(GameTooltipHeaderText)
        check(GameTooltipText)
    )lua"), TEXT("=StockTooltipFonts")));
}
}
