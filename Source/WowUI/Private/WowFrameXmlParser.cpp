#include "WowFrameXmlParser.h"
#include "Mpq/MpqManager.h"
#include "XmlParser.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#if HAS_PUGIXML
THIRD_PARTY_INCLUDES_START
#include "pugixml.hpp"
THIRD_PARTY_INCLUDES_END
#endif

DEFINE_LOG_CATEGORY_STATIC(LogWowXml, Log, All);

static bool IsFrameTypeTag(const FString& Tag);
static FWowFrameDef ParseFrameNode(const FXmlNode* Node);
static FWowTextureElement ParseTextureNode(const FXmlNode* Node);
static FWowFontStringElement ParseFontStringNode(const FXmlNode* Node);
static FLinearColor ParseColor(const FXmlNode* Node);

namespace
{
bool IsEmptyScriptChain(const FWowScriptHandler& Handler, const TCHAR* Inherit)
{
    return Handler.File.IsEmpty() &&
        (FCString::Stricmp(Inherit, TEXT("prepend")) == 0 || FCString::Stricmp(Inherit, TEXT("append")) == 0) &&
        Handler.Code.TrimStartAndEnd().IsEmpty();
}

FString FontFlagsFromXml(FString Flags, const FString& Outline, bool Monochrome)
{
    if (Outline.Equals(TEXT("NORMAL"), ESearchCase::IgnoreCase)) Flags += TEXT(" OUTLINE");
    if (Outline.Equals(TEXT("THICK"), ESearchCase::IgnoreCase)) Flags += TEXT(" THICKOUTLINE");
    if (Monochrome) Flags += TEXT(" MONOCHROME");
    return Flags.TrimStartAndEnd();
}

FString NormalizeWowPath(const FString& InPath)
{
	FString Normalized = InPath;
	Normalized.ReplaceInline(TEXT("/"), TEXT("\\"));
	Normalized.ReplaceInline(TEXT("\\.\\"), TEXT("\\"));

	while (Normalized.Contains(TEXT("\\\\")))
	{
		Normalized.ReplaceInline(TEXT("\\\\"), TEXT("\\"));
	}

	TArray<FString> Segments;
	Normalized.ParseIntoArray(Segments, TEXT("\\"), true);

	TArray<FString> CleanSegments;
	for (const FString& Segment : Segments)
	{
		if (Segment.IsEmpty() || Segment == TEXT("."))
		{
			continue;
		}

		if (Segment == TEXT(".."))
		{
			if (CleanSegments.Num() > 0)
			{
				CleanSegments.Pop();
			}
			continue;
		}

		CleanSegments.Add(Segment);
	}

	return FString::Join(CleanSegments, TEXT("\\"));
}

FString GetWowDirectory(const FString& InPath)
{
	const FString Normalized = NormalizeWowPath(InPath);
	int32 SlashIndex = INDEX_NONE;
	if (Normalized.FindLastChar(TEXT('\\'), SlashIndex))
	{
		return Normalized.Left(SlashIndex + 1);
	}

	return FString();
}

FString ResolveWowPath(const FString& BaseDirectory, const FString& RelativePath)
{
	const FString Candidate = NormalizeWowPath(RelativePath);
	if (Candidate.StartsWith(TEXT("Interface\\"), ESearchCase::IgnoreCase))
	{
		return Candidate;
	}

	return NormalizeWowPath(BaseDirectory + Candidate);
}

bool TryReadWowFile(FMpqManager* Mpq, const FString& InPath, TArray<uint8>& OutData)
{
	if (!Mpq)
	{
		return false;
	}

	TArray<FString> Candidates;
	const FString Normalized = NormalizeWowPath(InPath);
	Candidates.AddUnique(Normalized);
	Candidates.AddUnique(Normalized.ToLower());
	Candidates.AddUnique(Normalized.Replace(TEXT("\\"), TEXT("/")));
	Candidates.AddUnique(Normalized.ToLower().Replace(TEXT("\\"), TEXT("/")));

	for (const FString& Candidate : Candidates)
	{
		if (Mpq->ReadFile(Candidate, OutData))
		{
			return true;
		}
	}

	for (const FString& Candidate : Candidates)
	{
		const FString FileSystemPath = FPaths::Combine(Mpq->GetDataPath(), Candidate.Replace(TEXT("\\"), TEXT("/")));
		if (FFileHelper::LoadFileToArray(OutData, *FileSystemPath))
		{
			return true;
		}
	}

	return false;
}

void AppendResolvedXmlDirectives(
	FMpqManager* Mpq,
	const FString& XmlPath,
	TSet<FString>& VisitedXmlFiles,
	TArray<FWowXmlDirective>& OutDirectives)
{
	if (!Mpq)
	{
		return;
	}

	const FString NormalizedXmlPath = NormalizeWowPath(XmlPath);
	const FString VisitKey = NormalizedXmlPath.ToLower();
	if (VisitedXmlFiles.Contains(VisitKey))
	{
		UE_LOG(LogWowXml, Verbose, TEXT("Skipping already processed XML include: %s"), *NormalizedXmlPath);
		return;
	}

	VisitedXmlFiles.Add(VisitKey);

	TArray<uint8> FileData;
	if (!TryReadWowFile(Mpq, NormalizedXmlPath, FileData))
	{
		UE_LOG(LogWowXml, Warning, TEXT("Could not read FrameXML file: %s"), *NormalizedXmlPath);
		return;
	}

	const FString BaseDirectory = GetWowDirectory(NormalizedXmlPath);
	const TArray<FWowXmlDirective> ParsedDirectives = FWowFrameXmlParser::ParseXml(FileData, NormalizedXmlPath);
	for (const FWowXmlDirective& Directive : ParsedDirectives)
	{
		if (Directive.Type == FWowXmlDirective::EType::Include)
		{
			if (!Directive.FilePath.IsEmpty())
			{
				AppendResolvedXmlDirectives(Mpq, ResolveWowPath(BaseDirectory, Directive.FilePath), VisitedXmlFiles, OutDirectives);
			}
			continue;
		}

		FWowXmlDirective ResolvedDirective = Directive;
		if (ResolvedDirective.Type == FWowXmlDirective::EType::Script && !ResolvedDirective.FilePath.IsEmpty())
		{
			ResolvedDirective.FilePath = ResolveWowPath(BaseDirectory, ResolvedDirective.FilePath);
		}

		OutDirectives.Add(MoveTemp(ResolvedDirective));
	}
}

TArray<FWowXmlDirective> ParseXmlWithFXmlFallback(const FString& XmlContent, const FString& FileName)
{
	TArray<FWowXmlDirective> Directives;

	FXmlFile XmlFile;
	if (!XmlFile.LoadFile(XmlContent, EConstructMethod::ConstructFromBuffer))
	{
		UE_LOG(LogWowXml, Warning, TEXT("Fallback XML parse also failed: %s - %s"), *FileName, *XmlFile.GetLastError());
		return Directives;
	}

	const FXmlNode* Root = XmlFile.GetRootNode();
	if (!Root)
	{
		UE_LOG(LogWowXml, Warning, TEXT("No root node in XML: %s"), *FileName);
		return Directives;
	}

	for (const FXmlNode* Child = Root->GetFirstChildNode(); Child; Child = Child->GetNextNode())
	{
		const FString Tag = Child->GetTag();

		if (IsFrameTypeTag(Tag))
		{
			FWowXmlDirective Dir;
			Dir.Type = FWowXmlDirective::EType::Frame;
			Dir.FrameDef = ParseFrameNode(Child);
			Directives.Add(MoveTemp(Dir));
		}
		else if (Tag.Equals(TEXT("FontString"), ESearchCase::IgnoreCase) && Child->GetAttribute(TEXT("virtual")).ToBool())
		{
			FWowXmlDirective Dir;
			Dir.Type = FWowXmlDirective::EType::FontStringTemplate;
			Dir.FontStringDef = ParseFontStringNode(Child);
			Directives.Add(MoveTemp(Dir));
		}
        else if(Tag.Equals(TEXT("Texture"),ESearchCase::IgnoreCase))
        {
            FWowXmlDirective Dir; Dir.Type=FWowXmlDirective::EType::Texture; Dir.TextureDef=ParseTextureNode(Child); Dir.TextureParent=Child->GetAttribute(TEXT("parent")); Directives.Add(MoveTemp(Dir));
        }
		else if (Tag.Equals(TEXT("Include"), ESearchCase::IgnoreCase))
		{
			FWowXmlDirective Dir;
			Dir.Type = FWowXmlDirective::EType::Include;
			Dir.FilePath = Child->GetAttribute(TEXT("file"));
			Directives.Add(MoveTemp(Dir));
		}
		else if (Tag.Equals(TEXT("Script"), ESearchCase::IgnoreCase))
		{
			FWowXmlDirective Dir;
			Dir.Type = FWowXmlDirective::EType::Script;
			Dir.FilePath = Child->GetAttribute(TEXT("file"));
			Dir.ScriptCode = Child->GetContent();
			Directives.Add(MoveTemp(Dir));
		}
		else if (Tag.Equals(TEXT("Font"), ESearchCase::IgnoreCase))
		{
			FWowXmlDirective Dir;
			Dir.Type = FWowXmlDirective::EType::Font;
			Dir.FontName = Child->GetAttribute(TEXT("name"));
			Dir.FontInherits = Child->GetAttribute(TEXT("inherits"));
			Dir.FontFile = Child->GetAttribute(TEXT("font"));

			const FString FontHeightAttr = Child->GetAttribute(TEXT("height"));
			if (!FontHeightAttr.IsEmpty())
			{
				Dir.FontHeight = FCString::Atof(*FontHeightAttr);
			}

			Dir.FontFlags = FontFlagsFromXml(Child->GetAttribute(TEXT("flags")), Child->GetAttribute(TEXT("outline")),
                Child->GetAttribute(TEXT("monochrome")).ToBool());
            if (const auto* Shadow=Child->FindChildNode(TEXT("Shadow")))
            {
                if (const auto* Offset=Shadow->FindChildNode(TEXT("Offset")))
                    if (const auto* Size=Offset->FindChildNode(TEXT("AbsDimension")))
                        Dir.FontShadowOffset=FVector2D(FCString::Atof(*Size->GetAttribute(TEXT("x"))), FCString::Atof(*Size->GetAttribute(TEXT("y"))));
                if (const auto* Color=Shadow->FindChildNode(TEXT("Color"))) Dir.FontShadowColor=ParseColor(Color);
            }
            Dir.FontJustifyH=Child->GetAttribute(TEXT("justifyH")); Dir.FontJustifyV=Child->GetAttribute(TEXT("justifyV"));
			if(const auto* Color=Child->FindChildNode(TEXT("Color")))
			{
				const auto Read=[Color](const TCHAR* Key,float Default) { const FString Value=Color->GetAttribute(Key); return Value.IsEmpty()?Default:FCString::Atof(*Value); };
				Dir.FontColor=FLinearColor(Read(TEXT("r"),1),Read(TEXT("g"),1),Read(TEXT("b"),1),Read(TEXT("a"),1));
			}

			const FXmlNode* FontHeightNode = Child->FindChildNode(TEXT("FontHeight"));
			if (FontHeightNode)
			{
				const FXmlNode* AbsValue = FontHeightNode->FindChildNode(TEXT("AbsValue"));
				if (AbsValue)
				{
					const FString Value = AbsValue->GetAttribute(TEXT("val"));
					if (!Value.IsEmpty())
					{
						Dir.FontHeight = FCString::Atof(*Value);
					}
				}
			}

			Directives.Add(MoveTemp(Dir));
		}
	}

	UE_LOG(LogWowXml, Log, TEXT("Fallback parsed %s: %d directives"), *FileName, Directives.Num());
	return Directives;
}
} // namespace

// ─── Enum parsers ──────────────────────────────────────────────────────────────

EWowFrameType FWowFrameXmlParser::ParseFrameType(const FString& TypeName)
{
	static const TMap<FString, EWowFrameType> Map = {
		{TEXT("Frame"),                  EWowFrameType::Frame},
		{TEXT("Button"),                 EWowFrameType::Button},
		{TEXT("CheckButton"),            EWowFrameType::CheckButton},
		{TEXT("EditBox"),                EWowFrameType::EditBox},
		{TEXT("ScrollFrame"),            EWowFrameType::ScrollFrame},
		{TEXT("ScrollingMessageFrame"),  EWowFrameType::ScrollingMessageFrame},
		{TEXT("MessageFrame"),           EWowFrameType::MessageFrame},
		{TEXT("SimpleHTML"),             EWowFrameType::SimpleHTML},
		{TEXT("Slider"),                 EWowFrameType::Slider},
		{TEXT("StatusBar"),              EWowFrameType::StatusBar},
		{TEXT("Cooldown"),               EWowFrameType::Cooldown},
		{TEXT("ColorSelect"),            EWowFrameType::ColorSelect},
		{TEXT("GameTooltip"),            EWowFrameType::GameTooltip},
		{TEXT("Minimap"),                EWowFrameType::Minimap},
		{TEXT("Model"),                  EWowFrameType::Model},
		{TEXT("PlayerModel"),            EWowFrameType::PlayerModel},
		{TEXT("DressUpModel"),           EWowFrameType::DressUpModel},
		{TEXT("TabardModel"),            EWowFrameType::TabardModel},
		{TEXT("WorldFrame"),             EWowFrameType::WorldFrame},
        {TEXT("QuestPOIFrame"),           EWowFrameType::QuestPOIFrame},
	};
	if (const EWowFrameType* Found = Map.Find(TypeName))
	{
		return *Found;
	}
	return EWowFrameType::Frame;
}

EWowAnchorPoint FWowFrameXmlParser::ParseAnchorPoint(const FString& PointName)
{
	static const TMap<FString, EWowAnchorPoint> Map = {
		{TEXT("TOPLEFT"),     EWowAnchorPoint::TOPLEFT},
		{TEXT("TOP"),         EWowAnchorPoint::TOP},
		{TEXT("TOPRIGHT"),    EWowAnchorPoint::TOPRIGHT},
		{TEXT("LEFT"),        EWowAnchorPoint::LEFT},
		{TEXT("CENTER"),      EWowAnchorPoint::CENTER},
		{TEXT("RIGHT"),       EWowAnchorPoint::RIGHT},
		{TEXT("BOTTOMLEFT"),  EWowAnchorPoint::BOTTOMLEFT},
		{TEXT("BOTTOM"),      EWowAnchorPoint::BOTTOM},
		{TEXT("BOTTOMRIGHT"), EWowAnchorPoint::BOTTOMRIGHT},
	};
	if (const EWowAnchorPoint* Found = Map.Find(PointName.ToUpper()))
	{
		return *Found;
	}
	return EWowAnchorPoint::CENTER;
}

EWowFrameStrata FWowFrameXmlParser::ParseStrata(const FString& StrataName)
{
	static const TMap<FString, EWowFrameStrata> Map = {
		{TEXT("BACKGROUND"),         EWowFrameStrata::BACKGROUND},
		{TEXT("LOW"),                EWowFrameStrata::LOW},
		{TEXT("MEDIUM"),             EWowFrameStrata::MEDIUM},
		{TEXT("HIGH"),               EWowFrameStrata::HIGH},
		{TEXT("DIALOG"),             EWowFrameStrata::DIALOG},
		{TEXT("FULLSCREEN"),         EWowFrameStrata::FULLSCREEN},
		{TEXT("FULLSCREEN_DIALOG"),  EWowFrameStrata::FULLSCREEN_DIALOG},
		{TEXT("TOOLTIP"),            EWowFrameStrata::TOOLTIP},
	};
	if (const EWowFrameStrata* Found = Map.Find(StrataName.ToUpper()))
	{
		return *Found;
	}
	return EWowFrameStrata::MEDIUM;
}

EWowDrawLayer FWowFrameXmlParser::ParseDrawLayer(const FString& LayerName)
{
	static const TMap<FString, EWowDrawLayer> Map = {
		{TEXT("BACKGROUND"), EWowDrawLayer::BACKGROUND},
		{TEXT("BORDER"),     EWowDrawLayer::BORDER},
		{TEXT("ARTWORK"),    EWowDrawLayer::ARTWORK},
		{TEXT("OVERLAY"),    EWowDrawLayer::OVERLAY},
		{TEXT("HIGHLIGHT"),  EWowDrawLayer::HIGHLIGHT},
	};
	if (const EWowDrawLayer* Found = Map.Find(LayerName.ToUpper()))
	{
		return *Found;
	}
	return EWowDrawLayer::ARTWORK;
}

// ─── Helper: parse color from node attributes ──────────────────────────────────

static FLinearColor ParseColor(const FXmlNode* Node)
{
	FLinearColor C = FLinearColor::White;
	if (!Node) return C;
	FString R = Node->GetAttribute(TEXT("r"));
	FString G = Node->GetAttribute(TEXT("g"));
	FString B = Node->GetAttribute(TEXT("b"));
	FString A = Node->GetAttribute(TEXT("a"));
	if (!R.IsEmpty()) C.R = FCString::Atof(*R);
	if (!G.IsEmpty()) C.G = FCString::Atof(*G);
	if (!B.IsEmpty()) C.B = FCString::Atof(*B);
	if (!A.IsEmpty()) C.A = FCString::Atof(*A);
	return C;
}

// ─── Helper: parse Size node ───────────────────────────────────────────────────

static void ParseSize(const FXmlNode* SizeNode, float& OutW, float& OutH)
{
	if (!SizeNode) return;
	FString X = SizeNode->GetAttribute(TEXT("x"));
	FString Y = SizeNode->GetAttribute(TEXT("y"));
	if (!X.IsEmpty()) OutW = FCString::Atof(*X);
	if (!Y.IsEmpty()) OutH = FCString::Atof(*Y);

	// Also check for <AbsDimension> child
	const FXmlNode* AbsDim = SizeNode->FindChildNode(TEXT("AbsDimension"));
	if (AbsDim)
	{
		X = AbsDim->GetAttribute(TEXT("x"));
		Y = AbsDim->GetAttribute(TEXT("y"));
		if (!X.IsEmpty()) OutW = FCString::Atof(*X);
		if (!Y.IsEmpty()) OutH = FCString::Atof(*Y);
	}
}

// ─── Helper: parse Anchor node ─────────────────────────────────────────────────

static FWowAnchor ParseAnchorNode(const FXmlNode* Node)
{
	FWowAnchor Anchor;
	Anchor.Point = FWowFrameXmlParser::ParseAnchorPoint(Node->GetAttribute(TEXT("point")));
	Anchor.RelativeTo = Node->GetAttribute(TEXT("relativeTo"));

	FString RelPoint = Node->GetAttribute(TEXT("relativePoint"));
	if (!RelPoint.IsEmpty())
	{
		Anchor.RelativePoint = FWowFrameXmlParser::ParseAnchorPoint(RelPoint);
	}
	else
	{
		Anchor.RelativePoint = Anchor.Point;
	}

	// Offset from attributes
	FString OX = Node->GetAttribute(TEXT("x"));
	FString OY = Node->GetAttribute(TEXT("y"));
	if (!OX.IsEmpty()) Anchor.OffsetX = FCString::Atof(*OX);
	if (!OY.IsEmpty()) Anchor.OffsetY = FCString::Atof(*OY);

	// Explicit child dimensions override the shorthand attributes.
	const FXmlNode* OffsetNode = Node->FindChildNode(TEXT("Offset"));
	const FXmlNode* Dimensions = OffsetNode ? OffsetNode->FindChildNode(TEXT("AbsDimension")) : Node->FindChildNode(TEXT("AbsDimension"));
	if (!Dimensions) Dimensions = OffsetNode;
	if (Dimensions)
	{
		OX = Dimensions->GetAttribute(TEXT("x"));
		OY = Dimensions->GetAttribute(TEXT("y"));
		if (!OX.IsEmpty()) Anchor.OffsetX = FCString::Atof(*OX);
		if (!OY.IsEmpty()) Anchor.OffsetY = FCString::Atof(*OY);
	}

	return Anchor;
}

// ─── Helper: parse anchors list ────────────────────────────────────────────────

static TArray<FWowAnchor> ParseAnchors(const FXmlNode* AnchorsNode)
{
	TArray<FWowAnchor> Result;
	if (!AnchorsNode) return Result;

	for (const FXmlNode* Child = AnchorsNode->GetFirstChildNode(); Child; Child = Child->GetNextNode())
	{
		if (Child->GetTag().Equals(TEXT("Anchor"), ESearchCase::IgnoreCase))
		{
			Result.Add(ParseAnchorNode(Child));
		}
	}
	return Result;
}

// Preserve the hierarchy: an animation group belongs to its texture, not the frame.
static FWowAnimationDef ParseAnimationNode(const FXmlNode* Node)
{
    FWowAnimationDef D; D.Type=Node->GetTag(); D.Name=Node->GetAttribute(TEXT("name")); D.ParentKey=Node->GetAttribute(TEXT("parentKey"));
    D.Looping=Node->GetAttribute(TEXT("looping")); D.Smoothing=Node->GetAttribute(TEXT("smoothing"));
    const auto Number=[Node](const TCHAR* Key,float Default=0.f) { const auto V=Node->GetAttribute(Key); return V.IsEmpty()?Default:FCString::Atof(*V); };
    D.Duration=Number(TEXT("duration")); D.StartDelay=Number(TEXT("startDelay")); D.EndDelay=Number(TEXT("endDelay"));
    D.Change=Number(TEXT("change")); D.Order=int32(Number(TEXT("order"),1)); D.X=Number(TEXT("offsetX")); D.Y=Number(TEXT("offsetY"));
    for(const auto* C:Node->GetChildrenNodes())
    {
        if(C->GetTag()==TEXT("Scripts")) for(const auto* H:C->GetChildrenNodes()) D.Scripts.Add(H->GetTag(),H->GetContent());
        else D.Children.Add(ParseAnimationNode(C));
    }
    return D;
}
#if HAS_PUGIXML
static FString ReadLuaBody(const pugi::xml_node& Node)
{
    FString Code;
    // XML comments can split an inline Lua body into separate text nodes.
    for (const auto& Part : Node.children())
        if (Part.type() == pugi::node_pcdata || Part.type() == pugi::node_cdata)
            Code += UTF8_TO_TCHAR(Part.value());
    return Code;
}

static FWowAnimationDef ParseAnimationNode(const pugi::xml_node& Node)
{
    FWowAnimationDef D; D.Type=UTF8_TO_TCHAR(Node.name()); D.Name=UTF8_TO_TCHAR(Node.attribute("name").as_string()); D.ParentKey=UTF8_TO_TCHAR(Node.attribute("parentKey").as_string());
    D.Looping=UTF8_TO_TCHAR(Node.attribute("looping").as_string()); D.Smoothing=UTF8_TO_TCHAR(Node.attribute("smoothing").as_string());
    D.Duration=Node.attribute("duration").as_float(); D.StartDelay=Node.attribute("startDelay").as_float(); D.EndDelay=Node.attribute("endDelay").as_float();
    D.Change=Node.attribute("change").as_float(); D.Order=Node.attribute("order").as_int(1); D.X=Node.attribute("offsetX").as_float(); D.Y=Node.attribute("offsetY").as_float();
    for(auto C:Node.children())
    {
        if(C.type()!=pugi::node_element) continue;
        if(FCStringAnsi::Strcmp(C.name(),"Scripts")==0) { for(auto H:C.children()) if(H.type()==pugi::node_element) D.Scripts.Add(UTF8_TO_TCHAR(H.name()),ReadLuaBody(H)); }
        else D.Children.Add(ParseAnimationNode(C));
    }
    return D;
}
#endif

// ─── Helper: parse Texture element ─────────────────────────────────────────────

static FWowTextureElement ParseTextureNode(const FXmlNode* Node)
{
	FWowTextureElement Tex;
    Tex.bXmlDefaults=true;
	Tex.Name = Node->GetAttribute(TEXT("name"));
    Tex.Inherits=Node->GetAttribute(TEXT("inherits")); Tex.bVirtual=Node->GetAttribute(TEXT("virtual")).Equals(TEXT("true"),ESearchCase::IgnoreCase);
	Tex.ParentKey = Node->GetAttribute(TEXT("parentKey"));
    Tex.bHidden=Node->GetAttribute(TEXT("hidden")).Equals(TEXT("true"),ESearchCase::IgnoreCase);
    {const FString Alpha=Node->GetAttribute(TEXT("alpha")); Tex.bHasAlpha=!Alpha.IsEmpty(); if(Tex.bHasAlpha) Tex.Alpha=FMath::Clamp(FCString::Atof(*Alpha),0.f,1.f);}
    Tex.bSetAllPoints=Node->GetAttribute(TEXT("setAllPoints")).Equals(TEXT("true"),ESearchCase::IgnoreCase);
    if(const auto* Anim=Node->FindChildNode(TEXT("Animations"))) for(const auto* C:Anim->GetChildrenNodes()) Tex.Animations.Add(ParseAnimationNode(C));
	Tex.File = Node->GetAttribute(TEXT("file"));
	Tex.bAdditive=Node->GetAttribute(TEXT("alphaMode")).Equals(TEXT("ADD"),ESearchCase::IgnoreCase);

	// Size from attributes or child
	const FXmlNode* SizeNode = Node->FindChildNode(TEXT("Size"));
	ParseSize(SizeNode, Tex.Width, Tex.Height);

	// Anchors
	const FXmlNode* AnchorsNode = Node->FindChildNode(TEXT("Anchors"));
	Tex.Anchors = ParseAnchors(AnchorsNode);

	// TexCoords
	const FXmlNode* TexCoords = Node->FindChildNode(TEXT("TexCoords"));
	if (TexCoords)
	{
        Tex.bHasTexCoords=true;
		FString L = TexCoords->GetAttribute(TEXT("left"));
		FString R = TexCoords->GetAttribute(TEXT("right"));
		FString T = TexCoords->GetAttribute(TEXT("top"));
		FString B = TexCoords->GetAttribute(TEXT("bottom"));
		if (!L.IsEmpty()) Tex.Left = FCString::Atof(*L);
		if (!R.IsEmpty()) Tex.Right = FCString::Atof(*R);
		if (!T.IsEmpty()) Tex.Top = FCString::Atof(*T);
		if (!B.IsEmpty()) Tex.Bottom = FCString::Atof(*B);
	}

	// Color
	const FXmlNode* ColorNode = Node->FindChildNode(TEXT("Color"));
	if (ColorNode)
	{
		Tex.VertexColor = ParseColor(ColorNode);
		Tex.bHasColor = true;
	}

	return Tex;
}

// ─── Helper: parse FontString element ──────────────────────────────────────────

static FWowFontStringElement ParseFontStringNode(const FXmlNode* Node)
{
	FWowFontStringElement FS;
	FS.bHasHidden = !Node->GetAttribute(TEXT("hidden")).IsEmpty();
	FS.bHidden = Node->GetAttribute(TEXT("hidden")).Equals(TEXT("true"), ESearchCase::IgnoreCase);
	FS.Name = Node->GetAttribute(TEXT("name"));
	FS.ParentKey = Node->GetAttribute(TEXT("parentKey"));
	FS.Inherits = Node->GetAttribute(TEXT("inherits"));
	FS.Text = Node->GetAttribute(TEXT("text"));

	FString JH = Node->GetAttribute(TEXT("justifyH"));
	FString JV = Node->GetAttribute(TEXT("justifyV"));
	if (!JH.IsEmpty()) FS.JustifyH = JH;
	if (!JV.IsEmpty()) FS.JustifyV = JV;
    FS.bHasJustifyH=!JH.IsEmpty(); FS.bHasJustifyV=!JV.IsEmpty();

	// Size
	const FXmlNode* SizeNode = Node->FindChildNode(TEXT("Size"));
	ParseSize(SizeNode, FS.Width, FS.Height);
	if (SizeNode)
	{
		const FXmlNode* Dim = SizeNode->FindChildNode(TEXT("AbsDimension"));
		FS.bHasWidth = !SizeNode->GetAttribute(TEXT("x")).IsEmpty() || (Dim && !Dim->GetAttribute(TEXT("x")).IsEmpty());
		FS.bHasHeight = !SizeNode->GetAttribute(TEXT("y")).IsEmpty() || (Dim && !Dim->GetAttribute(TEXT("y")).IsEmpty());
	}

	// Anchors
	const FXmlNode* AnchorsNode = Node->FindChildNode(TEXT("Anchors"));
	FS.Anchors = ParseAnchors(AnchorsNode);

	// Color
	const FXmlNode* ColorNode = Node->FindChildNode(TEXT("Color"));
	if (ColorNode)
	{
		FS.Color = ParseColor(ColorNode);
		FS.bHasColor = true;
	}

	// FontHeight
	const FXmlNode* FontHeightNode = Node->FindChildNode(TEXT("FontHeight"));
	if (FontHeightNode)
	{
		const FXmlNode* AbsVal = FontHeightNode->FindChildNode(TEXT("AbsValue"));
		if (AbsVal)
		{
			FString Val = AbsVal->GetAttribute(TEXT("val"));
			if (!Val.IsEmpty()) FS.FontHeight = FCString::Atof(*Val);
		}
	}

	FString FontFlags = Node->GetAttribute(TEXT("outline"));
	if (!FontFlags.IsEmpty()) FS.FontFlags = FontFlags;

	return FS;
}

// ─── Helper: parse Layers ──────────────────────────────────────────────────────

static TArray<FWowLayer> ParseLayers(const FXmlNode* LayersNode)
{
	TArray<FWowLayer> Result;
	if (!LayersNode) return Result;

	int32 RegionOrder = 0;
	for (const FXmlNode* LayerNode = LayersNode->GetFirstChildNode(); LayerNode; LayerNode = LayerNode->GetNextNode())
	{
		if (!LayerNode->GetTag().Equals(TEXT("Layer"), ESearchCase::IgnoreCase))
		{
			continue;
		}

		FWowLayer Layer;
		FString LevelStr = LayerNode->GetAttribute(TEXT("level"));
		if (!LevelStr.IsEmpty())
		{
			Layer.Level = FWowFrameXmlParser::ParseDrawLayer(LevelStr);
		}

		for (const FXmlNode* Elem = LayerNode->GetFirstChildNode(); Elem; Elem = Elem->GetNextNode())
		{
			FString Tag = Elem->GetTag();
			if (Tag.Equals(TEXT("Texture"), ESearchCase::IgnoreCase))
			{
				Layer.Textures.Add_GetRef(ParseTextureNode(Elem)).XmlRegionOrder = RegionOrder++;
			}
			else if (Tag.Equals(TEXT("FontString"), ESearchCase::IgnoreCase))
			{
				Layer.FontStrings.Add_GetRef(ParseFontStringNode(Elem)).XmlRegionOrder = RegionOrder++;
			}
		}

		Result.Add(MoveTemp(Layer));
	}
	return Result;
}

static EWowColorSelectPart ParseColorSelectPart(EWowFrameType Type, const FString& Tag)
{
    if (Type == EWowFrameType::ColorSelect)
    {
        if (Tag == TEXT("ColorWheelTexture")) return EWowColorSelectPart::Wheel;
        if (Tag == TEXT("ColorWheelThumbTexture")) return EWowColorSelectPart::WheelThumb;
        if (Tag == TEXT("ColorValueTexture")) return EWowColorSelectPart::Value;
        if (Tag == TEXT("ColorValueThumbTexture")) return EWowColorSelectPart::ValueThumb;
    }
    return EWowColorSelectPart::None;
}

static void AppendInlineTexturesToLayers(FWowFrameDef& Def, TArray<FWowTextureElement>& InlineTextures)
{
	if (InlineTextures.Num() == 0)
	{
		return;
	}

	for (FWowLayer& Layer : Def.Layers)
	{
		if (Layer.Level == EWowDrawLayer::ARTWORK)
		{
			Layer.Textures.Append(InlineTextures);
			InlineTextures.Reset();
			return;
		}
	}

	FWowLayer InlineLayer;
	InlineLayer.Level = EWowDrawLayer::ARTWORK;
	InlineLayer.Textures = MoveTemp(InlineTextures);
	Def.Layers.Add(MoveTemp(InlineLayer));
}

// ─── Helper: parse Scripts ─────────────────────────────────────────────────────

static TArray<FWowScriptHandler> ParseScripts(const FXmlNode* ScriptsNode)
{
	TArray<FWowScriptHandler> Result;
	if (!ScriptsNode) return Result;

	for (const FXmlNode* Child = ScriptsNode->GetFirstChildNode(); Child; Child = Child->GetNextNode())
	{
		FWowScriptHandler Handler;
		Handler.Event = Child->GetTag();
		Handler.Code = Child->GetContent();
		Handler.File = Child->GetAttribute(TEXT("function"));
		// Some scripts use a "file" attribute instead
		FString FileAttr = Child->GetAttribute(TEXT("file"));
		if (!FileAttr.IsEmpty())
		{
			Handler.File = FileAttr;
		}
		if (!IsEmptyScriptChain(Handler, *Child->GetAttribute(TEXT("inherit"))))
		{
			Result.Add(MoveTemp(Handler));
		}
	}
	return Result;
}

static void CollectNamedObjectGlobals(const FXmlNode* Node, TArray<FString>& OutNames)
{
	if (!Node)
	{
		return;
	}

	for (const FXmlNode* Child = Node->GetFirstChildNode(); Child; Child = Child->GetNextNode())
	{
		const FString Name = Child->GetAttribute(TEXT("name"));
		if (!Name.IsEmpty())
		{
			OutNames.AddUnique(Name);
		}

		CollectNamedObjectGlobals(Child, OutNames);
	}
}

static void CollectNamedObjectGlobals_Pugi(const pugi::xml_node& Node, TArray<FString>& OutNames)
{
	for (pugi::xml_node Child = Node.first_child(); Child; Child = Child.next_sibling())
	{
		if (Child.type() != pugi::node_element)
		{
			continue;
		}

		const FString Name = UTF8_TO_TCHAR(Child.attribute("name").as_string());
		if (!Name.IsEmpty())
		{
			OutNames.AddUnique(Name);
		}

		CollectNamedObjectGlobals_Pugi(Child, OutNames);
	}
}

// ─── Helper: parse Backdrop ────────────────────────────────────────────────────

static FWowBackdrop ParseBackdropNode(const FXmlNode* Node)
{
	FWowBackdrop BD;
	BD.BgFile = Node->GetAttribute(TEXT("bgFile"));
	BD.EdgeFile = Node->GetAttribute(TEXT("edgeFile"));

	FString ES = Node->GetAttribute(TEXT("edgeSize"));
	if (!ES.IsEmpty()) BD.EdgeSize = FCString::Atof(*ES);
    if(const auto* Size=Node->FindChildNode(TEXT("EdgeSize"))) if(const auto* Abs=Size->FindChildNode(TEXT("AbsValue"))) BD.EdgeSize=FCString::Atof(*Abs->GetAttribute(TEXT("val")));

	FString Tile = Node->GetAttribute(TEXT("tile"));
	BD.Tile = Tile.Equals(TEXT("true"), ESearchCase::IgnoreCase);

	FString TS = Node->GetAttribute(TEXT("tileSize"));
	if (!TS.IsEmpty()) BD.TileSize = FCString::Atof(*TS);
    if(const auto* Size=Node->FindChildNode(TEXT("TileSize"))) if(const auto* Abs=Size->FindChildNode(TEXT("AbsValue"))) BD.TileSize=FCString::Atof(*Abs->GetAttribute(TEXT("val")));

	// BackgroundInsets
	const FXmlNode* Insets = Node->FindChildNode(TEXT("BackgroundInsets"));
	if (!Insets) Insets = Node->FindChildNode(TEXT("EdgeSize"));
	if (Insets)
	{
		const FXmlNode* AbsInset = Insets->FindChildNode(TEXT("AbsInset"));
		if (AbsInset)
		{
			FString L = AbsInset->GetAttribute(TEXT("left"));
			FString R = AbsInset->GetAttribute(TEXT("right"));
			FString T = AbsInset->GetAttribute(TEXT("top"));
			FString B = AbsInset->GetAttribute(TEXT("bottom"));
			if (!L.IsEmpty()) BD.InsetLeft = FCString::Atof(*L);
			if (!R.IsEmpty()) BD.InsetRight = FCString::Atof(*R);
			if (!T.IsEmpty()) BD.InsetTop = FCString::Atof(*T);
			if (!B.IsEmpty()) BD.InsetBottom = FCString::Atof(*B);
		}
	}

    if(const auto* Color=Node->FindChildNode(TEXT("Color"))) BD.Color=ParseColor(Color);
    if(const auto* Color=Node->FindChildNode(TEXT("BorderColor"))) BD.BorderColor=ParseColor(Color);
	return BD;
}

// ─── Set of recognized frame type tags ─────────────────────────────────────────

static bool IsFrameTypeTag(const FString& Tag)
{
	static const TSet<FString> FrameTags = {
		TEXT("Frame"), TEXT("Button"), TEXT("CheckButton"), TEXT("EditBox"),
		TEXT("ScrollFrame"), TEXT("ScrollingMessageFrame"), TEXT("MessageFrame"),
		TEXT("SimpleHTML"), TEXT("Slider"), TEXT("StatusBar"), TEXT("Cooldown"),
		TEXT("ColorSelect"), TEXT("GameTooltip"), TEXT("Minimap"),
		TEXT("Model"), TEXT("PlayerModel"), TEXT("DressUpModel"),
		TEXT("TabardModel"), TEXT("WorldFrame"), TEXT("QuestPOIFrame")
	};
	return FrameTags.Contains(Tag);
}

// ─── Forward declare ───────────────────────────────────────────────────────────

static FWowFrameDef ParseFrameNode(const FXmlNode* Node);
static FWowTextureElement ParseTextureNode(const FXmlNode* Node);

#if HAS_PUGIXML
static TArray<FWowAnchor> ParseAnchors_Pugi(const pugi::xml_node& Anchors)
{
	TArray<FWowAnchor> Result;
	for (const pugi::xml_node Node : Anchors.children("Anchor"))
	{
		FWowAnchor& Anchor = Result.AddDefaulted_GetRef();
		Anchor.Point = FWowFrameXmlParser::ParseAnchorPoint(UTF8_TO_TCHAR(Node.attribute("point").as_string()));
		Anchor.RelativeTo = UTF8_TO_TCHAR(Node.attribute("relativeTo").as_string());
		const char* RelativePoint = Node.attribute("relativePoint").as_string();
		Anchor.RelativePoint = RelativePoint[0]
			? FWowFrameXmlParser::ParseAnchorPoint(UTF8_TO_TCHAR(RelativePoint))
			: Anchor.Point;
		Anchor.OffsetX = Node.attribute("x").as_float();
		Anchor.OffsetY = Node.attribute("y").as_float();

		const auto Offset = Node.child("Offset");
		auto Dimensions = Offset ? Offset.child("AbsDimension") : Node.child("AbsDimension");
		if (!Dimensions) Dimensions = Offset;
		if (Dimensions)
		{
			Anchor.OffsetX = Dimensions.attribute("x").as_float(Anchor.OffsetX);
			Anchor.OffsetY = Dimensions.attribute("y").as_float(Anchor.OffsetY);
		}
	}
	return Result;
}

static FWowFrameDef ParseFrameNode_Pugi(const pugi::xml_node& Node)
{
	FWowFrameDef Def;
	int32 RegionOrder = 0;
	Def.Type = FWowFrameXmlParser::ParseFrameType(UTF8_TO_TCHAR(Node.name()));
	Def.Name = UTF8_TO_TCHAR(Node.attribute("name").as_string());
	Def.ButtonText = UTF8_TO_TCHAR(Node.attribute("text").as_string());
    if(Node.attribute("displayDuration")) Def.MessageDuration=FMath::Max(0.f,Node.attribute("displayDuration").as_float());
    if(Node.attribute("fadeDuration")) Def.MessageFade=FMath::Max(0.f,Node.attribute("fadeDuration").as_float());
    if(Node.attribute("fading")) Def.MessageFading=Node.attribute("fading").as_bool()?1:0;
    Def.MessageInsertMode=UTF8_TO_TCHAR(Node.attribute("insertMode").as_string());
	Def.bMultiLine=Node.attribute("multiLine").as_bool(false);
	Def.EditBoxLetters=Node.attribute("letters").as_int(0);
	Def.ParentKey = UTF8_TO_TCHAR(Node.attribute("parentKey").as_string());
	Def.Parent = UTF8_TO_TCHAR(Node.attribute("parent").as_string());
	Def.Inherits = UTF8_TO_TCHAR(Node.attribute("inherits").as_string());
	Def.bVirtual = Node.attribute("virtual").as_bool(false);
	Def.bHidden = Node.attribute("hidden").as_bool(false);
	Def.bHiddenSpecified = bool(Node.attribute("hidden"));
	Def.bSetAllPoints = Node.attribute("setAllPoints").as_bool(false);
	Def.bEnableMouse = Node.attribute("enableMouse").as_bool(false);
    Def.bHasEnableMouse=bool(Node.attribute("enableMouse"));
	Def.bEnableKeyboard = Node.attribute("enableKeyboard").as_bool(false);
	Def.bMovable=Node.attribute("movable").as_bool(false);
	Def.bResizable=Node.attribute("resizable").as_bool(false);
	Def.bDontSavePosition=Node.attribute("dontSavePosition").as_bool(false);
	Def.bDontSavePositionSpecified=bool(Node.attribute("dontSavePosition"));
	Def.bClampedToScreen=Node.attribute("clampedToScreen").as_bool(false);
	Def.bMotionScriptsWhileDisabled=Node.attribute("motionScriptsWhileDisabled").as_bool(false);
	Def.Scale = Node.attribute("scale").as_float(1.f);
    if(Def.Type==EWowFrameType::Model || Def.Type==EWowFrameType::PlayerModel || Def.Type==EWowFrameType::DressUpModel || Def.Type==EWowFrameType::TabardModel) { Def.ModelScale=Def.Scale; Def.Scale=1; }
    if(Def.Type==EWowFrameType::Model) Def.ModelFile=UTF8_TO_TCHAR(Node.attribute("file").as_string());

	const char* Strata = Node.attribute("frameStrata").as_string("");
	if (Strata[0]) Def.Strata = FWowFrameXmlParser::ParseStrata(UTF8_TO_TCHAR(Strata));

	Def.FrameLevel = Node.attribute("frameLevel").as_int(0);
	Def.FrameID = Node.attribute("id").as_int(0);
	Def.Orientation = UTF8_TO_TCHAR(Node.attribute("orientation").as_string());
    if (Def.Type == EWowFrameType::StatusBar)
        if (const auto Layer = Node.attribute("drawLayer"))
            Def.BarDrawLayer = FWowFrameXmlParser::ParseDrawLayer(UTF8_TO_TCHAR(Layer.as_string()));
	Def.MinValue = Node.attribute("minValue").as_float(0.0f);
	Def.MaxValue = Node.attribute("maxValue").as_float(100.0f);
	Def.DefaultValue = Node.attribute("defaultValue").as_float(0.0f);
    Def.ValueStep=Node.attribute("valueStep").as_float(.001f);
    Def.SliderProperties=(Node.attribute("minValue")?1:0)|(Node.attribute("maxValue")?2:0)|(Node.attribute("defaultValue")?4:0)|(Node.attribute("valueStep")?8:0);
	TArray<FWowTextureElement> InlineTextures;

	// Parse child elements
	for (pugi::xml_node Child = Node.first_child(); Child; Child = Child.next_sibling())
	{
		if (Child.type() != pugi::node_element) continue;
		FString Tag = UTF8_TO_TCHAR(Child.name());

		if (Tag == TEXT("Size"))
		{
			pugi::xml_node AbsDim = Child.child("AbsDimension");
			if (!AbsDim) AbsDim = Child;
			if (AbsDim)
			{
				Def.Width = AbsDim.attribute("x").as_float(0.0f);
				Def.Height = AbsDim.attribute("y").as_float(0.0f);
			}
		}
		else if(Tag==TEXT("HitRectInsets"))
		{
			auto Insets=Child.child("AbsInset"); if(!Insets) Insets=Child;
			Def.HitInsets=FVector4(Insets.attribute("left").as_float(),Insets.attribute("right").as_float(),Insets.attribute("top").as_float(),Insets.attribute("bottom").as_float());
		}
		else if (Tag == TEXT("Anchors"))
		{
			Def.Anchors.Append(ParseAnchors_Pugi(Child));
		}
		else if (Tag == TEXT("Layers"))
		{
			for (pugi::xml_node Layer = Child.child("Layer"); Layer; Layer = Layer.next_sibling("Layer"))
			{
				FWowLayer L;
				L.Level = FWowFrameXmlParser::ParseDrawLayer(UTF8_TO_TCHAR(Layer.attribute("level").as_string("ARTWORK")));
				for (pugi::xml_node Tex = Layer.first_child(); Tex; Tex = Tex.next_sibling())
				{
					if (Tex.type() != pugi::node_element) continue;
					FString TexTag = UTF8_TO_TCHAR(Tex.name());
					if (TexTag == TEXT("Texture"))
					{
						FWowTextureElement T;
						T.Name = UTF8_TO_TCHAR(Tex.attribute("name").as_string());
                        T.Inherits=UTF8_TO_TCHAR(Tex.attribute("inherits").as_string()); T.bVirtual=Tex.attribute("virtual").as_bool(false);
						T.ParentKey = UTF8_TO_TCHAR(Tex.attribute("parentKey").as_string());
						T.File = UTF8_TO_TCHAR(Tex.attribute("file").as_string());
						T.bAdditive=FString(UTF8_TO_TCHAR(Tex.attribute("alphaMode").as_string())).Equals(TEXT("ADD"),ESearchCase::IgnoreCase);
						T.bSetAllPoints = Tex.attribute("setAllPoints").as_bool(false);
						T.bHidden = Tex.attribute("hidden").as_bool(false);
                        T.bHasAlpha=bool(Tex.attribute("alpha")); T.Alpha=FMath::Clamp(Tex.attribute("alpha").as_float(1.f),0.f,1.f);

						// Size
						pugi::xml_node TexSize = Tex.child("Size");
						if (TexSize)
						{
							pugi::xml_node TexAbsDim = TexSize.child("AbsDimension");
							if (!TexAbsDim) TexAbsDim = TexSize;
							if (TexAbsDim)
							{
								T.Width = TexAbsDim.attribute("x").as_float(0.0f);
								T.Height = TexAbsDim.attribute("y").as_float(0.0f);
							}
						}

						T.Anchors = ParseAnchors_Pugi(Tex.child("Anchors"));

						// TexCoords
						pugi::xml_node TexCoords = Tex.child("TexCoords");
						if (TexCoords)
						{
							T.bHasTexCoords=true;
                            T.Left = TexCoords.attribute("left").as_float(0.0f);
							T.Right = TexCoords.attribute("right").as_float(1.0f);
							T.Top = TexCoords.attribute("top").as_float(0.0f);
							T.Bottom = TexCoords.attribute("bottom").as_float(1.0f);
						}

						// Color
						pugi::xml_node TexColor = Tex.child("Color");
						if (TexColor)
						{
							T.bHasColor = true;
							T.VertexColor = FLinearColor(
								TexColor.attribute("r").as_float(1.0f),
								TexColor.attribute("g").as_float(1.0f),
								TexColor.attribute("b").as_float(1.0f),
								TexColor.attribute("a").as_float(1.0f));
						}

						if(const auto Anim=Tex.child("Animations")) for(auto C:Anim.children()) if(C.type()==pugi::node_element) T.Animations.Add(ParseAnimationNode(C));
						T.bXmlDefaults=true;
						T.XmlRegionOrder = RegionOrder++;
						L.Textures.Add(MoveTemp(T));
					}
					else if (TexTag == TEXT("FontString"))
					{
						FWowFontStringElement FS;
						FS.bHasHidden = bool(Tex.attribute("hidden"));
						FS.bHidden = Tex.attribute("hidden").as_bool(false);
						FS.Name = UTF8_TO_TCHAR(Tex.attribute("name").as_string());
						FS.ParentKey = UTF8_TO_TCHAR(Tex.attribute("parentKey").as_string());
						FS.Text = UTF8_TO_TCHAR(Tex.attribute("text").as_string());
						FS.Inherits = UTF8_TO_TCHAR(Tex.attribute("inherits").as_string());
                        FS.JustifyH=UTF8_TO_TCHAR(Tex.attribute("justifyH").as_string("CENTER"));
                        FS.JustifyV=UTF8_TO_TCHAR(Tex.attribute("justifyV").as_string("MIDDLE"));
                        FS.bHasJustifyH=bool(Tex.attribute("justifyH")); FS.bHasJustifyV=bool(Tex.attribute("justifyV"));

						// Size
						pugi::xml_node FSSize = Tex.child("Size");
						if (FSSize)
						{
							pugi::xml_node FSAbsDim = FSSize.child("AbsDimension");
							if (!FSAbsDim) FSAbsDim = FSSize;
							if (FSAbsDim)
							{
								FS.Width = FSAbsDim.attribute("x").as_float(0.0f);
								FS.Height = FSAbsDim.attribute("y").as_float(0.0f);
								FS.bHasWidth = bool(FSAbsDim.attribute("x"));
								FS.bHasHeight = bool(FSAbsDim.attribute("y"));
							}
						}

						FS.Anchors = ParseAnchors_Pugi(Tex.child("Anchors"));

						pugi::xml_node FH = Tex.child("FontHeight");
						if (FH)
						{
							pugi::xml_node AbsVal = FH.child("AbsValue");
							if (AbsVal) FS.FontHeight = AbsVal.attribute("val").as_float(12.0f);
						}
						pugi::xml_node Color = Tex.child("Color");
						if (Color)
						{
							FS.Color = FLinearColor(
								Color.attribute("r").as_float(1.0f),
								Color.attribute("g").as_float(1.0f),
								Color.attribute("b").as_float(1.0f),
								Color.attribute("a").as_float(1.0f));
							FS.bHasColor = true;
						}
						FS.XmlRegionOrder = RegionOrder++;
						L.FontStrings.Add(MoveTemp(FS));
					}
				}
				Def.Layers.Add(L);
			}
		}
		else if (Tag == TEXT("Scripts"))
		{
			for (pugi::xml_node Script = Child.first_child(); Script; Script = Script.next_sibling())
			{
				if (Script.type() != pugi::node_element) continue;
				FWowScriptHandler SH;
				SH.Event = UTF8_TO_TCHAR(Script.name());
				SH.Code = ReadLuaBody(Script);
				SH.File = UTF8_TO_TCHAR(Script.attribute("function").as_string());
				if (SH.File.IsEmpty())
				{
					SH.File = UTF8_TO_TCHAR(Script.attribute("file").as_string());
				}
				// An explicit empty handler clears the same script inherited from a template.
				if (!IsEmptyScriptChain(SH, UTF8_TO_TCHAR(Script.attribute("inherit").as_string())))
				{
					Def.Scripts.Add(MoveTemp(SH));
				}
			}
		}
		else if (Tag == TEXT("Animations"))
		{
			CollectNamedObjectGlobals_Pugi(Child, Def.NamedObjectGlobals);
            for(auto Animation:Child.children()) if(Animation.type()==pugi::node_element) Def.Animations.Add(ParseAnimationNode(Animation));
		}
		else if (Tag == TEXT("Frames"))
		{
			for (pugi::xml_node ChildFrame = Child.first_child(); ChildFrame; ChildFrame = ChildFrame.next_sibling())
			{
				if (ChildFrame.type() != pugi::node_element) continue;
				Def.Children.Add(ParseFrameNode_Pugi(ChildFrame));
			}
		}
		else if (Tag == TEXT("ScrollChild"))
		{
			for (pugi::xml_node ChildFrame = Child.first_child(); ChildFrame; ChildFrame = ChildFrame.next_sibling())
			{
				if (ChildFrame.type() != pugi::node_element) continue;
				if (IsFrameTypeTag(UTF8_TO_TCHAR(ChildFrame.name())))
				{
					auto ScrollChild=ParseFrameNode_Pugi(ChildFrame); ScrollChild.bScrollChild=true;
					Def.Children.Add(MoveTemp(ScrollChild));
				}
			}
		}
		else if (Tag == TEXT("Backdrop"))
		{
			FWowBackdrop BD;
			BD.BgFile = UTF8_TO_TCHAR(Child.attribute("bgFile").as_string());
			BD.EdgeFile = UTF8_TO_TCHAR(Child.attribute("edgeFile").as_string());
			BD.Tile = Child.attribute("tile").as_bool(false);
			pugi::xml_node ES = Child.child("EdgeSize");
			if (ES) BD.EdgeSize = (ES.child("AbsValue")?ES.child("AbsValue"):ES).attribute("val").as_float(0);
			pugi::xml_node TS = Child.child("TileSize");
			if (TS) BD.TileSize = (TS.child("AbsValue")?TS.child("AbsValue"):TS).attribute("val").as_float(0);
			auto Insets=Child.child("BackgroundInsets"); if(Insets.child("AbsInset")) Insets=Insets.child("AbsInset");
			BD.InsetLeft=Insets.attribute("left").as_float(); BD.InsetRight=Insets.attribute("right").as_float();
			BD.InsetTop=Insets.attribute("top").as_float(); BD.InsetBottom=Insets.attribute("bottom").as_float();
			for(const char* Name:{"Color","BorderColor"}) if(auto Color=Child.child(Name))
			{
				FLinearColor Value(Color.attribute("r").as_float(1),Color.attribute("g").as_float(1),Color.attribute("b").as_float(1),Color.attribute("a").as_float(1));
				if(FCStringAnsi::Strcmp(Name,"Color")==0) BD.Color=Value; else BD.BorderColor=Value;
			}
			Def.Backdrop = BD;
		}
		else if (Tag == TEXT("NormalTexture"))
		{
			Def.NormalTexture = UTF8_TO_TCHAR(Child.attribute("file").as_string());
			Def.NormalTextureName = UTF8_TO_TCHAR(Child.attribute("name").as_string());
			Def.NormalTextureParentKey = UTF8_TO_TCHAR(Child.attribute("parentKey").as_string());
		}
		else if(Tag==TEXT("CheckedTexture")) { Def.CheckedTexture=UTF8_TO_TCHAR(Child.attribute("file").as_string()); }
		else if (Tag == TEXT("PushedTexture"))
		{
			Def.PushedTexture = UTF8_TO_TCHAR(Child.attribute("file").as_string());
			Def.PushedTextureName = UTF8_TO_TCHAR(Child.attribute("name").as_string());
			Def.PushedTextureParentKey = UTF8_TO_TCHAR(Child.attribute("parentKey").as_string());
		}
		else if (Tag == TEXT("HighlightTexture"))
		{
			Def.HighlightTexture = UTF8_TO_TCHAR(Child.attribute("file").as_string());
			Def.HighlightTextureName = UTF8_TO_TCHAR(Child.attribute("name").as_string());
			Def.HighlightTextureParentKey = UTF8_TO_TCHAR(Child.attribute("parentKey").as_string());
		}
		else if (Tag == TEXT("DisabledTexture"))
		{
			Def.DisabledTexture = UTF8_TO_TCHAR(Child.attribute("file").as_string());
			Def.DisabledTextureName = UTF8_TO_TCHAR(Child.attribute("name").as_string());
			Def.DisabledTextureParentKey = UTF8_TO_TCHAR(Child.attribute("parentKey").as_string());
		}
        else if (Tag == TEXT("BarTexture"))
        {
            pugi::xml_document Document;
            auto Frame = Document.append_child("Frame");
            auto Texture = Frame.append_child("Layers").append_child("Layer").append_copy(Child);
            Texture.set_name("Texture");
            const auto Parsed = ParseFrameNode_Pugi(Frame);
            if (!Parsed.Layers.IsEmpty() && !Parsed.Layers[0].Textures.IsEmpty())
                Def.BarTexture = Parsed.Layers[0].Textures[0];
        }
		else if (Tag == TEXT("BarColor"))
			Def.BarColor = FLinearColor(Child.attribute("r").as_float(1), Child.attribute("g").as_float(1),
				Child.attribute("b").as_float(1), Child.attribute("a").as_float(1));
        else if (const auto Part = ParseColorSelectPart(Def.Type, Tag); Part != EWowColorSelectPart::None)
        {
            pugi::xml_document Document;
            auto Frame = Document.append_child("Frame");
            auto Texture = Frame.append_child("Layers").append_child("Layer").append_copy(Child);
            Texture.set_name("Texture");
            const auto Parsed = ParseFrameNode_Pugi(Frame);
            if (!Parsed.Layers.IsEmpty() && !Parsed.Layers[0].Textures.IsEmpty())
            {
                auto Region = Parsed.Layers[0].Textures[0];
                Region.ColorSelectPart = Part;
                if (Region.Name.IsEmpty()) Region.Name = TEXT("$parent") + Tag;
                InlineTextures.Add(MoveTemp(Region));
            }
        }
		else if (Tag == TEXT("ThumbTexture"))
		{
            pugi::xml_document Document; auto Frame=Document.append_child("Frame");
            auto Texture=Frame.append_child("Layers").append_child("Layer").append_copy(Child); Texture.set_name("Texture");
            const auto Parsed=ParseFrameNode_Pugi(Frame);
            if(Parsed.Layers.Num() && Parsed.Layers[0].Textures.Num())
            {
                auto Thumb=Parsed.Layers[0].Textures[0]; Thumb.bSliderThumb=true;
                if(Thumb.Name.IsEmpty()) Thumb.Name=TEXT("$parentThumbTexture"); InlineTextures.Add(Thumb);
            }
		}
		else if(Tag==TEXT("FontString") && Def.Type==EWowFrameType::EditBox)
        {
            Def.EditFont=UTF8_TO_TCHAR(Child.attribute("inherits").as_string());
        }
        else if (Tag == TEXT("FontString") && Def.Type == EWowFrameType::SimpleHTML)
        {
            Def.SimpleHtmlFont = UTF8_TO_TCHAR(Child.attribute("inherits").as_string());
        }
        else if(Tag==TEXT("FontString") && (Def.Type==EWowFrameType::MessageFrame || Def.Type==EWowFrameType::ScrollingMessageFrame))
        {
            Def.MessageFont=UTF8_TO_TCHAR(Child.attribute("inherits").as_string());
            Def.MessageJustifyH=UTF8_TO_TCHAR(Child.attribute("justifyH").as_string());
            if(const auto Attribute=Child.attribute("indented")) Def.MessageIndented=Attribute.as_bool()?1:0;
            if(const auto Attribute=Child.attribute("nonspacewrap")) Def.MessageNonSpaceWrap=Attribute.as_bool()?1:0;
        }
		else if(Tag==TEXT("NormalFont") || Tag==TEXT("HighlightFont") || Tag==TEXT("DisabledFont"))
        {
            const FString Font=UTF8_TO_TCHAR(Child.attribute("style").as_string());
            if(Tag==TEXT("NormalFont")) Def.NormalFont=Font; else if(Tag==TEXT("HighlightFont")) Def.HighlightFont=Font; else Def.DisabledFont=Font;
        }
		else if (Tag == TEXT("ButtonText"))
		{
			pugi::xml_node FS = Child.child("FontString");
			const FString Caption=FS ? UTF8_TO_TCHAR(FS.attribute("text").as_string()) : UTF8_TO_TCHAR(Child.child_value());
			if(!Caption.IsEmpty()) Def.ButtonText=Caption;
			// ButtonText uses the same sizing/anchor/font contract as FontString.
			pugi::xml_document RegionDocument; auto Frame=RegionDocument.append_child("Frame");
			auto Layer=Frame.append_child("Layers").append_child("Layer"); Layer.append_attribute("level")="OVERLAY";
			auto Region=Layer.append_copy(FS?FS:Child); Region.set_name("FontString");
			auto Parsed=ParseFrameNode_Pugi(Frame);
			for(auto& ParsedLayer:Parsed.Layers)
			{
				for(auto& Text:ParsedLayer.FontStrings) { if(Text.Name.IsEmpty()) Text.Name=TEXT("$parentText"); if(Text.Text.IsEmpty()) Text.Text=Def.ButtonText; }
				for (FWowFontStringElement& FontString : ParsedLayer.FontStrings)
                    FontString.XmlRegionOrder = RegionOrder++;
				Def.Layers.Add(MoveTemp(ParsedLayer));
			}
		}
	}

	AppendInlineTexturesToLayers(Def, InlineTextures);

	for(pugi::xml_node Child=Node.first_child(); Child; Child=Child.next_sibling())
	{
		const FString Tag=UTF8_TO_TCHAR(Child.name());
		if(Tag!=TEXT("NormalTexture") && Tag!=TEXT("PushedTexture") && Tag!=TEXT("DisabledTexture") && Tag!=TEXT("HighlightTexture") && Tag!=TEXT("CheckedTexture") && Tag!=TEXT("DisabledCheckedTexture")) continue;
		// Reuse the ordinary texture parser, including size, anchors and UVs.
		pugi::xml_document Document;
		auto Frame=Document.append_child("Frame");
		auto Texture=Frame.append_child("Layers").append_child("Layer").append_copy(Child);
		Texture.set_name("Texture");
		const auto Parsed=ParseFrameNode_Pugi(Frame);
		if(Parsed.Layers.Num() && Parsed.Layers[0].Textures.Num()) Def.ButtonTextureRegions.Add(Tag.LeftChop(7),Parsed.Layers[0].Textures[0]);
	}

	return Def;
}
#endif

// ─── Parse a frame node recursively ────────────────────────────────────────────

static FWowFrameDef ParseFrameNode(const FXmlNode* Node)
{
	FWowFrameDef Def;
	Def.Type = FWowFrameXmlParser::ParseFrameType(Node->GetTag());
	Def.Name = Node->GetAttribute(TEXT("name"));
	Def.ButtonText = Node->GetAttribute(TEXT("text"));
    const FString Duration=Node->GetAttribute(TEXT("displayDuration")),Fade=Node->GetAttribute(TEXT("fadeDuration")),Fading=Node->GetAttribute(TEXT("fading"));
    if(!Duration.IsEmpty()) Def.MessageDuration=FMath::Max(0.f,FCString::Atof(*Duration)); if(!Fade.IsEmpty()) Def.MessageFade=FMath::Max(0.f,FCString::Atof(*Fade));
    if(!Fading.IsEmpty()) Def.MessageFading=Fading.Equals(TEXT("true"),ESearchCase::IgnoreCase)?1:0; Def.MessageInsertMode=Node->GetAttribute(TEXT("insertMode"));
	Def.bMultiLine=Node->GetAttribute(TEXT("multiLine")).Equals(TEXT("true"),ESearchCase::IgnoreCase);
	Def.EditBoxLetters=FCString::Atoi(*Node->GetAttribute(TEXT("letters")));
	Def.ParentKey = Node->GetAttribute(TEXT("parentKey"));
	Def.Parent = Node->GetAttribute(TEXT("parent"));
	Def.Inherits = Node->GetAttribute(TEXT("inherits"));
	TArray<FWowTextureElement> InlineTextures;

	FString Virtual = Node->GetAttribute(TEXT("virtual"));
	Def.bVirtual = Virtual.Equals(TEXT("true"), ESearchCase::IgnoreCase);

	FString Hidden = Node->GetAttribute(TEXT("hidden"));
	Def.bHidden = Hidden.Equals(TEXT("true"), ESearchCase::IgnoreCase);
	Def.bHiddenSpecified = !Hidden.IsEmpty();

	FString SetAllPoints = Node->GetAttribute(TEXT("setAllPoints"));
	Def.bSetAllPoints = SetAllPoints.Equals(TEXT("true"), ESearchCase::IgnoreCase);

	FString EnableMouse = Node->GetAttribute(TEXT("enableMouse"));
	Def.bEnableMouse = EnableMouse.Equals(TEXT("true"), ESearchCase::IgnoreCase);
    Def.bHasEnableMouse=!EnableMouse.IsEmpty();

	FString EnableKeyboard = Node->GetAttribute(TEXT("enableKeyboard"));
	Def.bEnableKeyboard = EnableKeyboard.Equals(TEXT("true"), ESearchCase::IgnoreCase);
	Def.bMovable=Node->GetAttribute(TEXT("movable")).Equals(TEXT("true"),ESearchCase::IgnoreCase);
	Def.bResizable=Node->GetAttribute(TEXT("resizable")).Equals(TEXT("true"),ESearchCase::IgnoreCase);
	Def.bDontSavePosition=Node->GetAttribute(TEXT("dontSavePosition")).Equals(TEXT("true"),ESearchCase::IgnoreCase);
	Def.bDontSavePositionSpecified=!Node->GetAttribute(TEXT("dontSavePosition")).IsEmpty();
	Def.bClampedToScreen=Node->GetAttribute(TEXT("clampedToScreen")).Equals(TEXT("true"),ESearchCase::IgnoreCase);
	Def.bMotionScriptsWhileDisabled=Node->GetAttribute(TEXT("motionScriptsWhileDisabled")).Equals(TEXT("true"),ESearchCase::IgnoreCase);
	const FString Scale = Node->GetAttribute(TEXT("scale"));
	if (!Scale.IsEmpty()) Def.Scale = FCString::Atof(*Scale);
    if(Def.Type==EWowFrameType::Model || Def.Type==EWowFrameType::PlayerModel || Def.Type==EWowFrameType::DressUpModel || Def.Type==EWowFrameType::TabardModel) { Def.ModelScale=Def.Scale; Def.Scale=1; }
    if(Def.Type==EWowFrameType::Model) Def.ModelFile=Node->GetAttribute(TEXT("file"));

	FString StrataStr = Node->GetAttribute(TEXT("frameStrata"));
	if (!StrataStr.IsEmpty()) Def.Strata = FWowFrameXmlParser::ParseStrata(StrataStr);

	FString LevelStr = Node->GetAttribute(TEXT("frameLevel"));
	if (!LevelStr.IsEmpty()) Def.FrameLevel = FCString::Atoi(*LevelStr);

	FString IdStr = Node->GetAttribute(TEXT("id"));
	if (!IdStr.IsEmpty()) Def.FrameID = FCString::Atoi(*IdStr);

	// Type-specific attributes
	FString Orientation = Node->GetAttribute(TEXT("orientation"));
	if (!Orientation.IsEmpty()) Def.Orientation = Orientation;
    const FString BarDrawLayer = Node->GetAttribute(TEXT("drawLayer"));
    if (Def.Type == EWowFrameType::StatusBar && !BarDrawLayer.IsEmpty())
        Def.BarDrawLayer = FWowFrameXmlParser::ParseDrawLayer(BarDrawLayer);

	FString MinVal = Node->GetAttribute(TEXT("minValue"));
	FString MaxVal = Node->GetAttribute(TEXT("maxValue"));
	FString DefVal = Node->GetAttribute(TEXT("defaultValue"));
	if (!MinVal.IsEmpty()) Def.MinValue = FCString::Atof(*MinVal);
	if (!MaxVal.IsEmpty()) Def.MaxValue = FCString::Atof(*MaxVal);
	if (!DefVal.IsEmpty()) Def.DefaultValue = FCString::Atof(*DefVal);
    const FString Step=Node->GetAttribute(TEXT("valueStep")); if(!Step.IsEmpty()) Def.ValueStep=FCString::Atof(*Step);
    Def.SliderProperties=(!MinVal.IsEmpty()?1:0)|(!MaxVal.IsEmpty()?2:0)|(!DefVal.IsEmpty()?4:0)|(!Step.IsEmpty()?8:0);

	// Parse children
	for (const FXmlNode* Child = Node->GetFirstChildNode(); Child; Child = Child->GetNextNode())
	{
		FString Tag = Child->GetTag();

		if (Tag.Equals(TEXT("Size"), ESearchCase::IgnoreCase))
		{
			ParseSize(Child, Def.Width, Def.Height);
		}
		else if (Tag.Equals(TEXT("Anchors"), ESearchCase::IgnoreCase))
		{
			Def.Anchors = ParseAnchors(Child);
		}
		else if (Tag.Equals(TEXT("Layers"), ESearchCase::IgnoreCase))
		{
			Def.Layers = ParseLayers(Child);
		}
		else if (Tag.Equals(TEXT("Scripts"), ESearchCase::IgnoreCase))
		{
			Def.Scripts = ParseScripts(Child);
		}
		else if (Tag.Equals(TEXT("Animations"), ESearchCase::IgnoreCase))
		{
			CollectNamedObjectGlobals(Child, Def.NamedObjectGlobals);
            for(const auto* Animation:Child->GetChildrenNodes()) Def.Animations.Add(ParseAnimationNode(Animation));
		}
		else if (Tag.Equals(TEXT("Backdrop"), ESearchCase::IgnoreCase))
		{
			Def.Backdrop = ParseBackdropNode(Child);
		}
		else if (Tag.Equals(TEXT("Frames"), ESearchCase::IgnoreCase))
		{
			for (const FXmlNode* ChildFrame = Child->GetFirstChildNode(); ChildFrame; ChildFrame = ChildFrame->GetNextNode())
			{
				if (IsFrameTypeTag(ChildFrame->GetTag()))
				{
					Def.Children.Add(ParseFrameNode(ChildFrame));
				}
			}
		}
		else if (Tag.Equals(TEXT("ScrollChild"), ESearchCase::IgnoreCase))
		{
			for (const FXmlNode* ChildFrame = Child->GetFirstChildNode(); ChildFrame; ChildFrame = ChildFrame->GetNextNode())
			{
				if (IsFrameTypeTag(ChildFrame->GetTag()))
				{
					auto ScrollChild=ParseFrameNode(ChildFrame); ScrollChild.bScrollChild=true;
					Def.Children.Add(MoveTemp(ScrollChild));
				}
			}
		}
		else if(Tag==TEXT("FontString") && Def.Type==EWowFrameType::EditBox)
        {
            Def.EditFont=Child->GetAttribute(TEXT("inherits"));
        }
        else if (Tag == TEXT("FontString") && Def.Type == EWowFrameType::SimpleHTML)
        {
            Def.SimpleHtmlFont = Child->GetAttribute(TEXT("inherits"));
        }
        else if(Tag==TEXT("FontString") && (Def.Type==EWowFrameType::MessageFrame || Def.Type==EWowFrameType::ScrollingMessageFrame))
        {
            Def.MessageFont=Child->GetAttribute(TEXT("inherits"));
            Def.MessageJustifyH=Child->GetAttribute(TEXT("justifyH"));
            const FString Indented=Child->GetAttribute(TEXT("indented")),NonSpace=Child->GetAttribute(TEXT("nonspacewrap"));
            if(!Indented.IsEmpty()) Def.MessageIndented=Indented.ToBool()?1:0;
            if(!NonSpace.IsEmpty()) Def.MessageNonSpaceWrap=NonSpace.ToBool()?1:0;
        }
		else if(Tag==TEXT("NormalFont") || Tag==TEXT("HighlightFont") || Tag==TEXT("DisabledFont"))
        {
            const FString Font=Child->GetAttribute(TEXT("style"));
            if(Tag==TEXT("NormalFont")) Def.NormalFont=Font; else if(Tag==TEXT("HighlightFont")) Def.HighlightFont=Font; else Def.DisabledFont=Font;
        }
		else if (Tag.Equals(TEXT("ButtonText"), ESearchCase::IgnoreCase))
		{
			// ButtonText can have a FontString child or just text content
			const FXmlNode* FS = Child->FindChildNode(TEXT("FontString"));
			if (FS)
			{
				const FString Caption=FS->GetAttribute(TEXT("text"));
				if(!Caption.IsEmpty()) Def.ButtonText=Caption;
			}
			else
			{
				const FString Caption=Child->GetContent();
				if(!Caption.IsEmpty()) Def.ButtonText=Caption;
			}
		}
		else if (Tag.Equals(TEXT("NormalTexture"), ESearchCase::IgnoreCase))
		{
			Def.NormalTexture = Child->GetAttribute(TEXT("file"));
			Def.NormalTextureName = Child->GetAttribute(TEXT("name"));
			Def.NormalTextureParentKey = Child->GetAttribute(TEXT("parentKey"));
		}
		else if (Tag.Equals(TEXT("PushedTexture"), ESearchCase::IgnoreCase))
		{
			Def.PushedTexture = Child->GetAttribute(TEXT("file"));
			Def.PushedTextureName = Child->GetAttribute(TEXT("name"));
			Def.PushedTextureParentKey = Child->GetAttribute(TEXT("parentKey"));
		}
		else if (Tag.Equals(TEXT("HighlightTexture"), ESearchCase::IgnoreCase))
		{
			Def.HighlightTexture = Child->GetAttribute(TEXT("file"));
			Def.HighlightTextureName = Child->GetAttribute(TEXT("name"));
			Def.HighlightTextureParentKey = Child->GetAttribute(TEXT("parentKey"));
		}
		else if (Tag.Equals(TEXT("DisabledTexture"), ESearchCase::IgnoreCase))
		{
			Def.DisabledTexture = Child->GetAttribute(TEXT("file"));
			Def.DisabledTextureName = Child->GetAttribute(TEXT("name"));
			Def.DisabledTextureParentKey = Child->GetAttribute(TEXT("parentKey"));
		}
		else if (Tag.Equals(TEXT("BarTexture"), ESearchCase::IgnoreCase))
            Def.BarTexture = ParseTextureNode(Child);
		else if (Tag.Equals(TEXT("BarColor"), ESearchCase::IgnoreCase))
			Def.BarColor = ParseColor(Child);
        else if (const auto Part = ParseColorSelectPart(Def.Type, Tag); Part != EWowColorSelectPart::None)
        {
            auto Region = ParseTextureNode(Child);
            Region.ColorSelectPart = Part;
            if (Region.Name.IsEmpty()) Region.Name = TEXT("$parent") + Tag;
            InlineTextures.Add(MoveTemp(Region));
        }
		else if (Tag.Equals(TEXT("ThumbTexture"), ESearchCase::IgnoreCase))
		{
			auto Thumb=ParseTextureNode(Child); Thumb.bSliderThumb=true; if(Thumb.Name.IsEmpty()) Thumb.Name=TEXT("$parentThumbTexture"); InlineTextures.Add(Thumb);
		}
	}

	AppendInlineTexturesToLayers(Def, InlineTextures);

    for(const FXmlNode* Child:Node->GetChildrenNodes())
    {
        const FString Tag=Child->GetTag();
        if(Tag==TEXT("NormalTexture") || Tag==TEXT("PushedTexture") || Tag==TEXT("DisabledTexture") || Tag==TEXT("HighlightTexture") || Tag==TEXT("CheckedTexture") || Tag==TEXT("DisabledCheckedTexture"))
            Def.ButtonTextureRegions.Add(Tag.LeftChop(7),ParseTextureNode(Child));
    }

	return Def;
}

// ─── Public API ────────────────────────────────────────────────────────────────

TArray<FWowXmlDirective> FWowFrameXmlParser::ParseXml(const TArray<uint8>& Data, const FString& FileName)
{
	TArray<FWowXmlDirective> Directives;

	// Convert bytes to string
	FString XmlContent;
	if (Data.Num() >= 3 && Data[0] == 0xEF && Data[1] == 0xBB && Data[2] == 0xBF)
	{
		// UTF-8 BOM - skip it
		FUTF8ToTCHAR Conv((const ANSICHAR*)Data.GetData() + 3, Data.Num() - 3);
		XmlContent = FString(Conv.Length(), Conv.Get());
	}
	else
	{
		FUTF8ToTCHAR Conv((const ANSICHAR*)Data.GetData(), Data.Num());
		XmlContent = FString(Conv.Length(), Conv.Get());
	}

#if HAS_PUGIXML
	// Use pugixml for robust WoW XML parsing (handles namespaces, entities, comments, CDATA)
	pugi::xml_document Doc;
	constexpr unsigned int ParseFlags =
		pugi::parse_default |
		pugi::parse_comments |
		pugi::parse_declaration |
		pugi::parse_doctype |
		pugi::parse_pi;

	pugi::xml_parse_result ParseResult = Doc.load_buffer(Data.GetData(), Data.Num(), ParseFlags);

	if (!ParseResult)
	{
		FTCHARToUTF8 SanitizedUtf8(*XmlContent);
		ParseResult = Doc.load_buffer(
			SanitizedUtf8.Get(),
			SanitizedUtf8.Length(),
			ParseFlags,
			pugi::encoding_utf8);

		if (!ParseResult)
		{
			UE_LOG(LogWowXml, Warning, TEXT("Failed to parse XML with pugixml: %s - %hs (offset %d)"),
				*FileName, ParseResult.description(), static_cast<int32>(ParseResult.offset));
			return ParseXmlWithFXmlFallback(XmlContent, FileName);
		}
	}

	// Find the <Ui> root (may be nested under xml declaration)
	pugi::xml_node Root = Doc.child("Ui");
	if (!Root)
	{
		// Try first child element
		for (pugi::xml_node N = Doc.first_child(); N; N = N.next_sibling())
		{
			if (N.type() == pugi::node_element)
			{
				Root = N;
				break;
			}
		}
	}

	if (!Root)
	{
		UE_LOG(LogWowXml, Warning, TEXT("No root element in XML: %s"), *FileName);
		return Directives;
	}

	// Process children of root
	for (pugi::xml_node Child = Root.first_child(); Child; Child = Child.next_sibling())
	{
		if (Child.type() != pugi::node_element) continue;

		FString TagName = UTF8_TO_TCHAR(Child.name());

		if (TagName == TEXT("Script"))
		{
			FString File = UTF8_TO_TCHAR(Child.attribute("file").as_string());
			const FString Code = ReadLuaBody(Child);
			if (!File.IsEmpty() || !Code.IsEmpty())
			{
				FWowXmlDirective Dir;
				Dir.Type = FWowXmlDirective::EType::Script;
				Dir.FilePath = File;
				Dir.ScriptCode = Code;
				Directives.Add(Dir);
			}
		}
		else if (TagName == TEXT("Include"))
		{
			FString File = UTF8_TO_TCHAR(Child.attribute("file").as_string());
			if (!File.IsEmpty())
			{
				FWowXmlDirective Dir;
				Dir.Type = FWowXmlDirective::EType::Include;
				Dir.FilePath = File;
				Directives.Add(Dir);
			}
		}
        else if(TagName==TEXT("Texture") || (TagName==TEXT("FontString") && Child.attribute("virtual").as_bool()))
        {
            pugi::xml_document D; auto Frame=D.append_child("Frame"); Frame.append_child("Layers").append_child("Layer").append_copy(Child);
            const auto Parsed=ParseFrameNode_Pugi(Frame);
            if(Parsed.Layers.Num() && Parsed.Layers[0].Textures.Num())
            {
                FWowXmlDirective Dir; Dir.Type=FWowXmlDirective::EType::Texture; Dir.TextureDef=Parsed.Layers[0].Textures[0]; Dir.TextureParent=UTF8_TO_TCHAR(Child.attribute("parent").as_string()); Directives.Add(MoveTemp(Dir));
            }
			else if (!Parsed.Layers.IsEmpty() && !Parsed.Layers[0].FontStrings.IsEmpty())
			{
				FWowXmlDirective Dir;
				Dir.Type = FWowXmlDirective::EType::FontStringTemplate;
				Dir.FontStringDef = Parsed.Layers[0].FontStrings[0];
				Directives.Add(MoveTemp(Dir));
			}
        }
		else if (TagName == TEXT("Font"))
		{
			FWowXmlDirective Dir;
			Dir.Type = FWowXmlDirective::EType::Font;
			Dir.FontName = UTF8_TO_TCHAR(Child.attribute("name").as_string());
			Dir.FontInherits = UTF8_TO_TCHAR(Child.attribute("inherits").as_string());
			Dir.FontFile = UTF8_TO_TCHAR(Child.attribute("font").as_string());
			Dir.FontFlags = FontFlagsFromXml(UTF8_TO_TCHAR(Child.attribute("flags").as_string()),
                UTF8_TO_TCHAR(Child.attribute("outline").as_string()), Child.attribute("monochrome").as_bool());
            if (const auto Shadow=Child.child("Shadow"))
            {
                if (const auto Size=Shadow.child("Offset").child("AbsDimension"))
                    Dir.FontShadowOffset=FVector2D(Size.attribute("x").as_float(),Size.attribute("y").as_float());
                if (const auto Color=Shadow.child("Color"))
                    Dir.FontShadowColor=FLinearColor(Color.attribute("r").as_float(),Color.attribute("g").as_float(),Color.attribute("b").as_float(),Color.attribute("a").as_float(1));
            }
            Dir.FontJustifyH=UTF8_TO_TCHAR(Child.attribute("justifyH").as_string()); Dir.FontJustifyV=UTF8_TO_TCHAR(Child.attribute("justifyV").as_string());
			Dir.FontHeight = Child.attribute("height").as_float(0.0f);
			if(const auto Color=Child.child("Color")) Dir.FontColor=FLinearColor(Color.attribute("r").as_float(1),Color.attribute("g").as_float(1),Color.attribute("b").as_float(1),Color.attribute("a").as_float(1));

			pugi::xml_node FontHeightNode = Child.child("FontHeight");
			if (FontHeightNode)
			{
				pugi::xml_node AbsValue = FontHeightNode.child("AbsValue");
				if (AbsValue)
				{
					Dir.FontHeight = AbsValue.attribute("val").as_float(Dir.FontHeight);
				}
			}

			Directives.Add(Dir);
		}
		else
		{
			// Frame definition — parse it
			FWowFrameDef Def = ParseFrameNode_Pugi(Child);
			if (!Def.Name.IsEmpty() || Def.Type != EWowFrameType::Frame)
			{
				FWowXmlDirective Dir;
				Dir.Type = FWowXmlDirective::EType::Frame;
				Dir.FrameDef = MoveTemp(Def);
				Directives.Add(Dir);
			}
		}
	}

	UE_LOG(LogWowXml, Log, TEXT("Parsed XML: %s (%d directives)"), *FileName, Directives.Num());

#else
	Directives = ParseXmlWithFXmlFallback(XmlContent, FileName);
#endif // !HAS_PUGIXML fallback end

	return Directives;
}

TArray<FWowXmlDirective> FWowFrameXmlParser::LoadFrameXml(FMpqManager* Mpq)
{
	TArray<FWowXmlDirective> AllDirectives;

	if (!Mpq)
	{
		UE_LOG(LogWowXml, Error, TEXT("LoadFrameXml: No MPQ manager"));
		return AllDirectives;
	}

	TArray<uint8> TocData;
	const FString FrameXmlTocPath = TEXT("Interface\\FrameXML\\FrameXML.toc");
	if (!TryReadWowFile(Mpq, FrameXmlTocPath, TocData))
	{
		UE_LOG(LogWowXml, Error, TEXT("Failed to read %s"), *FrameXmlTocPath);
		return AllDirectives;
	}

	FString TocContent;
	if (TocData.Num() >= 3 && TocData[0] == 0xEF && TocData[1] == 0xBB && TocData[2] == 0xBF)
	{
		FUTF8ToTCHAR Conv((const ANSICHAR*)TocData.GetData() + 3, TocData.Num() - 3);
		TocContent = FString(Conv.Length(), Conv.Get());
	}
	else
	{
		FUTF8ToTCHAR Conv((const ANSICHAR*)TocData.GetData(), TocData.Num());
		TocContent = FString(Conv.Length(), Conv.Get());
	}

	TArray<FString> Lines;
	TocContent.ParseIntoArrayLines(Lines);
	TSet<FString> VisitedXmlFiles;
	const FString FrameXmlBaseDirectory = TEXT("Interface\\FrameXML\\");

	for (const FString& Line : Lines)
	{
		FString Trimmed = Line.TrimStartAndEnd();

		if (Trimmed.IsEmpty() || Trimmed.StartsWith(TEXT("##")) || Trimmed.StartsWith(TEXT("#")))
		{
			continue;
		}

		Trimmed.ReplaceInline(TEXT("/"), TEXT("\\"));

		if (Trimmed.EndsWith(TEXT(".xml"), ESearchCase::IgnoreCase))
		{
			AppendResolvedXmlDirectives(Mpq, ResolveWowPath(FrameXmlBaseDirectory, Trimmed), VisitedXmlFiles, AllDirectives);
		}
		else if (Trimmed.EndsWith(TEXT(".lua"), ESearchCase::IgnoreCase))
		{
			FWowXmlDirective Dir;
			Dir.Type = FWowXmlDirective::EType::Script;
			Dir.FilePath = ResolveWowPath(FrameXmlBaseDirectory, Trimmed);
			AllDirectives.Add(MoveTemp(Dir));
		}
	}

	UE_LOG(LogWowXml, Log, TEXT("LoadFrameXml: %d total directives from FrameXML.toc"), AllDirectives.Num());
	return AllDirectives;
}
