#include "Formats/WmoParser.h"
#include "Formats/ChunkId.h"

DEFINE_LOG_CATEGORY_STATIC(LogWmo, Log, All);

// Root chunks — REVERSED order, as stored on disk (little-endian uint32 read)
static constexpr uint32 WMO_MVER = MakeFourCC('R','E','V','M');
static constexpr uint32 WMO_MOHD = MakeFourCC('D','H','O','M');
static constexpr uint32 WMO_MOTX = MakeFourCC('X','T','O','M');
static constexpr uint32 WMO_MOMT = MakeFourCC('T','M','O','M');
static constexpr uint32 WMO_MOGN = MakeFourCC('N','G','O','M');
static constexpr uint32 WMO_MFOG = MakeFourCC('G','O','F','M');
static constexpr uint32 WMO_MOGI = MakeFourCC('I','G','O','M');
static constexpr uint32 WMO_MODS = MakeFourCC('S','D','O','M');
static constexpr uint32 WMO_MODN = MakeFourCC('N','D','O','M');
static constexpr uint32 WMO_MODD = MakeFourCC('D','D','O','M');

// Group chunks — REVERSED order, as stored on disk (little-endian uint32 read)
static constexpr uint32 WMO_MOGP = MakeFourCC('P','G','O','M');
static constexpr uint32 WMO_MOPY = MakeFourCC('Y','P','O','M');
static constexpr uint32 WMO_MOVI = MakeFourCC('I','V','O','M');
static constexpr uint32 WMO_MOBR = MakeFourCC('R','B','O','M');
static constexpr uint32 WMO_MOVT = MakeFourCC('T','V','O','M');
static constexpr uint32 WMO_MONR = MakeFourCC('R','N','O','M');
static constexpr uint32 WMO_MOTV = MakeFourCC('V','T','O','M');
static constexpr uint32 WMO_MOBA = MakeFourCC('A','B','O','M');
static constexpr uint32 WMO_MOCV = MakeFourCC('V','C','O','M');
static constexpr uint32 WMO_MLIQ = MakeFourCC('Q','I','L','M');

namespace
{
// Safe read helpers
    template<typename T>
    FORCEINLINE T ReadVal(const uint8* Base, uint32& Offset, uint32 DataSize)
    {
        if (Offset + sizeof(T) > DataSize)
        {
            Offset = DataSize; // prevent further reads
            return T{};
        }
        T Value;
        FMemory::Memcpy(&Value, Base + Offset, sizeof(T));
        Offset += sizeof(T);
        return Value;
    }

    FORCEINLINE float ReadFloat(const uint8* Base, uint32& Offset, uint32 DataSize)
    {
        return ReadVal<float>(Base, Offset, DataSize);
    }

    FORCEINLINE uint32 ReadU32(const uint8* Base, uint32& Offset, uint32 DataSize)
    {
        return ReadVal<uint32>(Base, Offset, DataSize);
    }

    FORCEINLINE uint16 ReadU16(const uint8* Base, uint32& Offset, uint32 DataSize)
    {
        return ReadVal<uint16>(Base, Offset, DataSize);
    }

    FORCEINLINE uint8 ReadU8(const uint8* Base, uint32& Offset, uint32 DataSize)
    {
        return ReadVal<uint8>(Base, Offset, DataSize);
    }

    FORCEINLINE int32 ReadI32(const uint8* Base, uint32& Offset, uint32 DataSize)
    {
        return ReadVal<int32>(Base, Offset, DataSize);
    }

    FORCEINLINE int16 ReadI16(const uint8* Base, uint32& Offset, uint32 DataSize)
    {
        return ReadVal<int16>(Base, Offset, DataSize);
    }

    FWmoLiquidData ReadLiquid(const uint8* Base, uint32 Start, uint32 End)
    {
        constexpr uint32 HeaderSize = 30;
        if (End - Start < HeaderSize) return {};

        FWmoLiquidData Liquid;
        uint32 Off = Start;
        Liquid.XVerts = ReadU32(Base, Off, End);
        Liquid.YVerts = ReadU32(Base, Off, End);
        Liquid.XTiles = ReadU32(Base, Off, End);
        Liquid.YTiles = ReadU32(Base, Off, End);
        Liquid.Position.X = ReadFloat(Base, Off, End);
        Liquid.Position.Y = ReadFloat(Base, Off, End);
        Liquid.Position.Z = ReadFloat(Base, Off, End);
        Liquid.MaterialId = ReadU16(Base, Off, End);

        const uint64 VertexCount = uint64(Liquid.XVerts) * Liquid.YVerts;
        const uint64 TileCount = uint64(Liquid.XTiles) * Liquid.YTiles;
        const uint32 Bytes = End - Off;
        if (!Liquid.XTiles || !Liquid.YTiles || Liquid.XVerts <= Liquid.XTiles ||
            Liquid.YVerts <= Liquid.YTiles || Liquid.Position.ContainsNaN() ||
            VertexCount > Bytes / 8 || TileCount > Bytes - VertexCount * 8)
            return {};

        Liquid.Vertices.SetNumUninitialized(int32(VertexCount));
        for (auto& V : Liquid.Vertices)
        {
            V.Flow1 = ReadU8(Base, Off, End);
            V.Flow2 = ReadU8(Base, Off, End);
            V.FlowPct = ReadU8(Base, Off, End);
            V.Filler = ReadU8(Base, Off, End);
            V.Height = ReadFloat(Base, Off, End);
            if (!FMath::IsFinite(V.Height)) return {};
        }
        Liquid.TileFlags.Append(Base + Off, int32(TileCount));
        return Liquid;
    }

    // Read a null-terminated string from a string table at a given offset
    FString ReadStringFromTable(const uint8* TableBase, uint32 TableSize, uint32 StringOffset)
    {
        if (StringOffset >= TableSize)
        {
            return FString();
        }
        // Find the null terminator
        uint32 End = StringOffset;
        while (End < TableSize && TableBase[End] != 0)
        {
            End++;
        }
        if (End == StringOffset)
        {
            return FString();
        }
        // Convert to FString (ASCII)
        return FString(End - StringOffset, reinterpret_cast<const char*>(TableBase + StringOffset));
    }

    // Collect all null-terminated strings from a string table as (offset, string) pairs
    void CollectAllStrings(const uint8* TableBase, uint32 TableSize, TArray<TPair<uint32, FString>>& OutStrings)
    {
        uint32 Pos = 0;
        while (Pos < TableSize)
        {
            // Skip null padding bytes
            if (TableBase[Pos] == 0)
            {
                Pos++;
                continue;
            }
            uint32 Start = Pos;
            while (Pos < TableSize && TableBase[Pos] != 0)
            {
                Pos++;
            }
            FString Str(Pos - Start, reinterpret_cast<const char*>(TableBase + Start));
            OutStrings.Add(TPair<uint32, FString>(Start, MoveTemp(Str)));
            if (Pos < TableSize) Pos++; // skip the null terminator
        }
    }
}

// ============================================================================
// ParseRoot
// ============================================================================
FWmoRootData FWmoParser::ParseRoot(const TArray<uint8>& Data)
{
    FWmoRootData Result;
    const uint8* Base = Data.GetData();
    const uint32 DataSize = static_cast<uint32>(Data.Num());

    if (DataSize < 8)
    {
        UE_LOG(LogWmo, Warning, TEXT("WMO root data too small (%d bytes)"), DataSize);
        return Result;
    }

    // Texture name string table (populated from MOTX chunk)
    const uint8* TexNameTable = nullptr;
    uint32 TexNameTableSize = 0;

    // Doodad name string table (populated from MODN chunk)
    const uint8* DoodNameTable = nullptr;
    uint32 DoodNameTableSize = 0;

    // Iterate chunks
    uint32 Offset = 0;
    while (Offset + 8 <= DataSize)
    {
        const uint32 ChunkMagic = ReadU32(Base, Offset, DataSize);
        const uint32 ChunkSize = ReadU32(Base, Offset, DataSize);
        const uint32 ChunkStart = Offset;

        if (ChunkStart + ChunkSize > DataSize)
        {
            UE_LOG(LogWmo, Warning, TEXT("WMO root chunk 0x%08X at offset %u overflows (size=%u, remaining=%u)"),
                ChunkMagic, ChunkStart - 8, ChunkSize, DataSize - ChunkStart);
            break;
        }

        if (ChunkMagic == WMO_MOHD)
        {
            // Header: 64 bytes
            if (ChunkSize < 64)
            {
                UE_LOG(LogWmo, Warning, TEXT("MOHD chunk too small: %u"), ChunkSize);
                Offset = ChunkStart + ChunkSize;
                continue;
            }
            uint32 Off = ChunkStart;
            const uint32 nMaterials  = ReadU32(Base, Off, DataSize);
            const uint32 nGroups     = ReadU32(Base, Off, DataSize);
            /*nPortals*/               ReadU32(Base, Off, DataSize);
            /*nLights*/                ReadU32(Base, Off, DataSize);
            /*nModels*/                ReadU32(Base, Off, DataSize);
            /*nDoodads*/               ReadU32(Base, Off, DataSize);
            /*nSets*/                  ReadU32(Base, Off, DataSize);
            const uint32 AmbientBGRA = ReadU32(Base, Off, DataSize);
            Result.AmbientColor = FColor((AmbientBGRA>>16)&255,(AmbientBGRA>>8)&255,AmbientBGRA&255,AmbientBGRA>>24);
            Result.RootId            = ReadU32(Base, Off, DataSize);

            // Bounding box: min (3 floats), max (3 floats)
            const float MinX = ReadFloat(Base, Off, DataSize);
            const float MinY = ReadFloat(Base, Off, DataSize);
            const float MinZ = ReadFloat(Base, Off, DataSize);
            const float MaxX = ReadFloat(Base, Off, DataSize);
            const float MaxY = ReadFloat(Base, Off, DataSize);
            const float MaxZ = ReadFloat(Base, Off, DataSize);

            // WoW coord system: X right, Y up(?), Z forward  ->  UE: swap Y/Z, negate as needed
            // For WMO we store raw WoW coords; the rendering layer handles conversion.
            Result.BoundingBox = FBox(FVector(MinX, MinY, MinZ), FVector(MaxX, MaxY, MaxZ));

            const uint16 Flags  = ReadU16(Base, Off, DataSize);
            /*numLods*/           ReadU16(Base, Off, DataSize);

            Result.NumGroups = nGroups;
            Result.Flags = Flags;

            (void)nMaterials; // materials count comes from MOMT chunk size
        }
        else if (ChunkMagic == WMO_MFOG)
        {
            constexpr uint32 RecordSize = 48;
            const uint32 End = ChunkStart + ChunkSize;
            for (uint32 Off = ChunkStart; End - Off >= RecordSize; )
            {
                auto& Fog = Result.Fogs.AddDefaulted_GetRef();
                Fog.Flags = ReadU32(Base, Off, End);
                Off += 32; // Position, radii, and the air band
                Fog.Underwater.End = ReadFloat(Base, Off, End);
                Fog.Underwater.StartMultiplier = ReadFloat(Base, Off, End);
                const uint32 BGRA = ReadU32(Base, Off, End);
                Fog.Underwater.Color = FColor((BGRA >> 16) & 255, (BGRA >> 8) & 255, BGRA & 255, BGRA >> 24);
            }
        }
        else if (ChunkMagic == WMO_MOGI)
        {
            if(ChunkSize%32==0 && ChunkSize/32<=4096) for(uint32 I=0;I<ChunkSize/32;++I)
            {
                uint32 Off=ChunkStart+I*32; Result.GroupFlags.Add(ReadU32(Base,Off,DataSize));
                const float X=ReadFloat(Base,Off,DataSize),Y=ReadFloat(Base,Off,DataSize),Z=ReadFloat(Base,Off,DataSize);
                const float MX=ReadFloat(Base,Off,DataSize),MY=ReadFloat(Base,Off,DataSize),MZ=ReadFloat(Base,Off,DataSize);
                Result.GroupBounds.Add(FBox(FVector(X,Y,Z),FVector(MX,MY,MZ)));
            }
        }
        else if (ChunkMagic == WMO_MOTX)
        {
            // Texture name string table - just store pointer, will be used by MOMT
            TexNameTable = Base + ChunkStart;
            TexNameTableSize = ChunkSize;
        }
        else if (ChunkMagic == WMO_MOMT)
        {
            // Materials: 64 bytes each
            const uint32 NumMaterials = ChunkSize / 64;
            Result.Materials.Reserve(NumMaterials);

            uint32 Off = ChunkStart;
            for (uint32 i = 0; i < NumMaterials; i++)
            {
                FWmoMaterial Mat;
                Mat.Flags     = ReadU32(Base, Off, DataSize);
                Mat.Shader    = ReadU32(Base, Off, DataSize);
                Mat.BlendMode = ReadU32(Base, Off, DataSize);

                const uint32 Tex1Ofs = ReadU32(Base, Off, DataSize);

                // Emissive color (BGRA in file)
                const uint8 EmB = ReadU8(Base, Off, DataSize);
                const uint8 EmG = ReadU8(Base, Off, DataSize);
                const uint8 EmR = ReadU8(Base, Off, DataSize);
                const uint8 EmA = ReadU8(Base, Off, DataSize);
                Mat.EmissiveColor = FColor(EmR, EmG, EmB, EmA);

                // sidn_emissive_color / flags2 (4 bytes, skip)
                Off += 4;

                const uint32 Tex2Ofs = ReadU32(Base, Off, DataSize);

                // Diffuse color (ARGB layout per CArgb: R,G,B,A)
                const uint8 DiffR = ReadU8(Base, Off, DataSize);
                const uint8 DiffG = ReadU8(Base, Off, DataSize);
                const uint8 DiffB = ReadU8(Base, Off, DataSize);
                const uint8 DiffA = ReadU8(Base, Off, DataSize);
                Mat.DiffuseColor = FColor(DiffR, DiffG, DiffB, DiffA);

                /*groundType*/  ReadU32(Base, Off, DataSize);
                const uint32 Tex3Ofs = ReadU32(Base, Off, DataSize);
                /*color2*/      ReadU32(Base, Off, DataSize);
                /*flags3*/      ReadU32(Base, Off, DataSize);
                // runtime data: 4 uint32s
                Off += 16;

                // Resolve texture paths from string table
                if (TexNameTable)
                {
                    Mat.TexturePath1 = ReadStringFromTable(TexNameTable, TexNameTableSize, Tex1Ofs);
                    Mat.TexturePath2 = ReadStringFromTable(TexNameTable, TexNameTableSize, Tex2Ofs);
                }

                (void)Tex3Ofs;

                Result.Materials.Add(MoveTemp(Mat));
            }
        }
        else if (ChunkMagic == MakeFourCC('V','P','O','M'))
        {
            uint32 Off=ChunkStart;
            for(uint32 I=0;I<ChunkSize/12;++I) {const float X=ReadFloat(Base,Off,DataSize),Y=ReadFloat(Base,Off,DataSize),Z=ReadFloat(Base,Off,DataSize); Result.PortalVertices.Add(FVector(X,Y,Z));}
        }
        else if (ChunkMagic == MakeFourCC('T','P','O','M'))
        {
            uint32 Off=ChunkStart;
            for(uint32 I=0;I<ChunkSize/20;++I)
            {
                FWmoRootData::FPortal P; P.Start=ReadU16(Base,Off,DataSize); P.Count=ReadU16(Base,Off,DataSize);
                const float X=ReadFloat(Base,Off,DataSize),Y=ReadFloat(Base,Off,DataSize),Z=ReadFloat(Base,Off,DataSize);
                P.Normal=FVector(X,Y,Z); P.Distance=ReadFloat(Base,Off,DataSize); Result.Portals.Add(P);
            }
        }
        else if (ChunkMagic == MakeFourCC('R','P','O','M'))
        {
            uint32 Off=ChunkStart;
            for(uint32 I=0;I<ChunkSize/8;++I) {FWmoRootData::FPortalRef P; P.Portal=ReadU16(Base,Off,DataSize); P.Group=ReadU16(Base,Off,DataSize); P.Side=int16(ReadU16(Base,Off,DataSize)); Off+=2; Result.PortalRefs.Add(P);}
        }
        else if (ChunkMagic == WMO_MODS)
        {
            for(uint32 I=0;I<ChunkSize/32;++I)
            {
                uint32 Off=ChunkStart+I*32+20; FWmoRootData::FDoodadSet Set;
                Set.First=ReadU32(Base,Off,DataSize); Set.Count=ReadU32(Base,Off,DataSize); Result.DoodadSets.Add(Set);
            }
        }
        else if (ChunkMagic == WMO_MODD)
        {
            for(uint32 I=0;I<ChunkSize/40;++I)
            {
                uint32 Off=ChunkStart+I*40; FWmoRootData::FDoodad D;
                const uint32 Name=ReadU32(Base,Off,DataSize); D.NameOffset=Name&0xFFFFFF; D.Flags=Name>>24;
                const float X=ReadFloat(Base,Off,DataSize),Y=ReadFloat(Base,Off,DataSize),Z=ReadFloat(Base,Off,DataSize); D.Position=FVector(X,Y,Z);
                const float QX=ReadFloat(Base,Off,DataSize),QY=ReadFloat(Base,Off,DataSize),QZ=ReadFloat(Base,Off,DataSize),QW=ReadFloat(Base,Off,DataSize);
                D.Rotation=FQuat(QX,QY,QZ,QW); D.Scale=ReadFloat(Base,Off,DataSize);
                const uint32 Color=ReadU32(Base,Off,DataSize); D.Color=FColor(Color>>16&255,Color>>8&255,Color&255,Color>>24);
                Result.Doodads.Add(MoveTemp(D));
            }
        }
        else if (ChunkMagic == WMO_MODN)
        {
            // Doodad name string table
            DoodNameTable = Base + ChunkStart;
            DoodNameTableSize = ChunkSize;

            // Collect all doodad paths
            TArray<TPair<uint32, FString>> AllStrings;
            CollectAllStrings(DoodNameTable, DoodNameTableSize, AllStrings);
            Result.DoodadPaths.Reserve(AllStrings.Num());
            for (auto& Pair : AllStrings)
            {
                Result.DoodadPaths.Add(MoveTemp(Pair.Value));
            }
        }

        // Advance to next chunk
        Offset = ChunkStart + ChunkSize;
    }

    for(auto& D:Result.Doodads)
    {
        D.Path=ReadStringFromTable(DoodNameTable,DoodNameTableSize,D.NameOffset);
        if(D.Path.EndsWith(TEXT(".mdx"),ESearchCase::IgnoreCase) || D.Path.EndsWith(TEXT(".mdl"),ESearchCase::IgnoreCase)) D.Path=D.Path.LeftChop(4)+TEXT(".m2");
        if(!D.Rotation.ContainsNaN() && D.Rotation.SizeSquared()>SMALL_NUMBER) D.Rotation.Normalize(); else D.Path.Reset();
        if(D.Position.ContainsNaN() || !FMath::IsFinite(D.Scale) || D.Scale<=0) D.Path.Reset();
    }
    Result.bIsValid = true;
    UE_LOG(LogWmo, Log, TEXT("WMO root parsed: %d materials, %d groups, %d doodad paths"),
        Result.Materials.Num(), Result.NumGroups, Result.DoodadPaths.Num());
    return Result;
}

// ============================================================================
// ParseGroup
// ============================================================================
uint32 FWmoGroupData::ResolveLiquidType(uint32 RootFlags) const
{
    // Wrath's older header uses a zero-based code and reserves 15 for the tile fallback.
    uint32 Type = GroupLiquid;
    if (!(RootFlags & 0x4)) Type = GroupLiquid == 15 ? 0 : GroupLiquid + 1;
    if (Type == 0)
    {
        for (const uint8 CellFlags : Liquid.TileFlags)
        {
            if (!FWmoLiquidData::IsWet(CellFlags)) continue;
            Type = (CellFlags & 0x0F) + 1;
            break;
        }
    }
    if (Type == 0 || Type >= 21) return Type;
    switch ((Type - 1) & 3)
    {
        case 0: return (Flags & 0x80000) ? 14 : 13;
        case 1: return 14;
        case 2: return 19;
        default: return 20;
    }
}

TOptional<double> FWmoLiquidData::SampleHeight(double ModelX, double ModelY) const
{
    const double X = (ModelX - Position.X) / TileSize;
    const double Y = (ModelY - Position.Y) / TileSize;
    if (!(X >= 0.0 && X < XTiles && Y >= 0.0 && Y < YTiles)) return {};
    const int32 Col = FMath::FloorToInt(X), Row = FMath::FloorToInt(Y);
    const int32 Tile = Row * XTiles + Col;
    if (!TileFlags.IsValidIndex(Tile) || !IsWet(TileFlags[Tile])) return {};

    const int32 Top = Row * XVerts + Col, Bottom = Top + XVerts;
    const double U = X - Col, V = Y - Row;
    return FMath::Lerp(
        FMath::Lerp(double(Vertices[Top].Height), double(Vertices[Top + 1].Height), U),
        FMath::Lerp(double(Vertices[Bottom].Height), double(Vertices[Bottom + 1].Height), U), V);
}

FWmoGroupData FWmoParser::ParseGroup(const TArray<uint8>& Data)
{
    FWmoGroupData Result;
    const uint8* Base = Data.GetData();
    const uint32 DataSize = static_cast<uint32>(Data.Num());

    if (DataSize < 8)
    {
        UE_LOG(LogWmo, Warning, TEXT("WMO group data too small (%d bytes)"), DataSize);
        return Result;
    }

    // The group file starts with an MVER chunk, then the MOGP chunk which wraps all sub-chunks.
    // MOGP's chunk size covers the group header + all sub-chunks inside it.
    // We need to find MOGP first, parse its header, then iterate sub-chunks inside it.

    uint32 Offset = 0;
    uint32 MogpDataStart = 0;
    uint32 MogpDataEnd = 0;

    // Find the MOGP chunk
    while (Offset + 8 <= DataSize)
    {
        const uint32 ChunkMagic = ReadU32(Base, Offset, DataSize);
        const uint32 ChunkSize = ReadU32(Base, Offset, DataSize);
        const uint32 ChunkStart = Offset;

        if (ChunkStart + ChunkSize > DataSize)
        {
            break;
        }

        if (ChunkMagic == WMO_MOGP)
        {
            // Parse the MOGP header (68 bytes)
            if (ChunkSize < 68)
            {
                UE_LOG(LogWmo, Warning, TEXT("MOGP chunk too small: %u"), ChunkSize);
                return Result;
            }

            uint32 Off = ChunkStart;
            /*groupName*/         ReadU32(Base, Off, DataSize);
            /*descriptiveGroup*/  ReadU32(Base, Off, DataSize);
            Result.Flags        = ReadU32(Base, Off, DataSize);

            const float MinX = ReadFloat(Base, Off, DataSize);
            const float MinY = ReadFloat(Base, Off, DataSize);
            const float MinZ = ReadFloat(Base, Off, DataSize);
            const float MaxX = ReadFloat(Base, Off, DataSize);
            const float MaxY = ReadFloat(Base, Off, DataSize);
            const float MaxZ = ReadFloat(Base, Off, DataSize);
            Result.BoundingBox = FBox(FVector(MinX, MinY, MinZ), FVector(MaxX, MaxY, MaxZ));

            Result.PortalStart  = ReadU16(Base, Off, DataSize);
            Result.PortalCount  = ReadU16(Base, Off, DataSize);
            Result.TransitionBatchCount = ReadU16(Base, Off, DataSize);
            Result.InteriorBatchCount = ReadU16(Base, Off, DataSize);
            Result.ExteriorBatchCount = ReadU16(Base, Off, DataSize);
            /*padding*/           ReadU16(Base, Off, DataSize);
            // fogs[4]
            Off += 4;
            Result.GroupLiquid = ReadU32(Base, Off, DataSize);
            Result.GroupId      = ReadU32(Base, Off, DataSize);
            /*unk1*/              ReadU32(Base, Off, DataSize);
            /*unk2*/              ReadU32(Base, Off, DataSize);

            // Sub-chunks start right after the 68-byte MOGP header
            MogpDataStart = Off;
            MogpDataEnd = ChunkStart + ChunkSize;
            break;
        }

        Offset = ChunkStart + ChunkSize;
    }

    if (MogpDataStart == 0 || MogpDataEnd == 0)
    {
        UE_LOG(LogWmo, Warning, TEXT("WMO group: MOGP chunk not found"));
        return Result;
    }

    constexpr uint32 HasPrimaryColors = 0x4;
    constexpr uint32 HasSecondaryColors = 0x01000000;
    constexpr uint32 HasSecondaryTexCoords = 0x02000000;
    const bool bHasSecondaryColors = (Result.Flags & HasSecondaryColors) != 0;
    int32 ColorChannel = bHasSecondaryColors && !(Result.Flags & HasPrimaryColors) ? 1 : 0;
    int32 TexCoordChannel = 0;

    // Now iterate sub-chunks inside MOGP
    Offset = MogpDataStart;
    while (Offset + 8 <= MogpDataEnd)
    {
        const uint32 ChunkMagic = ReadU32(Base, Offset, DataSize);
        const uint32 ChunkSize = ReadU32(Base, Offset, DataSize);
        const uint32 ChunkStart = Offset;

        if (ChunkSize > MogpDataEnd - ChunkStart)
        {
            UE_LOG(LogWmo, Warning, TEXT("WMO group sub-chunk 0x%08X at %u overflows MOGP (size=%u)"),
                ChunkMagic, ChunkStart - 8, ChunkSize);
            break;
        }

        if(ChunkMagic == MakeFourCC('R','D','O','M'))
        {
            uint32 Off=ChunkStart; for(uint32 I=0;I<ChunkSize/2;++I) Result.DoodadRefs.Add(ReadU16(Base,Off,DataSize));
        }
        else if (ChunkMagic == WMO_MOPY)
        {
            Result.TriangleMaterials.SetNum(ChunkSize / 2);
            for (uint32 I = 0; I < ChunkSize / 2; ++I)
            {
                Result.TriangleMaterials[I].Flags = Base[ChunkStart + I * 2];
                Result.TriangleMaterials[I].Material = Base[ChunkStart + I * 2 + 1];
            }
        }
        else if (ChunkMagic == WMO_MOBR)
        {
            Result.BspFaceRefs.SetNumUninitialized(ChunkSize / sizeof(uint16));
            uint32 Cursor = ChunkStart;
            for (uint16& Face : Result.BspFaceRefs)
                Face = ReadU16(Base, Cursor, DataSize);
        }
        else if (ChunkMagic == WMO_MOVI)
        {
            // Triangle indices: uint16 each
            const uint32 NumIndices = ChunkSize / 2;
            Result.Indices.SetNumUninitialized(NumIndices);
            uint32 Off = ChunkStart;
            for (uint32 i = 0; i < NumIndices; i++)
            {
                Result.Indices[i] = ReadU16(Base, Off, DataSize);
            }
        }
        else if (ChunkMagic == WMO_MOVT)
        {
            // Vertices: 3 floats (12 bytes) each
            const uint32 NumVerts = ChunkSize / 12;
            Result.Vertices.SetNumUninitialized(NumVerts);
            uint32 Off = ChunkStart;
            for (uint32 i = 0; i < NumVerts; i++)
            {
                const float X = ReadFloat(Base, Off, DataSize);
                const float Y = ReadFloat(Base, Off, DataSize);
                const float Z = ReadFloat(Base, Off, DataSize);
                Result.Vertices[i] = FVector(X, Y, Z);
            }
        }
        else if (ChunkMagic == WMO_MONR)
        {
            // Normals: 3 floats (12 bytes) each
            const uint32 NumNormals = ChunkSize / 12;
            Result.Normals.SetNumUninitialized(NumNormals);
            uint32 Off = ChunkStart;
            for (uint32 i = 0; i < NumNormals; i++)
            {
                const float X = ReadFloat(Base, Off, DataSize);
                const float Y = ReadFloat(Base, Off, DataSize);
                const float Z = ReadFloat(Base, Off, DataSize);
                Result.Normals[i] = FVector(X, Y, Z);
            }
        }
        else if (ChunkMagic == WMO_MOTV)
        {
            if (TexCoordChannel == 0 || (TexCoordChannel == 1 && (Result.Flags & HasSecondaryTexCoords)))
            {
                auto& TexCoords = TexCoordChannel == 0 ? Result.TexCoords : Result.SecondaryTexCoords;
                const uint32 NumCoords = ChunkSize / 8;
                TexCoords.SetNumUninitialized(NumCoords);
                uint32 Off = ChunkStart;
                for (uint32 i = 0; i < NumCoords; i++)
                {
                    const float U = ReadFloat(Base, Off, DataSize);
                    const float V = ReadFloat(Base, Off, DataSize);
                    TexCoords[i] = FVector2D(U, V);
                }
            }
            ++TexCoordChannel;
        }
        else if (ChunkMagic == WMO_MOBA)
        {
            // Render batches: 24 bytes each
            const uint32 NumBatches = ChunkSize / 24;
            Result.Batches.SetNumUninitialized(NumBatches);
            uint32 Off = ChunkStart;
            for (uint32 i = 0; i < NumBatches; i++)
            {
                FWmoGroupData::FBatch& Batch = Result.Batches[i];

                // Skip bounding box: 6 int16 = 12 bytes
                Off += 12;

                Batch.IndexStart    = ReadU32(Base, Off, DataSize);
                Batch.IndexCount    = ReadU16(Base, Off, DataSize);
                Batch.VertexStart   = ReadU16(Base, Off, DataSize);
                Batch.VertexEnd     = ReadU16(Base, Off, DataSize);
                /*flags*/             ReadU8(Base, Off, DataSize);
                Batch.MaterialIndex = ReadU8(Base, Off, DataSize);
            }
        }
        else if (ChunkMagic == WMO_MOCV)
        {
            // Vertex colors: BGRA, 4 bytes each
            if (ColorChannel == 0)
            {
                const uint32 NumColors = ChunkSize / 4;
                Result.VertexColors.SetNumUninitialized(NumColors);
                uint32 Off = ChunkStart;
                for (uint32 i = 0; i < NumColors; i++)
                {
                    const uint8 B = ReadU8(Base, Off, DataSize);
                    const uint8 G = ReadU8(Base, Off, DataSize);
                    const uint8 R = ReadU8(Base, Off, DataSize);
                    const uint8 A = ReadU8(Base, Off, DataSize);
                    Result.VertexColors[i] = FColor(R, G, B, A);
                }
            }
            else if (ColorChannel == 1 && bHasSecondaryColors)
            {
                // MapObjComposite uses only the secondary color's alpha.
                const uint32 NumColors = ChunkSize / 4;
                Result.CompositeBlendWeights.SetNumUninitialized(NumColors);
                for (uint32 i = 0; i < NumColors; ++i)
                {
                    Result.CompositeBlendWeights[i] = Base[ChunkStart + 4 * i + 3];
                }
            }
            ++ColorChannel;
        }

        else if (ChunkMagic == WMO_MLIQ)
        {
            Result.Liquid = ReadLiquid(Base, ChunkStart, ChunkStart + ChunkSize);
        }

        // Advance to next sub-chunk
        Offset = ChunkStart + ChunkSize;
    }

    Result.bIsValid = Result.Vertices.Num() > 0 && Result.Indices.Num() > 0;
    UE_LOG(LogWmo, Log, TEXT("WMO group parsed: %d verts, %d indices, %d batches, %d colors"),
        Result.Vertices.Num(), Result.Indices.Num(), Result.Batches.Num(), Result.VertexColors.Num());
    return Result;
}
