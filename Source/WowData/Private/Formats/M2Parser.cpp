#include "Formats/M2Parser.h"
#include "Misc/Paths.h"
#include "Mpq/MpqManager.h"
DEFINE_LOG_CATEGORY_STATIC(LogM2, Log, All);

// ── Raw on-disk structures ──────────────────────────────────────────────────

#pragma pack(push, 1)

struct FM2Header
{
    uint32 Magic;               // 'MD20' = 0x3032444D
    uint32 Version;             // 264 for WotLK
    uint32 NameLength;
    uint32 NameOffset;
    uint32 GlobalFlags;
    uint32 nGlobalSequences;
    uint32 ofsGlobalSequences;
    uint32 nAnimations;
    uint32 ofsAnimations;
    uint32 nAnimationLookup;
    uint32 ofsAnimationLookup;
    uint32 nBones;
    uint32 ofsBones;
    uint32 nKeyBoneLookup;
    uint32 ofsKeyBoneLookup;
    uint32 nVertices;
    uint32 ofsVertices;
    uint32 nViews;              // Always 0 in WotLK; skins are in .skin files
    uint32 nColors;
    uint32 ofsColors;
    uint32 nTextures;
    uint32 ofsTextures;
    uint32 nTransparency;
    uint32 ofsTransparency;
    uint32 nTexAnims;
    uint32 ofsTexAnims;
    uint32 nTexReplace;
    uint32 ofsTexReplace;
    uint32 nRenderFlags;
    uint32 ofsRenderFlags;
    uint32 nBoneLookup;
    uint32 ofsBoneLookup;
    uint32 nTexLookup;
    uint32 ofsTexLookup;
    uint32 nTexUnits;
    uint32 ofsTexUnits;
    uint32 nTransLookup;
    uint32 ofsTransLookup;
    uint32 nTexAnimLookup;
    uint32 ofsTexAnimLookup;
    float  BoundingBox[6];      // min xyz, max xyz
    float  BoundingSphereRadius;
    float  CollisionBox[6];
    float  CollisionSphereRadius;
    uint32 nBoundingTriangles;
    uint32 ofsBoundingTriangles;
    uint32 nBoundingVertices;
    uint32 ofsBoundingVertices;
    uint32 nBoundingNormals;
    uint32 ofsBoundingNormals;
    uint32 nAttachments;
    uint32 ofsAttachments;
    uint32 nAttachmentLookup;
    uint32 ofsAttachmentLookup;
    uint32 nEvents;
    uint32 ofsEvents;
    uint32 nLights;
    uint32 ofsLights;
    uint32 nCameras;
    uint32 ofsCameras;
    uint32 nCameraLookup;
    uint32 ofsCameraLookup;
    uint32 nRibbonEmitters;
    uint32 ofsRibbonEmitters;
    uint32 nParticleEmitters;
    uint32 ofsParticleEmitters;
};

struct FM2VertexRaw
{
    float  Pos[3];
    uint8  BoneWeights[4];
    uint8  BoneIndices[4];
    float  Normal[3];
    float  TexCoords[2];
    float  TexCoords2[2];
};

struct FM2TextureEntry
{
    uint32 Type;
    uint32 Flags;
    uint32 NameLength;
    uint32 NameOffset;
};

struct FM2RenderFlagEntry
{
    uint16 Flags;
    uint16 BlendMode;
};

// ── Skin file structures ────────────────────────────────────────────────────

struct FM2SkinHeader
{
    uint32 Magic;               // 'SKIN' = 0x4E494B53
    uint32 nIndices;
    uint32 ofsIndices;
    uint32 nTriangles;
    uint32 ofsTriangles;
    uint32 nProperties;
    uint32 ofsProperties;
    uint32 nSubmeshes;
    uint32 ofsSubmeshes;
    uint32 nTextureUnits;
    uint32 ofsTextureUnits;
    uint32 LOD;
};

struct FM2SkinSubmesh
{
    uint16 ID;
    uint16 Level;
    uint16 StartVertex;
    uint16 nVertices;
    uint16 StartTriangle;
    uint16 nTriangles;
    uint16 nBones;
    uint16 StartBones;
    uint16 BoneInfluences;
    uint16 RootBone;
    float  CenterMass[3];
    float  CenterBoundingBox[3];
    float  Radius;
};

struct FM2SkinTextureUnit
{
    uint8  Flags;
    int8   PriorityPlane;
    int16  ShaderId;
    uint16 SkinSectionIndex;
    uint16 GeosetIndex;
    int16  ColorIndex;
    uint16 RenderFlagsIndex;
    uint16 MaterialLayer;
    uint16 OpCount;
    uint16 TextureComboIndex;
    uint16 TexCoordComboIndex;
    uint16 TransparencyComboIndex;
    uint16 TexAnimComboIndex;
};

struct FM2BoneRaw
{
	int32  KeyBoneId;
	uint32 Flags;
	int16  ParentBone;
	uint16 SubmeshId;
	uint16 Unk[2];
	// Animation blocks follow (translation, rotation, scale) — we skip for now
	// Each is 20 bytes (type, globalSeq, nTimestamps, ofsTimestamps, nValues, ofsValues)
	uint8 TransBlock[20];
	uint8 RotBlock[20];
	uint8 ScaleBlock[20];
	float PivotPoint[3];
};

struct FM2AnimSequenceRaw
{
	uint16 AnimationId;
	uint16 SubAnimationId;
	uint32 Length;
	float  MoveSpeed;
	uint32 Flags;
	uint32 Frequency;
	int32 MinRepetitions;
	int32 MaxRepetitions;
	uint32 BlendTime;
	float  BoundsMin[3];
	float  BoundsMax[3];
	float  BoundRadius;
	int16  NextAnimation;
	uint16 AliasNext;
};

struct FM2AttachmentRaw
{
    uint32 Id;
    uint32 Bone;
    float Position[3];
    uint8 EnabledBlock[20]; // AnimBlock — ignored
};

struct FM2CameraRaw
{
    int32 Type;
    float Fov,FarClip,NearClip;
    uint8 PositionTrack[20];
    float Position[3];
    uint8 TargetTrack[20];
    float Target[3];
    uint8 RollTrack[20];
};
static_assert(sizeof(FM2CameraRaw)==100);

struct FM2ArrayRaw {uint32 Count,Offset;};
struct FM2ParticleTrackRaw {uint16 Interpolation; int16 GlobalSequence; FM2ArrayRaw Times,Values;};
struct FM2LightRaw
{
    uint16 Type; int16 Bone; float Position[3];
    FM2ParticleTrackRaw AmbientColor,AmbientIntensity,DiffuseColor,DiffuseIntensity,AttenuationStart,AttenuationEnd,Visibility;
};
struct FM2LightQuatRaw {int16 X,Y,Z,W;};
static_assert(sizeof(FM2LightRaw)==156);
struct FM2ParticleCurveRaw {FM2ArrayRaw Times,Values;};
struct FM2ColorRaw {FM2ParticleTrackRaw Color,Alpha;};
struct FM2TransformRaw {FM2ParticleTrackRaw Translation,Rotation,Scale;};
struct FM2RibbonRaw
{
    uint32 Id; int16 Bone; uint16 Padding; float Position[3]; FM2ArrayRaw Textures,Materials;
    FM2ParticleTrackRaw Color,Alpha,Above,Below;
    float EdgesPerSecond,EdgeLifetime,Gravity; uint16 Rows,Cols;
    FM2ParticleTrackRaw Slot,Visibility; int16 Priority; uint16 Padding2;
};
static_assert(sizeof(FM2RibbonRaw)==176);
struct FM2ParticleEmitterRaw
{
    uint32 Id,Flags; float Position[3]; int16 Bone; uint16 Texture;
    FM2ArrayRaw GeometryModel,RecursionModel;
    uint8 BlendMode,EmitterType; uint16 ColorIndex,Unknown; int16 Priority; uint16 Rows,Cols;
    FM2ParticleTrackRaw Speed,Variation,Latitude,Longitude,Gravity,Life;
    float LifeVariation; FM2ParticleTrackRaw Rate; float RateVariation;
    FM2ParticleTrackRaw Width,Length,ZSource;
    FM2ParticleCurveRaw Color,Alpha,Scale; float ScaleVariation[2];
    FM2ParticleCurveRaw HeadCell,TailCell;
    float TailLength,TwinkleFps,TwinkleOnOff,TwinkleRange[2],InitialVelocity,Drag,InitialSpin,InitialSpinVariation,Spin,SpinVariation;
    float Tumble[6],Wind[3],WindTime,Follow[4];
    FM2ArrayRaw Spline; FM2ParticleTrackRaw Visibility;
};
static_assert(sizeof(FM2ParticleTrackRaw)==20 && sizeof(FM2ParticleCurveRaw)==16);
static_assert(sizeof(FM2ParticleEmitterRaw)==476);
static_assert(STRUCT_OFFSET(FM2ParticleEmitterRaw,Speed)==52 && STRUCT_OFFSET(FM2ParticleEmitterRaw,Color)==260 && STRUCT_OFFSET(FM2ParticleEmitterRaw,Visibility)==456);

#pragma pack(pop)

// ── Helpers ─────────────────────────────────────────────────────────────────

template<typename T>
static bool SafeRead(const uint8* Base, int32 TotalSize, uint32 Offset, uint32 Count, const T*& OutPtr)
{
    const uint64 End = static_cast<uint64>(Offset) + static_cast<uint64>(Count) * sizeof(T);
    if (End > static_cast<uint64>(TotalSize))
    {
        OutPtr = nullptr;
        return false;
    }
    OutPtr = reinterpret_cast<const T*>(Base + Offset);
    return true;
}

template<typename T> static bool ReadParticleScalarTrack(const uint8* Base,int32 Size,const FM2ParticleTrackRaw& Src,FM2ParticleFloatTrack& Out,int64& Budget)
{
    if(Src.Interpolation>1 || Src.Times.Count!=Src.Values.Count || Src.Times.Count>256) return false;
    const FM2ArrayRaw *Times=nullptr,*Values=nullptr;
    if(!SafeRead(Base,Size,Src.Times.Offset,Src.Times.Count,Times) || !SafeRead(Base,Size,Src.Values.Offset,Src.Values.Count,Values)) return false;
    const int64 HeaderCost=int64(Src.Times.Count)*sizeof(TM2ParticleCurve<float>); if(HeaderCost>Budget) return false; Budget-=HeaderCost;
    FM2ParticleFloatTrack Parsed; Parsed.Interpolation=Src.Interpolation; Parsed.GlobalSequence=Src.GlobalSequence; Parsed.Sequences.SetNum(Src.Times.Count);
    for(uint32 I=0;I<Src.Times.Count;++I)
    {
        if(Values[I].Count>4096 || (Times[I].Count!=Values[I].Count && !(Times[I].Count==0 && Values[I].Count==1))) return false;
        const int64 Cost=int64(Values[I].Count)*(sizeof(float)+sizeof(float)); if(Cost>Budget) return false; Budget-=Cost;
        const uint32* Timestamps=nullptr; const T* Keys=nullptr;
        if(!SafeRead(Base,Size,Times[I].Offset,Times[I].Count,Timestamps) || !SafeRead(Base,Size,Values[I].Offset,Values[I].Count,Keys)) return false;
        auto& Sequence=Parsed.Sequences[I];
        for(uint32 J=0;J<Values[I].Count;++J)
        {
            const float Time=Times[I].Count?float(Timestamps[J]):0,Value=float(Keys[J]);
            if(!FMath::IsFinite(Value) || (J && Time<Sequence.Times.Last())) return false;
            Sequence.Times.Add(Time); Sequence.Values.Add(Value);
        }
    }
    Out=MoveTemp(Parsed); return true;
}
template<typename Raw,typename Value,typename Convert> static bool ReadAnimated(const uint8* Base,int32 Size,const FM2ParticleTrackRaw& Src,TM2AnimatedTrack<Value>& Out,int64& Budget,Convert Make)
{
    if(Src.Interpolation>1 || Src.Times.Count!=Src.Values.Count || Src.Times.Count>256) return false;
    const FM2ArrayRaw *Times=nullptr,*Values=nullptr;
    if(!SafeRead(Base,Size,Src.Times.Offset,Src.Times.Count,Times) || !SafeRead(Base,Size,Src.Values.Offset,Src.Values.Count,Values)) return false;
    TM2AnimatedTrack<Value> Parsed; Parsed.Interpolation=Src.Interpolation; Parsed.GlobalSequence=Src.GlobalSequence; Parsed.Sequences.SetNum(Src.Times.Count);
    for(uint32 I=0;I<Src.Times.Count;++I)
    {
        if(Values[I].Count>4096 || (Times[I].Count!=Values[I].Count && !(Times[I].Count==0 && Values[I].Count==1))) return false;
        const int64 Cost=int64(Values[I].Count)*(sizeof(Value)+sizeof(float)); if(Cost>Budget) return false; Budget-=Cost;
        const uint32* Timestamps=nullptr; const Raw* Keys=nullptr;
        if(!SafeRead(Base,Size,Times[I].Offset,Times[I].Count,Timestamps) || !SafeRead(Base,Size,Values[I].Offset,Values[I].Count,Keys)) return false;
        auto& Sequence=Parsed.Sequences[I];
        for(uint32 J=0;J<Values[I].Count;++J)
        {
            const Value V=Make(Keys[J]); const float Time=Times[I].Count?float(Timestamps[J]):0;
            if(V.ContainsNaN() || (J && Time<Sequence.Times.Last())) return false;
            Sequence.Times.Add(Time); Sequence.Values.Add(V);
        }
    }
    Out=MoveTemp(Parsed); return true;
}
static FString M2String(const uint8* Base,int32 Size,uint32 Offset,uint32 Count)
{
    const ANSICHAR* Chars=nullptr;
    if(!Count || Count>1024*1024 || !SafeRead(Base,Size,Offset,Count,Chars)) return FString();
    uint32 Length=0; while(Length<Count && Chars[Length]) ++Length;
    const FUTF8ToTCHAR Text(Chars,Length); return FString(Text.Length(),Text.Get());
}
template<typename T> static bool ParticleValueFinite(const T& Value) {return !Value.ContainsNaN();}
template<> bool ParticleValueFinite(const float& Value) {return FMath::IsFinite(Value);}
template<typename Raw,typename Value,typename Convert> static bool ReadParticleCurve(const uint8* Base,int32 Size,const FM2ParticleCurveRaw& Src,TM2ParticleCurve<Value>& Out,int64& Budget,Convert MakeValue)
{
    if(Src.Times.Count!=Src.Values.Count || Src.Times.Count>4096) return false;
    const int64 Cost=int64(Src.Values.Count)*(sizeof(Value)+sizeof(float)); if(Cost>Budget) return false; Budget-=Cost;
    const int16* Times=nullptr; const Raw* Values=nullptr;
    if(!SafeRead(Base,Size,Src.Times.Offset,Src.Times.Count,Times) || !SafeRead(Base,Size,Src.Values.Offset,Src.Values.Count,Values)) return false;
    TM2ParticleCurve<Value> Parsed;
    for(uint32 I=0;I<Src.Values.Count;++I)
    {
        const float Time=FMath::Clamp(float(Times[I])/32767.f,0.f,1.f); const auto Key=MakeValue(Values[I]);
        if(!ParticleValueFinite(Key) || (I && Time<Parsed.Times.Last())) return false;
        Parsed.Times.Add(Time); Parsed.Values.Add(Key);
    }
    Out=MoveTemp(Parsed); return true;
}

// ── Implementation ──────────────────────────────────────────────────────────

template<typename T,int32 Width> static bool ReadCameraTrack(const uint8* Base,int32 Size,const uint8* Raw,FM2Data::TSplineTrack<T>& Out)
{
    FM2ParticleTrackRaw Header;FMemory::Memcpy(&Header,Raw,sizeof(Header));
    if(Header.Interpolation>3 || Header.Times.Count!=Header.Values.Count || Header.Times.Count>64) return false;
    const FM2ArrayRaw *Times=nullptr,*Values=nullptr;
    if(!SafeRead(Base,Size,Header.Times.Offset,Header.Times.Count,Times) || !SafeRead(Base,Size,Header.Values.Offset,Header.Values.Count,Values)) return false;
    FM2Data::TSplineTrack<T> Parsed;Parsed.Interpolation=Header.Interpolation;Parsed.GlobalSequence=Header.GlobalSequence;
    for(uint32 I=0;I<Header.Times.Count;++I)
    {
        if(Times[I].Count!=Values[I].Count || Times[I].Count>4096) return false;
        const uint32* Stamp=nullptr;const float* Keys=nullptr;
        if(!SafeRead(Base,Size,Times[I].Offset,Times[I].Count,Stamp) || !SafeRead(Base,Size,Values[I].Offset,Values[I].Count*Width*3,Keys)) return false;
        auto& S=Parsed.Sequences.AddDefaulted_GetRef();
        for(uint32 J=0;J<Times[I].Count;++J)
        {
            if(J && Stamp[J]<Stamp[J-1]) return false;
            typename FM2Data::TSplineTrack<T>::FKey K;
            T* Parts[]={&K.Value,&K.In,&K.Out};
            for(int32 P=0;P<3;++P)
            {
                const float* V=Keys+(J*3+P)*Width;
                for(int32 C=0;C<Width;++C) if(!FMath::IsFinite(V[C])) return false;
                if constexpr(Width==3) *Parts[P]=FVector(V[0],V[1],V[2]);else *Parts[P]=V[0];
            }
            S.Times.Add(Stamp[J]);S.Keys.Add(K);
        }
    }
    Out=MoveTemp(Parsed);return true;
}

bool FM2Parser::HasLightTable(const TArray<uint8>& Data)
{
    if(Data.Num()<sizeof(FM2Header)) return false;
    const auto* Header=reinterpret_cast<const FM2Header*>(Data.GetData());
    return Header->Magic==0x3032444D && Header->Version==264 && Header->nLights>0;
}

FM2Data FM2Parser::Parse(const TArray<uint8>& InData, const TArray<uint8>& SkinData,
    const FMpqManager* Mpq, const FString& ModelPath)
{
    FM2Data Result;

    // ── Validate M2 header ──────────────────────────────────────────────
    if (InData.Num() < static_cast<int32>(sizeof(FM2Header)))
    {
        UE_LOG(LogM2, Error, TEXT("M2 data too small (%d bytes)"), InData.Num());
        return Result;
    }

    const uint8* M2Base = InData.GetData();
    const int32  M2Size = InData.Num();
    const FM2Header& Header = *reinterpret_cast<const FM2Header*>(M2Base);

    // Magic check: 'MD20' stored little-endian as 0x3032444D
    if (Header.Magic != 0x3032444D)
    {
        UE_LOG(LogM2, Error, TEXT("Bad M2 magic: 0x%08X"), Header.Magic);
        return Result;
    }

    UE_LOG(LogM2, Verbose, TEXT("M2 version=%u, verts=%u, textures=%u, bones=%u"),
        Header.Version, Header.nVertices, Header.nTextures, Header.nBones);

    // ── Read model name ─────────────────────────────────────────────────
    const FString ModelName=M2String(M2Base,M2Size,Header.NameOffset,Header.NameLength);

    // ── Bounding box ────────────────────────────────────────────────────
    // WoW coordinate system: Z-up, Y-north. Convert to UE: X-forward, Z-up.
    // WoW (X,Y,Z) -> UE (Y, X, Z)  — or just store as-is and let the
    // mesh builder handle coordinate conversion.  We store raw here.
    Result.BoundingBox = FBox(
        FVector(Header.BoundingBox[0], Header.BoundingBox[1], Header.BoundingBox[2]),
        FVector(Header.BoundingBox[3], Header.BoundingBox[4], Header.BoundingBox[5])
    );
    Result.BoundingSphereRadius = Header.BoundingSphereRadius;
    Result.NumBones = Header.nBones;

    const FM2CameraRaw* Cameras=nullptr;
    if(Header.nCameras<=64 && SafeRead(M2Base,M2Size,Header.ofsCameras,Header.nCameras,Cameras))
        for(uint32 I=0;I<Header.nCameras;++I)
        {
            const auto& Raw=Cameras[I]; FM2Data::FCamera View;
            View.Type=Raw.Type;View.Fov=Raw.Fov;View.NearClip=Raw.NearClip;View.FarClip=Raw.FarClip;
            View.PositionPivot=FVector(Raw.Position[0],Raw.Position[1],Raw.Position[2]);View.TargetPivot=FVector(Raw.Target[0],Raw.Target[1],Raw.Target[2]);
            // Portraits historically accept a readable first value even when
            // the optional time table is absent. Keep that static fallback;
            // only validated complete tracks may animate the Glue camera.
            const auto FirstValue=[&](const uint8* Track)
            {
                FM2ParticleTrackRaw H;FMemory::Memcpy(&H,Track,sizeof(H));
                const FM2ArrayRaw* Arrays=nullptr;const float* Key=nullptr;
                if(!H.Values.Count || H.Values.Count>64 || !SafeRead(M2Base,M2Size,H.Values.Offset,H.Values.Count,Arrays) ||
                    !Arrays[0].Count || !SafeRead(M2Base,M2Size,Arrays[0].Offset,9,Key)) return FVector::ZeroVector;
                const FVector V(Key[0],Key[1],Key[2]);return V.ContainsNaN()?FVector::ZeroVector:V;
            };
            const bool PositionValid=ReadCameraTrack<FVector,3>(M2Base,M2Size,Raw.PositionTrack,View.PositionTrack);
            const bool TargetValid=ReadCameraTrack<FVector,3>(M2Base,M2Size,Raw.TargetTrack,View.TargetTrack);
            ReadCameraTrack<float,1>(M2Base,M2Size,Raw.RollTrack,View.RollTrack);
            View.Position=View.PositionPivot+(PositionValid?View.PositionTrack.Sample(0,Result.GlobalSequenceDurations,FVector::ZeroVector):FirstValue(Raw.PositionTrack));
            View.Target=View.TargetPivot+(TargetValid?View.TargetTrack.Sample(0,Result.GlobalSequenceDurations,FVector::ZeroVector):FirstValue(Raw.TargetTrack));
            if(FMath::IsFinite(View.Fov) && View.Fov>0 && View.Fov<PI && !View.Position.ContainsNaN() &&
                !View.Target.ContainsNaN() && FVector::DistSquared(View.Position,View.Target)>SMALL_NUMBER) Result.Cameras.Add(View);
        }

    // M2Event has a timestamp-only track (not a value track).
    const uint8* EventTable=nullptr;
    if(Header.nEvents<=1024 && SafeRead(M2Base,M2Size,Header.ofsEvents,Header.nEvents*36,EventTable))
        for(uint32 I=0;I<Header.nEvents;++I)
        {
            const auto* Raw=EventTable+I*36;FM2Data::FEvent E;
            ANSICHAR Token[5];FMemory::Memcpy(Token,Raw,4);Token[4]=0;E.Token=ANSI_TO_TCHAR(Token);
            FMemory::Memcpy(&E.Data,Raw+4,4);FMemory::Memcpy(&E.Bone,Raw+8,4);
            const float* P=reinterpret_cast<const float*>(Raw+12);E.Position=FVector(P[0],P[1],P[2]);
            FMemory::Memcpy(&E.GlobalSequence,Raw+26,2);uint32 Count=0,Offset=0;FMemory::Memcpy(&Count,Raw+28,4);FMemory::Memcpy(&Offset,Raw+32,4);
            const FM2ArrayRaw* Arrays=nullptr;if(Count>64 || !SafeRead(M2Base,M2Size,Offset,Count,Arrays)) continue;
            bool Valid=true;for(uint32 S=0;S<Count;++S)
            {
                const uint32* Times=nullptr;if(Arrays[S].Count>4096 || !SafeRead(M2Base,M2Size,Arrays[S].Offset,Arrays[S].Count,Times)){Valid=false;break;}
                auto& Dest=E.Times.AddDefaulted_GetRef();if(Arrays[S].Count) Dest.Append(Times,Arrays[S].Count);
            }
            if(Valid) Result.Events.Add(MoveTemp(E));
        }

    // Dedicated simplified collision data, not the visible leaves/cloth mesh.
    const float* CollisionPositions = nullptr;
    const uint16* CollisionIndices = nullptr;
    if (Header.nBoundingVertices <= 1000000 && Header.nBoundingTriangles <= 3000000 &&
        SafeRead(M2Base, M2Size, Header.ofsBoundingVertices, Header.nBoundingVertices * 3, CollisionPositions) &&
        SafeRead(M2Base, M2Size, Header.ofsBoundingTriangles, Header.nBoundingTriangles, CollisionIndices))
    {
        for (uint32 I = 0; I < Header.nBoundingVertices; ++I)
            Result.CollisionVertices.Add(FVector(CollisionPositions[I * 3], CollisionPositions[I * 3 + 1], CollisionPositions[I * 3 + 2]));
        if (Header.nBoundingTriangles) Result.CollisionIndices.Append(CollisionIndices, Header.nBoundingTriangles);
    }

    // ── Read vertices ───────────────────────────────────────────────────
    const FM2VertexRaw* RawVerts = nullptr;
    if (!SafeRead(M2Base, M2Size, Header.ofsVertices, Header.nVertices, RawVerts))
    {
        UE_LOG(LogM2, Error, TEXT("Vertex data out of bounds"));
        return Result;
    }

    Result.Vertices.SetNum(Header.nVertices);
    for (uint32 i = 0; i < Header.nVertices; i++)
    {
        const FM2VertexRaw& Src = RawVerts[i];
        FM2Vertex& Dst = Result.Vertices[i];
        Dst.Position = FVector(Src.Pos[0], Src.Pos[1], Src.Pos[2]);
        Dst.Normal   = FVector(Src.Normal[0], Src.Normal[1], Src.Normal[2]);
        Dst.TexCoord = FVector2D(Src.TexCoords[0], Src.TexCoords[1]);
        Dst.TexCoord2 = FVector2D(Src.TexCoords2[0], Src.TexCoords2[1]);
        FMemory::Memcpy(Dst.BoneWeights, Src.BoneWeights, 4);
        FMemory::Memcpy(Dst.BoneIndices, Src.BoneIndices, 4);
    }

    // ── Read bones ───────────────────────────────────────────────────────
    const FM2BoneRaw* RawBones = nullptr;
    if (Header.nBones > 0 && SafeRead(M2Base, M2Size, Header.ofsBones, Header.nBones, RawBones))
    {
        Result.Bones.SetNum(Header.nBones);
        for (uint32 i = 0; i < Header.nBones; i++)
        {
            const FM2BoneRaw& Src = RawBones[i];
            FM2Bone& Dst = Result.Bones[i];
            Dst.KeyBoneId = Src.KeyBoneId;
            Dst.Flags = Src.Flags;
            Dst.ParentBone = Src.ParentBone;
            Dst.PivotPoint = FVector(Src.PivotPoint[0], Src.PivotPoint[1], Src.PivotPoint[2]);
        }
        UE_LOG(LogM2, Verbose, TEXT("  Parsed %d bones"), Result.Bones.Num());
    }

    // ── Read animation sequences ────────────────────────────────────────
    const FM2AnimSequenceRaw* RawAnims = nullptr;
    if (Header.nAnimations > 0 && SafeRead(M2Base, M2Size, Header.ofsAnimations, Header.nAnimations, RawAnims))
    {
        Result.Animations.SetNum(Header.nAnimations);
        for (uint32 i = 0; i < Header.nAnimations; i++)
        {
            const FM2AnimSequenceRaw& Src = RawAnims[i];
            FM2AnimSequence& Dst = Result.Animations[i];
            Dst.AnimationId = Src.AnimationId;
            Dst.SubAnimationId = Src.SubAnimationId;
            Dst.Length = Src.Length;
            Dst.MoveSpeed = Src.MoveSpeed;
            Dst.Flags = Src.Flags;
            Dst.Frequency = Src.Frequency;
            Dst.MinRepetitions = Src.MinRepetitions;
            Dst.MaxRepetitions = Src.MaxRepetitions;
            Dst.BlendTimeMs = Src.BlendTime;
            Dst.NextAnimation = Src.NextAnimation;
            Dst.AliasNext = Src.AliasNext;
            Dst.BoundsMaxZ = Src.BoundsMax[2];
        }
        UE_LOG(LogM2, Verbose, TEXT("  Parsed %d animation sequences"), Result.Animations.Num());
    }

    // ── Parse animation keyframes ─────────────────────────────────────────
    // Helper function to unpack quaternions from int16 values
    auto UnpackQuaternion = [](int16 x, int16 y, int16 z, int16 w) -> FQuat
    {
        return FQuat(
            (x < 0 ? (x + 32768) : (x - 32767)) / 32767.0f,
            (y < 0 ? (y + 32768) : (y - 32767)) / 32767.0f,
            (z < 0 ? (z + 32768) : (z - 32767)) / 32767.0f,
            (w < 0 ? (w + 32768) : (w - 32767)) / 32767.0f
        );
    };

    // Structure for animation block header (20 bytes)
    struct FAnimBlock
    {
        uint16 InterpolationType;
        uint16 GlobalSequence;
        uint32 nTimestampArrays;
        uint32 ofsTimestampArrays;
        uint32 nValueArrays;
        uint32 ofsValueArrays;
    };

    // Sub-array header (8 bytes)
    struct FSubArrayHeader
    {
        uint32 nEntries;
        uint32 ofsEntries;
    };

    if (RawAnims && RawBones)
    {
        constexpr uint32 EmbeddedSequence = 0x20;
        constexpr uint32 AliasedSequence = 0x40;
        constexpr uint32 PlayOnce = 0x01;
        const auto IsKeyless = [&](const uint8* Data, uint32 Sequence)
        {
            const auto& Block = *reinterpret_cast<const FAnimBlock*>(Data);
            const uint32 Index = int16(Block.GlobalSequence) >= 0 ? 0u : Sequence;
            const bool bHasTimes = Index < Block.nTimestampArrays;
            const bool bHasValues = Index < Block.nValueArrays;
            if (!bHasTimes && !bHasValues) return true;
            const FSubArrayHeader* Times = nullptr;
            const FSubArrayHeader* Values = nullptr;
            return bHasTimes && bHasValues &&
                SafeRead(M2Base, M2Size, Block.ofsTimestampArrays, Block.nTimestampArrays, Times) &&
                SafeRead(M2Base, M2Size, Block.ofsValueArrays, Block.nValueArrays, Values) &&
                !Times[Index].nEntries && !Values[Index].nEntries;
        };
        const FString AnimationBase = FPaths::GetBaseFilename(ModelPath, false);
        TArray<uint8> ExternalKeys;
        Result.AnimationTracks.Reserve(Header.nAnimations);

        for (uint32 animIdx = 0; animIdx < Header.nAnimations; animIdx++)
        {
            const FM2AnimSequenceRaw& AnimSeq = RawAnims[animIdx];
            const bool bEmbedded = (AnimSeq.Flags & EmbeddedSequence) != 0;
            // Outer track arrays always address the M2. Local key offsets use
            // the sequence's own storage, while global keys stay in the M2.
            const uint8* SequenceBase = M2Base;
            int32 SequenceSize = M2Size;
            if (!bEmbedded)
            {
                if (!Mpq || AnimationBase.IsEmpty()) continue;
                uint32 SourceIndex = animIdx;
                uint32 Depth = 0;
                while (SourceIndex < Header.nAnimations && (RawAnims[SourceIndex].Flags & AliasedSequence)
                    && Depth < Header.nAnimations)
                {
                    SourceIndex = RawAnims[SourceIndex].AliasNext;
                    ++Depth;
                }
                if (SourceIndex >= Header.nAnimations || Depth == Header.nAnimations) continue;
                const FM2AnimSequenceRaw& Source = RawAnims[SourceIndex];
                const FString Path = FString::Printf(TEXT("%s%04d-%02d.anim"), *AnimationBase,
                    int32(Source.AnimationId), int32(Source.SubAnimationId));
                ExternalKeys.Reset();
                if (!Mpq->ReadFile(Path, ExternalKeys) || ExternalKeys.IsEmpty()) continue;
                SequenceBase = ExternalKeys.GetData();
                SequenceSize = ExternalKeys.Num();
            }

            FM2AnimationData AnimData;
            AnimData.AnimationId = AnimSeq.AnimationId;
            AnimData.SubAnimationId = AnimSeq.SubAnimationId;
            AnimData.Duration = AnimSeq.Length;
            AnimData.bIsLooping = !(AnimSeq.Flags & PlayOnce) ||
                AnimSeq.AnimationId == 0 || AnimSeq.AnimationId == 4 || AnimSeq.AnimationId == 5; // Stand, Walk, Run
            AnimData.MoveSpeed = AnimSeq.MoveSpeed;
            AnimData.BoneTracks.SetNum(Header.nBones);

            bool bHasAnyKeyframes = false;

            // Process each bone's animation data
            for (uint32 boneIdx = 0; boneIdx < Header.nBones; boneIdx++)
            {
                const FM2BoneRaw& Bone = RawBones[boneIdx];
                FM2BoneTrack& Track = AnimData.BoneTracks[boneIdx];

                // Parse translation block
                const FAnimBlock* TransBlock = reinterpret_cast<const FAnimBlock*>(Bone.TransBlock);
                Track.TranslationGlobal=TransBlock->GlobalSequence;
                // A global sequence stores its keys in array zero, shared by
                // every animation. Hip sheath bones use this for their rest rotation.
                const uint32 TranslationIndex = Track.TranslationGlobal >= 0 ? 0 : animIdx;
                const uint8* TranslationBase = Track.TranslationGlobal >= 0 ? M2Base : SequenceBase;
                const int32 TranslationSize = Track.TranslationGlobal >= 0 ? M2Size : SequenceSize;
                if (TransBlock->nTimestampArrays > TranslationIndex && TransBlock->nValueArrays > TranslationIndex)
                {
                    const FSubArrayHeader* TimestampHeaders = nullptr;
                    const FSubArrayHeader* ValueHeaders = nullptr;

                    if (SafeRead(M2Base, M2Size, TransBlock->ofsTimestampArrays, TransBlock->nTimestampArrays, TimestampHeaders) &&
                        SafeRead(M2Base, M2Size, TransBlock->ofsValueArrays, TransBlock->nValueArrays, ValueHeaders))
                    {
                        const FSubArrayHeader& TimestampHeader = TimestampHeaders[TranslationIndex];
                        const FSubArrayHeader& ValueHeader = ValueHeaders[TranslationIndex];

                        if (TimestampHeader.nEntries > 0 && TimestampHeader.nEntries == ValueHeader.nEntries
                            && ValueHeader.nEntries <= MAX_uint32 / 3)
                        {
                            const uint32* Timestamps = nullptr;
                            const float* Values = nullptr; // 3 floats per entry (FVector)

                            if (SafeRead(TranslationBase, TranslationSize, TimestampHeader.ofsEntries, TimestampHeader.nEntries, Timestamps) &&
                                SafeRead(TranslationBase, TranslationSize, ValueHeader.ofsEntries, ValueHeader.nEntries * 3, Values))
                            {
                                Track.TransTimestamps.SetNum(TimestampHeader.nEntries);
                                Track.TransValues.SetNum(ValueHeader.nEntries);

                                FMemory::Memcpy(Track.TransTimestamps.GetData(), Timestamps, TimestampHeader.nEntries * sizeof(uint32));

                                for (uint32 i = 0; i < ValueHeader.nEntries; i++)
                                {
                                    Track.TransValues[i] = FVector(Values[i * 3], Values[i * 3 + 1], Values[i * 3 + 2]);
                                }
                                bHasAnyKeyframes = true;
                            }
                        }
                    }
                }

                // Parse rotation block
                const FAnimBlock* RotBlock = reinterpret_cast<const FAnimBlock*>(Bone.RotBlock);
                Track.RotationGlobal=RotBlock->GlobalSequence;
                const uint32 RotationIndex = Track.RotationGlobal >= 0 ? 0 : animIdx;
                const uint8* RotationBase = Track.RotationGlobal >= 0 ? M2Base : SequenceBase;
                const int32 RotationSize = Track.RotationGlobal >= 0 ? M2Size : SequenceSize;
                if (RotBlock->nTimestampArrays > RotationIndex && RotBlock->nValueArrays > RotationIndex)
                {
                    const FSubArrayHeader* TimestampHeaders = nullptr;
                    const FSubArrayHeader* ValueHeaders = nullptr;

                    if (SafeRead(M2Base, M2Size, RotBlock->ofsTimestampArrays, RotBlock->nTimestampArrays, TimestampHeaders) &&
                        SafeRead(M2Base, M2Size, RotBlock->ofsValueArrays, RotBlock->nValueArrays, ValueHeaders))
                    {
                        const FSubArrayHeader& TimestampHeader = TimestampHeaders[RotationIndex];
                        const FSubArrayHeader& ValueHeader = ValueHeaders[RotationIndex];

                        if (TimestampHeader.nEntries > 0 && TimestampHeader.nEntries == ValueHeader.nEntries
                            && ValueHeader.nEntries <= MAX_uint32 / 4)
                        {
                            const uint32* Timestamps = nullptr;
                            const int16* Values = nullptr; // 4 int16 per entry (packed quaternion)

                            if (SafeRead(RotationBase, RotationSize, TimestampHeader.ofsEntries, TimestampHeader.nEntries, Timestamps) &&
                                SafeRead(RotationBase, RotationSize, ValueHeader.ofsEntries, ValueHeader.nEntries * 4, Values))
                            {
                                Track.RotTimestamps.SetNum(TimestampHeader.nEntries);
                                Track.RotValues.SetNum(ValueHeader.nEntries);

                                FMemory::Memcpy(Track.RotTimestamps.GetData(), Timestamps, TimestampHeader.nEntries * sizeof(uint32));

                                for (uint32 i = 0; i < ValueHeader.nEntries; i++)
                                {
                                    int16 x = Values[i * 4];
                                    int16 y = Values[i * 4 + 1];
                                    int16 z = Values[i * 4 + 2];
                                    int16 w = Values[i * 4 + 3];
                                    Track.RotValues[i] = UnpackQuaternion(x, y, z, w);
                                }
                                bHasAnyKeyframes = true;
                            }
                        }
                    }
                }

                // Parse scale block
                const FAnimBlock* ScaleBlock = reinterpret_cast<const FAnimBlock*>(Bone.ScaleBlock);
                Track.ScaleGlobal=ScaleBlock->GlobalSequence;
                Track.ScaleInterpolation=ScaleBlock->InterpolationType;
                const uint32 ScaleIndex = Track.ScaleGlobal >= 0 ? 0 : animIdx;
                const uint8* ScaleBase = Track.ScaleGlobal >= 0 ? M2Base : SequenceBase;
                const int32 ScaleSize = Track.ScaleGlobal >= 0 ? M2Size : SequenceSize;
                if (ScaleBlock->nTimestampArrays > ScaleIndex && ScaleBlock->nValueArrays > ScaleIndex)
                {
                    const FSubArrayHeader* TimestampHeaders = nullptr;
                    const FSubArrayHeader* ValueHeaders = nullptr;

                    if (SafeRead(M2Base, M2Size, ScaleBlock->ofsTimestampArrays, ScaleBlock->nTimestampArrays, TimestampHeaders) &&
                        SafeRead(M2Base, M2Size, ScaleBlock->ofsValueArrays, ScaleBlock->nValueArrays, ValueHeaders))
                    {
                        const FSubArrayHeader& TimestampHeader = TimestampHeaders[ScaleIndex];
                        const FSubArrayHeader& ValueHeader = ValueHeaders[ScaleIndex];

                        if (TimestampHeader.nEntries > 0 && TimestampHeader.nEntries == ValueHeader.nEntries
                            && ValueHeader.nEntries <= MAX_uint32 / 3)
                        {
                            const uint32* Timestamps = nullptr;
                            const float* Values = nullptr; // 3 floats per entry (FVector)

                            if (SafeRead(ScaleBase, ScaleSize, TimestampHeader.ofsEntries, TimestampHeader.nEntries, Timestamps) &&
                                SafeRead(ScaleBase, ScaleSize, ValueHeader.ofsEntries, ValueHeader.nEntries * 3, Values))
                            {
                                Track.ScaleTimestamps.SetNum(TimestampHeader.nEntries);
                                Track.ScaleValues.SetNum(ValueHeader.nEntries);

                                FMemory::Memcpy(Track.ScaleTimestamps.GetData(), Timestamps, TimestampHeader.nEntries * sizeof(uint32));

                                for (uint32 i = 0; i < ValueHeader.nEntries; i++)
                                {
                                    Track.ScaleValues[i] = FVector(Values[i * 3], Values[i * 3 + 1], Values[i * 3 + 2]);
                                }
                                bHasAnyKeyframes = true;
                            }
                        }
                    }
                }
            }

            if (bHasAnyKeyframes)
            {
                Result.AnimationTracks.Add(MoveTemp(AnimData));
            }
            else if (bEmbedded && !(AnimSeq.Flags & AliasedSequence) && AnimSeq.Length)
            {
                // Preserve genuine static states without presenting them as keyed clips to other models or callers.
                bool bKeyless = true;
                for (uint32 Bone = 0; Bone < Header.nBones && bKeyless; ++Bone)
                {
                    bKeyless = IsKeyless(RawBones[Bone].TransBlock, animIdx) &&
                        IsKeyless(RawBones[Bone].RotBlock, animIdx) && IsKeyless(RawBones[Bone].ScaleBlock, animIdx);
                }
                Result.Animations[animIdx].bUsesReferencePose = bKeyless;
            }
        }

        UE_LOG(LogM2, Verbose, TEXT("  Parsed %d animation tracks with keyframe data"), Result.AnimationTracks.Num());
    }

    // ── Read textures ───────────────────────────────────────────────────
    const FM2TextureEntry* TexEntries = nullptr;
    if (Header.nTextures > 0 && SafeRead(M2Base, M2Size, Header.ofsTextures, Header.nTextures, TexEntries))
    {
        Result.TexturePaths.SetNum(Header.nTextures);
        Result.TextureTypes.SetNum(Header.nTextures);
        Result.TextureFlags.SetNum(Header.nTextures);
        for (uint32 i = 0; i < Header.nTextures; i++)
        {
            const FM2TextureEntry& Tex = TexEntries[i];
            Result.TextureTypes[i] = Tex.Type;
            Result.TextureFlags[i] = Tex.Flags;
            if (Tex.Type == 0 && Tex.NameLength > 1)
            {
                // Type 0 = filename-based texture
                FString Path=M2String(M2Base,M2Size,Tex.NameOffset,Tex.NameLength);
                // Normalise path separators
                Path.ReplaceInline(TEXT("\\"), TEXT("/"));
                Result.TexturePaths[i] = Path;
            }
            else
            {
                // Type != 0 means a replaceable texture (skin, hair, etc.)
                // Store empty string; the renderer resolves these by type at runtime
                Result.TexturePaths[i] = FString();
            }
        }
    }

    // ── Read render flags ───────────────────────────────────────────────
    struct FRenderFlag { uint16 Flags; uint16 BlendMode; };
    TArray<FRenderFlag> RenderFlags;
    const FM2RenderFlagEntry* RFEntries = nullptr;
    if (Header.nRenderFlags > 0 && SafeRead(M2Base, M2Size, Header.ofsRenderFlags, Header.nRenderFlags, RFEntries))
    {
        RenderFlags.SetNum(Header.nRenderFlags);
        for (uint32 i = 0; i < Header.nRenderFlags; i++)
        {
            RenderFlags[i].Flags     = RFEntries[i].Flags;
            RenderFlags[i].BlendMode = RFEntries[i].BlendMode;
        }
    }

    // ── Read texture lookup table ───────────────────────────────────────
    TArray<uint16> TexLookup;
    const uint16* TexLookupPtr = nullptr;
    if (Header.nTexLookup > 0 && SafeRead(M2Base, M2Size, Header.ofsTexLookup, Header.nTexLookup, TexLookupPtr))
    {
        TexLookup.SetNum(Header.nTexLookup);
        FMemory::Memcpy(TexLookup.GetData(), TexLookupPtr, Header.nTexLookup * sizeof(uint16));
    }

    // Emitter-only effects have no geometry and legitimately have no skin.
    if(Header.nVertices>0)
    {
    // ── Parse skin file ─────────────────────────────────────────────────
    if (SkinData.Num() < static_cast<int32>(sizeof(FM2SkinHeader)))
    {
        UE_LOG(LogM2, Error, TEXT("Skin data too small (%d bytes)"), SkinData.Num());
        return Result;
    }

    const uint8* SkinBase = SkinData.GetData();
    const int32  SkinSize = SkinData.Num();
    const FM2SkinHeader& Skin = *reinterpret_cast<const FM2SkinHeader*>(SkinBase);

    if (Skin.Magic != 0x4E494B53) // 'SKIN' in LE
    {
        UE_LOG(LogM2, Error, TEXT("Bad skin magic: 0x%08X"), Skin.Magic);
        return Result;
    }

    // ── Skin vertex indices (lookup into M2 vertex array) ───────────────
    const uint16* SkinVertexIndices = nullptr;
    if (!SafeRead(SkinBase, SkinSize, Skin.ofsIndices, Skin.nIndices, SkinVertexIndices))
    {
        UE_LOG(LogM2, Error, TEXT("Skin vertex indices out of bounds"));
        return Result;
    }

    // ── Skin triangle indices (index into SkinVertexIndices) ────────────
    const uint16* SkinTriangles = nullptr;
    if (!SafeRead(SkinBase, SkinSize, Skin.ofsTriangles, Skin.nTriangles, SkinTriangles))
    {
        UE_LOG(LogM2, Error, TEXT("Skin triangles out of bounds"));
        return Result;
    }

    // ── Submeshes ───────────────────────────────────────────────────────
    const FM2SkinSubmesh* SkinSubmeshes = nullptr;
    if (!SafeRead(SkinBase, SkinSize, Skin.ofsSubmeshes, Skin.nSubmeshes, SkinSubmeshes))
    {
        UE_LOG(LogM2, Error, TEXT("Skin submeshes out of bounds"));
        return Result;
    }

    // ── Texture units ───────────────────────────────────────────────────
    const FM2SkinTextureUnit* SkinTexUnits = nullptr;
    if (!SafeRead(SkinBase, SkinSize, Skin.ofsTextureUnits, Skin.nTextureUnits, SkinTexUnits))
    {
        UE_LOG(LogM2, Error, TEXT("Skin texture units out of bounds"));
        return Result;
    }

    // ── Build final index buffer ────────────────────────────────────────
    // The skin's triangle indices are indices into SkinVertexIndices[],
    // which are themselves indices into the M2's vertex array.
    // We resolve the double-indirection and emit direct vertex indices.
    Result.Indices.SetNum(Skin.nTriangles);
    for (uint32 i = 0; i < Skin.nTriangles; i++)
    {
        uint16 LocalIdx = SkinTriangles[i];
        if (LocalIdx < Skin.nIndices)
        {
            Result.Indices[i] = SkinVertexIndices[LocalIdx];
        }
        else
        {
            UE_LOG(LogM2, Warning, TEXT("Triangle index %u out of range (max %u)"), LocalIdx, Skin.nIndices);
            Result.Indices[i] = 0;
        }
    }

    // ── Build render passes from texture units ──────────────────────────
    Result.RenderPasses.SetNum(Skin.nTextureUnits);
    for (uint32 i = 0; i < Skin.nTextureUnits; i++)
    {
        const FM2SkinTextureUnit& TU = SkinTexUnits[i];
        FM2RenderPass& Pass = Result.RenderPasses[i];

        Pass.SubmeshIndex = TU.SkinSectionIndex; Pass.ColorIndex=TU.ColorIndex;
        Pass.PriorityPlane=TU.PriorityPlane;
        Pass.MaterialLayer=TU.MaterialLayer;
        // CM2Scene::HitTestGeometry skips material layers and batches with bit 3 set.
        Pass.bGeometryHitTestPass = TU.MaterialLayer == 0 && !(TU.Flags & 8);
        Pass.TextureCount=FMath::Clamp<uint16>(TU.OpCount,1,2);
        const int16* Lookup=nullptr;
        if(SafeRead(M2Base,M2Size,Header.ofsTransLookup,Header.nTransLookup,Lookup) && TU.TransparencyComboIndex<Header.nTransLookup) Pass.AlphaIndex=Lookup[TU.TransparencyComboIndex];
        if(SafeRead(M2Base,M2Size,Header.ofsTexAnimLookup,Header.nTexAnimLookup,Lookup) && TU.TexAnimComboIndex<Header.nTexAnimLookup) Pass.TransformIndex=Lookup[TU.TexAnimComboIndex];
        if(Lookup && uint32(TU.TexAnimComboIndex)+1<Header.nTexAnimLookup) Pass.SecondaryTransformIndex=Lookup[TU.TexAnimComboIndex+1];
        const uint16* Coords=nullptr;
        if(SafeRead(M2Base,M2Size,Header.ofsTexUnits,Header.nTexUnits,Coords))
        {
            if(TU.TexCoordComboIndex<Header.nTexUnits) Pass.TexCoord=Coords[TU.TexCoordComboIndex];
            if(uint32(TU.TexCoordComboIndex)+1<Header.nTexUnits) Pass.SecondaryTexCoord=Coords[TU.TexCoordComboIndex+1];
        }

        // Resolve texture index through the texture lookup table
        if (TU.TextureComboIndex < static_cast<uint16>(TexLookup.Num()))
        {
            Pass.TextureIndex = TexLookup[TU.TextureComboIndex];
            if(TexLookup.IsValidIndex(TU.TextureComboIndex+1)) Pass.SecondaryTextureIndex=TexLookup[TU.TextureComboIndex+1];
        }
        else
        {
            Pass.TextureIndex = TU.TextureComboIndex;
        }

        // Resolve render flags
        if (TU.RenderFlagsIndex < static_cast<uint16>(RenderFlags.Num()))
        {
            Pass.Flags     = RenderFlags[TU.RenderFlagsIndex].Flags;
            Pass.BlendMode = RenderFlags[TU.RenderFlagsIndex].BlendMode;
            const int32 BaseMaterial = int32(TU.RenderFlagsIndex) - int32(TU.MaterialLayer);
            Pass.BaseMaterialBlendMode = RenderFlags.IsValidIndex(BaseMaterial)
                ? RenderFlags[BaseMaterial].BlendMode : Pass.BlendMode;
        }
        // CM2Shared::SubstituteSimpleShaders: flag 8 adds a combiner table
        // after the ordinary 304-byte header. ShaderId then indexes that table.
        Pass.Combiner=Pass.BlendMode==0?0:1;
        const FM2ArrayRaw* ComboHeader=nullptr;const uint16* Combos=nullptr;
        if((Header.GlobalFlags&8) && SafeRead(M2Base,M2Size,304,1,ComboHeader) && ComboHeader->Count<=65536 && SafeRead(M2Base,M2Size,ComboHeader->Offset,ComboHeader->Count,Combos))
        {
            if(TU.ShaderId>=0 && uint32(TU.ShaderId)<ComboHeader->Count && Pass.BlendMode!=0) Pass.Combiner=Combos[TU.ShaderId]&7;
            if(TU.ShaderId>=0 && uint32(TU.ShaderId+1)<ComboHeader->Count) Pass.SecondaryCombiner=Combos[TU.ShaderId+1]&7;
        }
    }

    }

    // ── Parse attachments ────────────────────────────────────────────────
    const FM2AttachmentRaw* RawAttachments = nullptr;
    if (Header.nAttachments > 0 && SafeRead(M2Base, M2Size, Header.ofsAttachments, Header.nAttachments, RawAttachments))
    {
        Result.Attachments.SetNum(Header.nAttachments);
        for (uint32 i = 0; i < Header.nAttachments; i++)
        {
            const FM2AttachmentRaw& Src = RawAttachments[i];
            FM2Attachment& Dst = Result.Attachments[i];
            Dst.Id = Src.Id;
            Dst.Bone = static_cast<int32>(Src.Bone);
            Dst.Position = FVector(Src.Position[0], Src.Position[1], Src.Position[2]);
        }
        UE_LOG(LogM2, Verbose, TEXT("  Parsed %d attachments"), Result.Attachments.Num());
    }

    // ── Parse attachment lookup ─────────────────────────────────────────
    const int16* RawAttachLookup = nullptr;
    if (Header.nAttachmentLookup > 0 && SafeRead(M2Base, M2Size, Header.ofsAttachmentLookup, Header.nAttachmentLookup, RawAttachLookup))
    {
        Result.AttachmentLookup.SetNum(Header.nAttachmentLookup);
        FMemory::Memcpy(Result.AttachmentLookup.GetData(), RawAttachLookup, Header.nAttachmentLookup * sizeof(int16));
    }

    // ── Parse build-12340 particle emitters (476-byte records) ───────────
    const uint32* GlobalDurations=nullptr;
    if(Header.nGlobalSequences<=4096 && SafeRead(M2Base,M2Size,Header.ofsGlobalSequences,Header.nGlobalSequences,GlobalDurations))
        Result.GlobalSequenceDurations.Append(GlobalDurations,Header.nGlobalSequences);
    const FM2LightRaw* RawLights=nullptr;
    int64 LightBudget=4*1024*1024;
    if(Header.nLights<=64 && SafeRead(M2Base,M2Size,Header.ofsLights,Header.nLights,RawLights))
    {
        TSet<int32> LightBones;
        const auto IdentityVector=[](const FVector3f& V){return V;};
        for(uint32 I=0;I<Header.nLights;++I)
        {
            const auto& Raw=RawLights[I]; FM2Light Light; Light.Type=Raw.Type; Light.Bone=Raw.Bone;
            Light.Position=FVector(Raw.Position[0],Raw.Position[1],Raw.Position[2]);
            const auto Scalar=[&](const FM2ParticleTrackRaw& Src,FM2ParticleFloatTrack& Dst){return ReadParticleScalarTrack<float>(M2Base,M2Size,Src,Dst,LightBudget);};
            const bool Valid=Light.Type<=1 && (Light.Bone==-1 || Result.Bones.IsValidIndex(Light.Bone)) && !Light.Position.ContainsNaN()
                && ReadAnimated<FVector3f>(M2Base,M2Size,Raw.AmbientColor,Light.AmbientColor,LightBudget,IdentityVector)
                && Scalar(Raw.AmbientIntensity,Light.AmbientIntensity)
                && ReadAnimated<FVector3f>(M2Base,M2Size,Raw.DiffuseColor,Light.DiffuseColor,LightBudget,IdentityVector)
                && Scalar(Raw.DiffuseIntensity,Light.DiffuseIntensity) && Scalar(Raw.AttenuationStart,Light.AttenuationStart)
                && Scalar(Raw.AttenuationEnd,Light.AttenuationEnd)
                && ReadParticleScalarTrack<uint8>(M2Base,M2Size,Raw.Visibility,Light.Visibility,LightBudget);
            if(!Valid) {UE_LOG(LogM2,Warning,TEXT("Invalid or unsupported authored M2 light %u in %s"),I,*ModelName); continue;}
            Result.Lights.Add(MoveTemp(Light));
            int32 Bone=Raw.Bone;
            for(int32 Depth=0;Result.Bones.IsValidIndex(Bone) && Depth<256 && !LightBones.Contains(Bone);++Depth)
                {LightBones.Add(Bone); Bone=Result.Bones[Bone].ParentBone;}
        }
        if(RawBones && Result.Bones.Num()<=4096 && !LightBones.IsEmpty())
        {
            Result.LightBoneTracks.SetNum(Result.Bones.Num());
            for(int32 Bone:LightBones)
            {
                const auto& Raw=RawBones[Bone]; auto& Tracks=Result.LightBoneTracks[Bone];
                const auto Quat=[&](const FM2LightQuatRaw& Q){return FQuat4f(UnpackQuaternion(Q.X,Q.Y,Q.Z,Q.W).GetNormalized());};
                const bool Valid=ReadAnimated<FVector3f>(M2Base,M2Size,*reinterpret_cast<const FM2ParticleTrackRaw*>(Raw.TransBlock),Tracks.Translation,LightBudget,IdentityVector)
                    && ReadAnimated<FM2LightQuatRaw>(M2Base,M2Size,*reinterpret_cast<const FM2ParticleTrackRaw*>(Raw.RotBlock),Tracks.Rotation,LightBudget,Quat)
                    && ReadAnimated<FVector3f>(M2Base,M2Size,*reinterpret_cast<const FM2ParticleTrackRaw*>(Raw.ScaleBlock),Tracks.Scale,LightBudget,IdentityVector);
                if(!Valid) UE_LOG(LogM2,Warning,TEXT("Invalid or unsupported M2 light bone track %d in %s"),Bone,*ModelName);
            }
        }
    }
    else if(Header.nLights) UE_LOG(LogM2,Warning,TEXT("Invalid M2 light table in %s"),*ModelName);
    const FM2ParticleEmitterRaw* RawParticleEmitters = nullptr;
    int64 ParticleBudget=8*1024*1024;
    const auto Vector=[](const FVector3f& V){return V;};
    const auto Alpha=[](FM2ParticleFloatTrack& Track){for(auto& Sequence:Track.Sequences) for(auto& Value:Sequence.Values) Value=FMath::Clamp(Value/32767.f,0.f,1.f);};
    const FM2ColorRaw* Colors=nullptr;
    if(Header.nColors<=256 && SafeRead(M2Base,M2Size,Header.ofsColors,Header.nColors,Colors))
    {
        Result.Colors.SetNum(Header.nColors);
        for(uint32 I=0;I<Header.nColors;++I) {ReadAnimated<FVector3f>(M2Base,M2Size,Colors[I].Color,Result.Colors[I].Color,ParticleBudget,Vector); ReadParticleScalarTrack<int16>(M2Base,M2Size,Colors[I].Alpha,Result.Colors[I].Alpha,ParticleBudget); Alpha(Result.Colors[I].Alpha);}
    }
    const FM2ParticleTrackRaw* Weights=nullptr;
    if(Header.nTransparency<=256 && SafeRead(M2Base,M2Size,Header.ofsTransparency,Header.nTransparency,Weights))
    {
        Result.TextureWeights.SetNum(Header.nTransparency);
        for(uint32 I=0;I<Header.nTransparency;++I) {ReadParticleScalarTrack<int16>(M2Base,M2Size,Weights[I],Result.TextureWeights[I],ParticleBudget); Alpha(Result.TextureWeights[I]);}
    }
    const FM2TransformRaw* Transforms=nullptr;
    if(Header.nTexAnims<=256 && SafeRead(M2Base,M2Size,Header.ofsTexAnims,Header.nTexAnims,Transforms))
    {
        Result.TextureTransforms.SetNum(Header.nTexAnims);
        for(uint32 I=0;I<Header.nTexAnims;++I)
        {
            auto& D=Result.TextureTransforms[I]; const auto& R=Transforms[I];
            ReadAnimated<FVector3f>(M2Base,M2Size,R.Translation,D.Translation,ParticleBudget,Vector); ReadAnimated<FVector3f>(M2Base,M2Size,R.Scale,D.Scale,ParticleBudget,Vector);
            ReadAnimated<FQuat4f>(M2Base,M2Size,R.Rotation,D.Rotation,ParticleBudget,[](const FQuat4f& Q){return Q.GetNormalized();});
        }
    }
    const FM2RibbonRaw* Ribbons=nullptr;
    if(Header.nRibbonEmitters<=64 && SafeRead(M2Base,M2Size,Header.ofsRibbonEmitters,Header.nRibbonEmitters,Ribbons))
    {
        for(uint32 I=0;I<Header.nRibbonEmitters;++I)
        {
            const auto& R=Ribbons[I]; const uint16 *Textures=nullptr,*Materials=nullptr;
            if(!R.Textures.Count || !R.Materials.Count || !SafeRead(M2Base,M2Size,R.Textures.Offset,R.Textures.Count,Textures) || !SafeRead(M2Base,M2Size,R.Materials.Offset,R.Materials.Count,Materials)) continue;
            FM2Ribbon D; D.Bone=R.Bone; D.Texture=Textures[0]; D.Position=FVector(R.Position[0],R.Position[1],R.Position[2]);
            if(Materials[0]<RenderFlags.Num()) D.BlendMode=RenderFlags[Materials[0]].BlendMode;
            if(!FMath::IsFinite(R.EdgesPerSecond) || !FMath::IsFinite(R.EdgeLifetime) || D.Position.ContainsNaN()) continue;
            D.EdgesPerSecond=FMath::Clamp(R.EdgesPerSecond,1.f,120.f); D.EdgeLifetime=FMath::Clamp(R.EdgeLifetime,.01f,10.f); D.Gravity=FMath::IsFinite(R.Gravity)?R.Gravity:0; D.Rows=R.Rows; D.Cols=R.Cols;
            ReadAnimated<FVector3f>(M2Base,M2Size,R.Color,D.Color,ParticleBudget,Vector);
            ReadParticleScalarTrack<int16>(M2Base,M2Size,R.Alpha,D.Alpha,ParticleBudget); Alpha(D.Alpha);
            ReadParticleScalarTrack<float>(M2Base,M2Size,R.Above,D.Above,ParticleBudget); ReadParticleScalarTrack<float>(M2Base,M2Size,R.Below,D.Below,ParticleBudget);
            ReadParticleScalarTrack<uint16>(M2Base,M2Size,R.Slot,D.Slot,ParticleBudget); ReadParticleScalarTrack<uint8>(M2Base,M2Size,R.Visibility,D.Visibility,ParticleBudget);
            Result.Ribbons.Add(MoveTemp(D));
        }
    }
    if (Header.Version==264 && Header.nParticleEmitters>0 && Header.nParticleEmitters<=256 && SafeRead(M2Base, M2Size, Header.ofsParticleEmitters, Header.nParticleEmitters, RawParticleEmitters))
    {
        Result.ParticleEmitters.SetNum(Header.nParticleEmitters);
        for (uint32 i = 0; i < Header.nParticleEmitters; i++)
        {
            const FM2ParticleEmitterRaw& Src = RawParticleEmitters[i];
            FM2ParticleEmitter& Dst = Result.ParticleEmitters[i];

            Dst.Id = Src.Id;
            Dst.Flags = Src.Flags;
            Dst.Position = FVector(Src.Position[0], Src.Position[1], Src.Position[2]);
            Dst.Bone = Src.Bone;
            Dst.Texture = Src.Texture;
            Dst.BlendMode=Src.BlendMode; Dst.BlendingType=FString::FromInt(Src.BlendMode);
            Dst.EmitterType = Src.EmitterType;
            Dst.Rows=Src.Rows; Dst.Cols=Src.Cols; Dst.Priority=Src.Priority; Dst.ColorIndex=Src.ColorIndex;
            const auto Track=[&](const FM2ParticleTrackRaw& From,FM2ParticleFloatTrack& To){ReadParticleScalarTrack<float>(M2Base,M2Size,From,To,ParticleBudget);};
            Track(Src.Speed,Dst.SpeedTrack); Track(Src.Variation,Dst.VariationTrack); Track(Src.Latitude,Dst.LatitudeTrack); Track(Src.Longitude,Dst.LongitudeTrack);
            Track(Src.Gravity,Dst.GravityTrack); Track(Src.Life,Dst.LifeTrack); Track(Src.Rate,Dst.RateTrack); Track(Src.Width,Dst.WidthTrack); Track(Src.Length,Dst.LengthTrack); Track(Src.ZSource,Dst.ZSourceTrack);
            ReadParticleScalarTrack<uint8>(M2Base,M2Size,Src.Visibility,Dst.VisibilityTrack,ParticleBudget);
            ReadParticleCurve<FVector3f>(M2Base,M2Size,Src.Color,Dst.ColorCurve,ParticleBudget,[](const FVector3f& V){return V/255.f;});
            ReadParticleCurve<int16>(M2Base,M2Size,Src.Alpha,Dst.AlphaCurve,ParticleBudget,[](int16 V){return FMath::Clamp(float(V)/32767.f,0.f,1.f);});
            ReadParticleCurve<FVector2f>(M2Base,M2Size,Src.Scale,Dst.ScaleCurve,ParticleBudget,[](const FVector2f& V){return V;});
            ReadParticleCurve<uint16>(M2Base,M2Size,Src.HeadCell,Dst.HeadCellCurve,ParticleBudget,[](uint16 V){return float(V);});
            ReadParticleCurve<uint16>(M2Base,M2Size,Src.TailCell,Dst.TailCellCurve,ParticleBudget,[](uint16 V){return float(V);});
            const auto Finite=[](float V){return FMath::IsFinite(V)?V:0.f;};
            Dst.ScaleVariance=FVector2f(Finite(Src.ScaleVariation[0]),Finite(Src.ScaleVariation[1])); Dst.Wind=FVector3f(Finite(Src.Wind[0]),Finite(Src.Wind[1]),Finite(Src.Wind[2]));
            Dst.LifeVariation=Finite(Src.LifeVariation); Dst.RateVariation=Finite(Src.RateVariation); Dst.Drag=Finite(Src.Drag);
            Dst.InitialSpin=Finite(Src.InitialSpin); Dst.InitialSpinVariation=Finite(Src.InitialSpinVariation); Dst.Spin=Finite(Src.Spin); Dst.SpinVariation=Finite(Src.SpinVariation); Dst.TailLengthUnits=Finite(Src.TailLength);
            // Keep the old approximation's public fields derived from authored
            // values until the general particle renderer replaces that path.
            const auto Color=[&](float Age,uint32* Out){const auto V=Dst.ColorCurve.Sample(Age,FVector3f(1)); Out[0]=FMath::Clamp(FMath::RoundToInt(V.X*255),0,255); Out[1]=FMath::Clamp(FMath::RoundToInt(V.Y*255),0,255); Out[2]=FMath::Clamp(FMath::RoundToInt(V.Z*255),0,255);};
            Color(0,Dst.ColorStart); Color(.5f,Dst.ColorMiddle); Color(1,Dst.ColorEnd);
            Dst.AlphaStart=FMath::RoundToInt(Dst.AlphaCurve.Sample(0,1.f)*255); Dst.AlphaMiddle=FMath::RoundToInt(Dst.AlphaCurve.Sample(.5f,1.f)*255); Dst.AlphaEnd=FMath::RoundToInt(Dst.AlphaCurve.Sample(1,1.f)*255);
            Dst.ScaleStart=Dst.ScaleCurve.Sample(0,FVector2f(1)).X; Dst.ScaleMiddle=Dst.ScaleCurve.Sample(.5f,FVector2f(1)).X; Dst.ScaleEnd=Dst.ScaleCurve.Sample(1,FVector2f(1)).X; Dst.ScaleVariation=Dst.ScaleVariance.X;
            Dst.HeadLifeStart=Dst.HeadLifeEnd=Dst.LifeTrack.Sample(0,0,Result.GlobalSequenceDurations,1)*1000;
            Dst.TailLifeStart=Dst.TailLifeEnd=Dst.HeadLifeStart; Dst.MiddleTime=.5f;
            Dst.EmissionRate=Dst.RateTrack.Sample(0,0,Result.GlobalSequenceDurations); Dst.EmissionAreaWidth=Dst.WidthTrack.Sample(0,0,Result.GlobalSequenceDurations); Dst.EmissionAreaLength=Dst.LengthTrack.Sample(0,0,Result.GlobalSequenceDurations); Dst.Gravity=Dst.GravityTrack.Sample(0,0,Result.GlobalSequenceDurations);
        }
        UE_LOG(LogM2, Verbose, TEXT("  Parsed %d particle emitters"), Result.ParticleEmitters.Num());
    }

    // ── Parse submeshes from skin file ──────────────────────────────────
    if (SkinData.Num() >= static_cast<int32>(sizeof(FM2SkinHeader)))
    {
        const FM2SkinHeader* SkinHeader = reinterpret_cast<const FM2SkinHeader*>(SkinData.GetData());
        Result.bHasAuthoredEmptySkin = Header.Version == 264 && Header.nViews == 1 && Header.nVertices == 0 &&
            SkinHeader->Magic == 0x4E494B53 && SkinHeader->nIndices == 0 && SkinHeader->nTriangles == 0 &&
            SkinHeader->nProperties == 0 && SkinHeader->nSubmeshes == 0 && SkinHeader->nTextureUnits == 0;
        const FM2SkinSubmesh* RawSubmeshes = nullptr;
        if (SkinHeader->nSubmeshes > 0 && SafeRead(SkinData.GetData(), SkinData.Num(), SkinHeader->ofsSubmeshes, SkinHeader->nSubmeshes, RawSubmeshes))
        {
            Result.Submeshes.SetNum(SkinHeader->nSubmeshes);
            for (uint32 i = 0; i < SkinHeader->nSubmeshes; i++)
            {
                const FM2SkinSubmesh& Src = RawSubmeshes[i];
                FM2Submesh& Dst = Result.Submeshes[i];
                Dst.Id = Src.ID;
                Dst.StartVertex = Src.StartVertex;
                Dst.NumVertices = Src.nVertices;
                Dst.StartTriangle = Src.StartTriangle;
                Dst.NumTriangles = Src.nTriangles;
                Dst.CenterMass = FVector(Src.CenterMass[0], Src.CenterMass[1], Src.CenterMass[2]);
                Dst.Radius = Src.Radius;
                Dst.SortCenter = FVector(Src.CenterBoundingBox[0], Src.CenterBoundingBox[1], Src.CenterBoundingBox[2]);
                Dst.SortCenterBone = Src.RootBone;
            }
            UE_LOG(LogM2, Verbose, TEXT("  Parsed %d submeshes from skin"), Result.Submeshes.Num());
        }
    }

    Result.HeaderFlags = Header.GlobalFlags;
    Result.bIsValid = true;
    UE_LOG(LogM2, Verbose, TEXT("M2 '%s' parsed: %d verts, %d indices, %d passes, %d textures, %d attachments, %d submeshes, %d particle emitters"),
        *ModelName, Result.Vertices.Num(), Result.Indices.Num(),
        Result.RenderPasses.Num(), Result.TexturePaths.Num(),
        Result.Attachments.Num(), Result.Submeshes.Num(), Result.ParticleEmitters.Num());
    return Result;
}
