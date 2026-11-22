#include "Formats/Dbc/DbcStore.h"
#include "Formats/DbcParser.h"
#include "Misc/AutomationTest.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Mpq/MpqManager.h"
#include "WowOpcodes.h"
#include "WowPacketHandler.h"

#if WITH_DEV_AUTOMATION_TESTS
namespace
{
TArray<uint8> BuildServerTextEmote(uint64 SenderGuid, const FString& Target)
{
    TArray<uint8> Packet;
    const auto Append = [&Packet](uint64 Value, int32 Width)
    {
        for (int32 Byte = 0; Byte < Width; ++Byte)
            Packet.Add(static_cast<uint8>(Value >> (8 * Byte)));
    };
    const FTCHARToUTF8 TargetUtf8(*Target);
    Append(SenderGuid, 8);
    Append(101, 4); // WAVE in Wrath EmotesText.dbc.
    Append(3, 4);   // The sound variant is not an animation ID.
    Append(TargetUtf8.Length(), 4);
    if (TargetUtf8.Length() > 1)
        Packet.Append(reinterpret_cast<const uint8*>(TargetUtf8.Get()), TargetUtf8.Length());
    Packet.Add(0);
    return Packet;
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FWowTextEmotePacketsTest, "WowUnreal.Network.TextEmotePackets",
    EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FWowTextEmotePacketsTest::RunTest(const FString& Parameters)
{
    FString DataPath;
    FMpqManager Mpq;
    if (!TestTrue(TEXT("A stock Wrath data path is available through -wowdata"),
        FParse::Value(FCommandLine::Get(), TEXT("wowdata="), DataPath) && Mpq.Initialize(DataPath))) return false;

    FEmotesTextDbc TextEmotes;
    FDbcParser Parser;
    TArray<uint8> Bytes;
    if (!TestTrue(TEXT("Load stock text-emote definitions"),
        Mpq.ReadFile(TEXT("DBFilesClient\\EmotesText.dbc"), Bytes) && Parser.Parse(Bytes) && TextEmotes.Load(Parser))) return false;
    if (!TestTrue(TEXT("Load stock localized text-emote messages"),
        Mpq.ReadFile(TEXT("DBFilesClient\\EmotesTextData.dbc"), Bytes) && Parser.Parse(Bytes) && TextEmotes.LoadMessages(Parser))) return false;
    const TGuardValue<FEmotesTextDbc> TextEmoteGuard(FDbcStore::Get().EmotesText(), TextEmotes);

    constexpr uint64 SenderGuid = 0x0001020304050607ULL;
    FWowPacketHandler Handler;
    Handler.EntityManager.LocalPlayerGuid = SenderGuid;
    Handler.PlayerNameCache.Add(SenderGuid, TEXT("Alice"));

    struct FChatLine
    {
        uint8 Type;
        uint64 Sender;
        FString Name;
        FString Text;
    };
    TArray<FChatLine> Lines;
    int32 Animations = 0;
    Handler.OnChatMessage.AddLambda([&](uint8 Type, uint32, uint64 Sender, const FString& Name,
        const FString& Text, const FString&, uint32, uint32)
    {
        Lines.Add({Type, Sender, Name, Text});
    });
    Handler.OnEmote.AddLambda([&](uint64, uint32) { ++Animations; });

    const auto Named = BuildServerTextEmote(SenderGuid, TEXT("L\u00e9a"));
    for (int32 Length = 0; Length < Named.Num(); ++Length)
    {
        TArray<uint8> Incomplete;
        Incomplete.Append(Named.GetData(), Length);
        Handler.HandlePacket(WowOpcode::SMSG_TEXT_EMOTE, Incomplete);
    }
    TestEqual(TEXT("Incomplete server messages leave chat untouched"), Lines.Num(), 0);

    Handler.HandlePacket(WowOpcode::SMSG_TEXT_EMOTE, Named);
    if (!TestEqual(TEXT("A complete named emote emits one line"), Lines.Num(), 1)) return false;
    TestEqual(TEXT("The line uses CHAT_MSG_TEXT_EMOTE"), Lines[0].Type, uint8(11));
    TestEqual(TEXT("The line retains the full sender GUID"), Lines[0].Sender, SenderGuid);
    TestEqual(TEXT("The sender name comes from the player cache"), Lines[0].Name, FString(TEXT("Alice")));
    TestEqual(TEXT("The stock self template includes the UTF-8 target"), Lines[0].Text, FString(TEXT("You wave at L\u00e9a.")));

    Handler.HandlePacket(WowOpcode::SMSG_TEXT_EMOTE, BuildServerTextEmote(SenderGuid, FString()));
    if (!TestEqual(TEXT("An empty target still emits one line"), Lines.Num(), 2)) return false;
    TestEqual(TEXT("The stock untargeted template has no target placeholder"), Lines[1].Text, FString(TEXT("You wave.")));

    Handler.HandlePacket(WowOpcode::SMSG_TEXT_EMOTE, BuildServerTextEmote(SenderGuid, TEXT("A")));
    if (!TestEqual(TEXT("The one-byte server special case still emits one line"), Lines.Num(), 3)) return false;
    TestEqual(TEXT("AzerothCore serializes a one-byte name as just an empty target"), Lines[2].Text, FString(TEXT("You wave.")));

    Handler.EntityManager.LocalPlayerGuid = 42;
    Handler.PlayerNameCache.Add(42, TEXT("Lea"));
    Handler.HandlePacket(WowOpcode::SMSG_TEXT_EMOTE, BuildServerTextEmote(SenderGuid, TEXT("Lea")));
    if (!TestEqual(TEXT("An emote directed at the local recipient emits one line"), Lines.Num(), 4)) return false;
    TestEqual(TEXT("The stock recipient template names the sender"), Lines[3].Text, FString(TEXT("Alice waves at you.")));
    TestEqual(TEXT("Text-emote variants do not trigger unit animations"), Animations, 0);
    return true;
}
#endif
