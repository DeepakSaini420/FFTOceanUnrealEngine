//// Fill out your copyright notice in the Description page of Project Settings.
//
//
#include "OceanComputeDispatcher.h"
#include "GlobalShader.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderTargetPool.h"
#include "RHICommandList.h"
#include "RHIStaticStates.h"
#include "Engine/TextureRenderTarget2D.h"
#include "ShaderParameterStruct.h"

IMPLEMENT_GLOBAL_SHADER(FBasicWaveCST, "/OceanShader/OceanCompute - Copy.usf", "MainCS", SF_Compute);

IMPLEMENT_GLOBAL_SHADER(FOceanEvolutionCS, "/OceanShader/OceanEvolutionJONSWA{.usf", "MainCS", SF_Compute);

IMPLEMENT_GLOBAL_SHADER(FOceanBitReverseCS, "/OceanShader/OceanFFT.usf", "BitReverseCS", SF_Compute);

IMPLEMENT_GLOBAL_SHADER(FOceanButterflyCS, "/OceanShader/OceanFFT.usf", "ButterflyCS", SF_Compute);

IMPLEMENT_GLOBAL_SHADER(FOceanPackCS, "/OceanShader/OceanPack.usf", "MainCS", SF_Compute);

IMPLEMENT_GLOBAL_SHADER(FOceanMipCS, "/OceanShader/OceanMips.usf", "DownsampleCS", SF_Compute);

IMPLEMENT_GLOBAL_SHADER(FOceanFoamCS, "/OceanShader/OceanFoam.usf", "MainCS", SF_Compute);



namespace OceanCompute
{
    // -----------------------------------------------------------------------
    // Per-cascade settings, captured on the game thread
    // -----------------------------------------------------------------------
    struct FSettings
    {
        FIntPoint GridSize = FIntPoint(256, 256);
        float     PatchSize = 100.0f;
        float     Time = 0.0f;
        float     HeightScale = 1.0f;
        float     Choppiness = 1.0f;
        float     Depth = 1000.0f;
        float     ShortWaveLength = 0.0f;
        float     KLow = 0.0f;
        float     KHigh = 1.0e9f;
        float     WindDirectionality = 1.0f;
        float     FoamDecayRate = 4.0f;
        float     JacobianThreshold = 0.3f;
        float     FoamMultiplier = 4.0f;
        float     DeltaTime = 0.0f;
        uint32    Seed = 0;

        FVector4f WindParams = FVector4f(0.0f, 1.0f, 1.0f, 10.0f);   // Hs, wp, gamma, sPeak
        FVector2f WindDirection = FVector2f(1.0f, 0.0f);
        FVector4f SwellParams = FVector4f(0.0f, 1.0f, 1.0f, 50.0f);
        FVector2f SwellDirection = FVector2f(1.0f, 0.0f);
    };

    struct FCascadeFrame
    {
        FSettings Settings;
        FTextureRenderTargetResource* Output = nullptr;   // displacement
        FTextureRenderTargetResource* DerivativeOutput = nullptr;   // derivatives
        FTextureRenderTargetResource* MomentOuptut = nullptr;
    };

    // -----------------------------------------------------------------------
    // Helpers
    // -----------------------------------------------------------------------
    static FIntVector GroupCount(const FIntPoint& GridSize)
    {
        return FComputeShaderUtils::GetGroupCount(GridSize, 8);
    }

    static FRDGTextureDesc SpectrumDesc(const FIntPoint& GridSize)
    {
        return FRDGTextureDesc::Create2D(GridSize, PF_G32R32F, FClearValueBinding::Black,
            TexCreate_ShaderResource | TexCreate_UAV);
    }

    static int32 NumMipsFor(const FIntPoint& GridSize) {
        return FMath::FloorLog2(GridSize.X) + 1;
    }

    static FRDGTextureDesc PackedDesc(const FIntPoint& GridSize, int32 NumMips = 1)
    {
        return FRDGTextureDesc::Create2D(GridSize, PF_FloatRGBA, FClearValueBinding::Black,
            TexCreate_ShaderResource | TexCreate_UAV, NumMips);
    }

    static FRDGTextureDesc FoamDesc(const FIntPoint& GridSize)
    {
        return FRDGTextureDesc::Create2D(GridSize, PF_R16F, FClearValueBinding::Black,
            TexCreate_ShaderResource | TexCreate_UAV);
    }

    static void AddGeneratedMips(FRDGBuilder& GraphBuilder, FRDGTextureRef Texture) {
        const int32 NumMips = Texture->Desc.NumMips;
        const FIntPoint Size = Texture->Desc.Extent;

        TShaderMapRef<FOceanMipCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));

        for (int32 Mip = 1; Mip < NumMips; ++Mip) {
            const FIntPoint DestSize(FMath::Max(Size.X >> Mip, 1), FMath::Max(Size.Y >> Mip, 1));

            auto* Params = GraphBuilder.AllocParameters<FOceanMipCS::FParameters>();

            Params->DestSize = DestSize;
            Params->SourceMip = GraphBuilder.CreateSRV(FRDGTextureSRVDesc::CreateForMipLevel(Texture, Mip - 1));
            Params->DestMip = GraphBuilder.CreateUAV(FRDGTextureUAVDesc(Texture, Mip));

            FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Ocean Mip:%d", Mip), Shader, Params, GroupCount(DestSize));
        }
    }

    static void CopyWithMips(FRDGBuilder& GraphBuilder, FRDGTextureRef Source, FRDGTextureRef Dest) {
        FRHICopyTextureInfo CopyInfo;
        CopyInfo.NumMips = FMath::Min<uint32>(Source->Desc.NumMips, Dest->Desc.NumMips);
        AddCopyTexturePass(GraphBuilder, Source, Dest, CopyInfo);
    }

    static FRDGTextureRef RegisterTarget(FRDGBuilder& GraphBuilder,
        FTextureRenderTargetResource* Resource,
        const TCHAR* Name)
    {
        return GraphBuilder.RegisterExternalTexture(
            CreateRenderTarget(Resource->GetTextureRHI(), Name));
    }

    static FVector2f AngleToDirection(float Degrees)
    {
        const float Radians = FMath::DegreesToRadians(Degrees);
        return FVector2f(FMath::Cos(Radians), FMath::Sin(Radians));
    }

    // DNV-RP-C205 recommendation: gamma from Hs and Tp
    static float AutoGamma(float Hs, float Tp)
    {
        if (Hs <= 0.0f)
        {
            return 1.0f;
        }

        const float R = Tp / FMath::Sqrt(Hs);
        if (R <= 3.6f) return 5.0f;
        if (R <= 5.0f) return FMath::Exp(5.75f - 1.15f * R);
        return 1.0f;
    }

    // Wavenumber where cascade i hands over to cascade i+1
    static float BandBoundary(float CutoffFactor, float NextPatchSize)
    {
        return CutoffFactor * UE_TWO_PI / NextPatchSize;
    }

    // -----------------------------------------------------------------------
    // Passes
    // -----------------------------------------------------------------------
    static void AddNoisePass(FRDGBuilder& GraphBuilder, const FSettings& S, FRDGTextureRef Output)
    {
        auto* Params = GraphBuilder.AllocParameters<FBasicWaveCST::FParameters>();
        Params->GridSize = S.GridSize;
        Params->Seed = S.Seed;
        Params->OutputSpectrum = GraphBuilder.CreateUAV(Output);

        TShaderMapRef<FBasicWaveCST> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Ocean Noise"),
            Shader, Params, GroupCount(S.GridSize));
    }

    static void AddEvolutionPass(FRDGBuilder& GraphBuilder, const FSettings& S,
        FRDGTextureRef InitialSpectrum,
        FRDGTextureRef OutputSpectrum,
        FRDGTextureRef OutputSlopeSpectrum,
        FRDGTextureRef OutputDisplacementSpectrum,
        FRDGTextureRef OutputDerivativeSpectrum)
    {
        auto* Params = GraphBuilder.AllocParameters<FOceanEvolutionCS::FParameters>();
        Params->GridSize = S.GridSize;
        Params->PatchSize = S.PatchSize;
        Params->Time = S.Time;
        Params->Depth = S.Depth;
        Params->ShortWaveLength = S.ShortWaveLength;
        Params->KLow = S.KLow;
        Params->KHigh = S.KHigh;
        Params->WindParams = S.WindParams;
        Params->WindDirection = S.WindDirection;
        Params->SwellParams = S.SwellParams;
        Params->SwellDirection = S.SwellDirection;
        Params->WindDirectionality = S.WindDirectionality;
        Params->InitialSpectrum = InitialSpectrum;
        Params->OutputSpectrum = GraphBuilder.CreateUAV(OutputSpectrum);
        Params->OutputSlopeSpectrum = GraphBuilder.CreateUAV(OutputSlopeSpectrum);
        Params->OutputDisplacementSpectrum = GraphBuilder.CreateUAV(OutputDisplacementSpectrum);
        Params->OutputDerivativeSpectrum = GraphBuilder.CreateUAV(OutputDerivativeSpectrum);

        TShaderMapRef<FOceanEvolutionCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Ocean Evolution"),
            Shader, Params, GroupCount(S.GridSize));
    }

    static void AddFoamPass(FRDGBuilder& GraphBuilder, const FSettings& S,
        FRDGTextureRef HeightSpatial, FRDGTextureRef DerivativeSpatial,
        FRDGTextureRef PrevFoam, FRDGTextureRef OutputFoam)
    {
        auto* Params = GraphBuilder.AllocParameters<FOceanFoamCS::FParameters>();
        Params->GridSize = S.GridSize;
        Params->Scale = S.HeightScale;
        Params->Choppiness = S.Choppiness;
        Params->DeltaTime = S.DeltaTime;
        Params->FoamDecayRate = S.FoamDecayRate;
        Params->JacobianThreshold = S.JacobianThreshold;
        Params->FoamMultiplier = S.FoamMultiplier;
        Params->HeightTexture = HeightSpatial;
        Params->DerivativeTexture = DerivativeSpatial;
        Params->PrevFoam = PrevFoam;

        Params->OutputFoam = GraphBuilder.CreateUAV(OutputFoam);

        TShaderMapRef<FOceanFoamCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Ocean Foam"),
            Shader, Params, GroupCount(S.GridSize));
    }

    template <typename TShaderClass>
    static void AddFFTPass(FRDGBuilder& GraphBuilder, const FIntPoint& GridSize,
        int32 Axis, int32 Stage, FRDGTextureRef Input, FRDGTextureRef Output)
    {
        auto* Params = GraphBuilder.AllocParameters<FOceanFFTParameters>();
        Params->GridSize = GridSize;
        Params->Axis = Axis;
        Params->Stage = Stage;
        Params->InputSpectrum = Input;
        Params->OutputSpectrum = GraphBuilder.CreateUAV(Output);

        TShaderMapRef<TShaderClass> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(GraphBuilder,
            RDG_EVENT_NAME("Ocean FFT Axis%d Stage%d", Axis, Stage),
            Shader, Params, GroupCount(GridSize));
    }

    // Full 2D inverse FFT (rows, then columns). Returns the spatial-domain texture.
    static FRDGTextureRef AddInverseFFT(FRDGBuilder& GraphBuilder, const FSettings& S,
        FRDGTextureRef Spectrum)
    {
        const FRDGTextureDesc Desc = SpectrumDesc(S.GridSize);
        FRDGTextureRef Ping = GraphBuilder.CreateTexture(Desc, TEXT("Ocean.FFT.Ping"));
        FRDGTextureRef Pong = GraphBuilder.CreateTexture(Desc, TEXT("Ocean.FFT.Pong"));

        const int32 NumStages = FMath::FloorLog2(S.GridSize.X);

        FRDGTextureRef Current = Spectrum;

        for (int32 Axis = 0; Axis < 2; ++Axis)
        {
            FRDGTextureRef Target = (Current == Ping) ? Pong : Ping;
            AddFFTPass<FOceanBitReverseCS>(GraphBuilder, S.GridSize, Axis, 0, Current, Target);
            Current = Target;

            for (int32 Stage = 0; Stage < NumStages; ++Stage)
            {
                Target = (Current == Ping) ? Pong : Ping;
                AddFFTPass<FOceanButterflyCS>(GraphBuilder, S.GridSize, Axis, Stage, Current, Target);
                Current = Target;
            }
        }

        return Current;
    }

    static void AddPackPass(FRDGBuilder& GraphBuilder, const FSettings& S,
        FRDGTextureRef HeightSpatial,
        FRDGTextureRef SlopeSpatial,
        FRDGTextureRef DisplacementSpatial,
        FRDGTextureRef DerivativeSpatial,
        FRDGTextureRef OutputDisplacement,
        FRDGTextureRef OutputDerivatives,
        FRDGTextureRef OutputMoments,
        FRDGTextureRef FoamTex)
    {
        auto* Params = GraphBuilder.AllocParameters<FOceanPackCS::FParameters>();
        Params->GridSize = S.GridSize;
        Params->Scale = S.HeightScale;
        Params->Choppiness = S.Choppiness;
        Params->FoamDecayRate = S.FoamDecayRate;
        Params->FoamMultiplier = S.FoamMultiplier;
        Params->JacobianThreshold = S.JacobianThreshold;
        Params->HeightTexture = HeightSpatial;
        Params->SlopeTexture = SlopeSpatial;
        Params->DisplacementTexture = DisplacementSpatial;
        Params->DerivativeTexture = DerivativeSpatial;
        Params->FoamTexture = FoamTex;
        Params->OutputDisplacement = GraphBuilder.CreateUAV(OutputDisplacement);
        Params->OutputDerivatives = GraphBuilder.CreateUAV(OutputDerivatives);
        Params->OutputMoments = GraphBuilder.CreateUAV(OutputMoments);

        TShaderMapRef<FOceanPackCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Ocean Pack"),
            Shader, Params, GroupCount(S.GridSize));
    }

    // -----------------------------------------------------------------------
    // Game thread -> render thread
    // -----------------------------------------------------------------------
    static FSettings MakeCascadeSettings(const AOceanComputeDispatcher& Actor, int32 Index, float Time)
    {
        const FOceanCascade& Cascade = Actor.Cascades[Index];
        const int32 LastIndex = Actor.Cascades.Num() - 1;

        FSettings S;
        S.GridSize = FIntPoint(Cascade.RenderTarget->SizeX, Cascade.RenderTarget->SizeY);
        S.PatchSize = Cascade.PatchSize;
        S.Time = Time;
        S.HeightScale = Actor.HeightScale;
        S.Choppiness = Actor.Chopiness;
        S.Depth = FMath::Max(Actor.Depth, 0.5f);
        S.ShortWaveLength = (Actor.ShortWaveCutoff > 0.0f) ? Actor.ShortWaveCutoff / UE_TWO_PI : 0.0f;
        S.WindDirectionality = Actor.WindDirectionality;
        S.FoamDecayRate = Actor.FoamDecayRate;
        S.FoamMultiplier = Actor.FoamMultiplier;
        S.JacobianThreshold = Actor.JacobianThreshold;

        // Band limits: every wave belongs to exactly one cascade
        S.KLow = (Index == 0) ? 0.0f
            : BandBoundary(Actor.CascadeCutoffFactor, Cascade.PatchSize);
        S.KHigh = (Index == LastIndex) ? 1.0e9f
            : BandBoundary(Actor.CascadeCutoffFactor, Actor.Cascades[Index + 1].PatchSize);

        // Different noise per cascade, reproducible per scenario
        S.Seed = uint32(Actor.RandomSeed) * 7919u + uint32(Index) * 104729u;

        S.WindParams = FVector4f(
            FMath::Max(Actor.EffectiveWindHs, 0.0f),
            UE_TWO_PI / FMath::Max(Actor.EffectiveWindTp, 1.0f),
            FMath::Max(Actor.EffectiveWindGamma, 1.0f),
            Actor.EffectiveWindSpread);
        S.WindDirection = AngleToDirection(Actor.WindAngle);

        S.SwellParams = FVector4f(
            FMath::Max(Actor.SwellHs, 0.0f),
            UE_TWO_PI / FMath::Max(Actor.SwellTp, 1.0f),
            FMath::Max(Actor.SwellGamma, 1.0f),
            Actor.SwellSpreadPeak);
        S.SwellDirection = AngleToDirection(Actor.SwellAngle);

        return S;
    }
}




// Sets default values
AOceanComputeDispatcher::AOceanComputeDispatcher()
{
 	// Set this actor to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
	PrimaryActorTick.bCanEverTick = true;

    for (const float Size : { 1000.0f, 240.0f, 57.0f, 13.7f })
    {
        FOceanCascade& Cascade = Cascades.AddDefaulted_GetRef();
        Cascade.PatchSize = Size;
    }

}

void AOceanComputeDispatcher::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    ReleaseRenderState();
    Super::EndPlay(EndPlayReason);
}

void AOceanComputeDispatcher::OnConstruction(const FTransform& Transform)
{
    Super::OnConstruction(Transform);
    ResolveSeaState();
}

#if WITH_EDITOR
void AOceanComputeDispatcher::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
    Super::PostEditChangeProperty(PropertyChangedEvent);
    ResolveSeaState();
}
#endif

void AOceanComputeDispatcher::ReleaseRenderState()
{
    bSpectrumReady = false;

    if (!RenderState)
    {
        return;
    }

    // Pooled render targets must be released on the render thread
    ENQUEUE_RENDER_COMMAND(OceanReleaseState)(
        [State = MoveTemp(RenderState)](FRHICommandListImmediate&) mutable
        {
            State.Reset();
        });
}

bool AOceanComputeDispatcher::ValidateVariables() const
{
    if (Cascades.Num() == 0)
    {
        UE_LOG(LogTemp, Error, TEXT("Ocean: no cascades configured."));
        return false;
    }

    if (Cascades.Num() > 4)
    {
        UE_LOG(LogTemp, Warning, TEXT("Ocean: %d cascades, but the material only samples 4."), Cascades.Num());
    }

    for (int32 i = 0; i < Cascades.Num(); ++i)
    {
        const FOceanCascade& Cascade = Cascades[i];

        if (!Cascade.RenderTarget || !Cascade.DerivativeTarget)
        {
            UE_LOG(LogTemp, Error, TEXT("Ocean: cascade %d needs both RenderTarget and DerivativeTarget."), i);
            return false;
        }

        const int32 Size = Cascade.RenderTarget->SizeX;

        if (Size != Cascade.RenderTarget->SizeY || !FMath::IsPowerOfTwo(Size))
        {
            UE_LOG(LogTemp, Error, TEXT("Ocean: cascade %d render target must be square and power-of-two."), i);
            return false;
        }

        if (Cascade.DerivativeTarget->SizeX != Size || Cascade.DerivativeTarget->SizeY != Size)
        {
            UE_LOG(LogTemp, Error, TEXT("Ocean: cascade %d derivative target must match its render target size."), i);
            return false;
        }

        for (const UTextureRenderTarget2D* Target : { Cascade.RenderTarget.Get(), Cascade.DerivativeTarget.Get(), Cascade.MomentTarget.Get() }) {
            if (Target->SizeX != Size || Target->SizeY != Size || Target->GetFormat() != PF_FloatRGBA) {
                UE_LOG(LogTemp, Error, TEXT("Ocean: Cascade %d targets must all be RGBA16f and the same size."), i);
                return false;
            }

            if (!Target->bAutoGenerateMips) {
                UE_LOG(LogTemp, Warning, TEXT("Ocean: Cascade:%d targets %s hs no mips(enable Auto Generate Mips). Distance Filtering will be off"), i, *Target->GetName());

            }
        }

        if (Cascade.RenderTarget->GetFormat() != PF_FloatRGBA ||
            Cascade.DerivativeTarget->GetFormat() != PF_FloatRGBA)
        {
            UE_LOG(LogTemp, Error, TEXT("Ocean: cascade %d targets must both use RGBA16f."), i);
            return false;
        }

        if (i > 0 && Cascade.PatchSize >= Cascades[i - 1].PatchSize)
        {
            UE_LOG(LogTemp, Error, TEXT("Ocean: cascades must be ordered from largest to smallest patch size."));
            return false;
        }

        // The cascade must be able to resolve waves up to its band limit
        if (i + 1 < Cascades.Num())
        {
            const float Boundary = OceanCompute::BandBoundary(CascadeCutoffFactor, Cascades[i + 1].PatchSize);
            const float Nyquist = UE_PI * Size / Cascade.PatchSize;

            if (Boundary >= Nyquist)
            {
                UE_LOG(LogTemp, Warning,
                    TEXT("Ocean: cascade %d (%.1f m, %d px) cannot resolve up to its band limit. Raise its resolution or make the next patch larger."),
                    i, Cascade.PatchSize, Size);
            }
        }
    }

    // The longest waves live in cascade 0
    const float LargestPatch = Cascades[0].PatchSize;
    const float WindLength = 9.81f * FMath::Square(EffectiveWindTp) / UE_TWO_PI;
    const float SwellLength = 9.81f * FMath::Square(SwellTp) / UE_TWO_PI;

    if (EffectiveWindHs > 0.0f && WindLength > LargestPatch / 3.0f)
    {
        UE_LOG(LogTemp, Warning,
            TEXT("Ocean: wind-sea peak wavelength %.0f m is too long for cascade 0 (%.0f m). Want >= %.0f m."),
            WindLength, LargestPatch, WindLength * 4.0f);
    }

    if (SwellHs > 0.0f && SwellLength > LargestPatch / 3.0f)
    {
        UE_LOG(LogTemp, Warning,
            TEXT("Ocean: swell peak wavelength %.0f m is too long for cascade 0 (%.0f m). Want >= %.0f m."),
            SwellLength, LargestPatch, SwellLength * 4.0f);
    }

    return true;


}


void AOceanComputeDispatcher::ResolveSeaState() {
    constexpr float G = 9.81f;

    if (bUseWindAndFetch)
    {
        const float U = FMath::Max(WindSpeed, 0.5f);
        const float F = FMath::Max(FetchKm, 0.1f) * 1000.0f;

        // JONSWAP fetch-limited growth, capped at a fully developed sea
        float Wp = 22.0f * FMath::Pow(G * G / (U * F), 1.0f / 3.0f);
        Wp = FMath::Max(Wp, 0.877f * G / U);

        const float Alpha = FMath::Max(0.076f * FMath::Pow(U * U / (F * G), 0.22f), 0.0081f);

        EffectiveWindHs = 4.0f * G * FMath::Sqrt(Alpha / 5.0f) / (Wp * Wp);
        EffectiveWindTp = UE_TWO_PI / Wp;
        EffectiveWindSpread = FMath::Clamp(11.5f * FMath::Pow(U * Wp / G, -2.5f), 1.0f, 60.0f);
    }
    else
    {
        EffectiveWindHs = FMath::Max(WindHs, 0.0f);
        EffectiveWindTp = FMath::Max(WindTp, 1.0f);
        EffectiveWindSpread = FMath::Max(WindSpreadPeak, 1.0f);
    }

    EffectiveWindGamma = bAutoWindGamma
        ? OceanCompute::AutoGamma(EffectiveWindHs, EffectiveWindTp)
        : FMath::Max(WindGamma, 1.0f);

}

void AOceanComputeDispatcher::RegenrateSpectrum()
{
    ReleaseRenderState();
    ResolveSeaState();

    if (!ValidateVariables())
    {
        return;
    }

    TSharedPtr<FOceanRenderState, ESPMode::ThreadSafe> NewState =
        MakeShared<FOceanRenderState, ESPMode::ThreadSafe>();
    NewState->Noise.SetNum(Cascades.Num());
    NewState->Foam.SetNum(Cascades.Num());

    TArray<OceanCompute::FSettings> AllSettings;
    for (int32 i = 0; i < Cascades.Num(); ++i)
    {
        AllSettings.Add(OceanCompute::MakeCascadeSettings(*this, i, 0.0f));
    }

    ENQUEUE_RENDER_COMMAND(OceanNoise)(
        [NewState, AllSettings](FRHICommandListImmediate& RHICmdList)
        {
            FRDGBuilder GraphBuilder(RHICmdList);

            for (int32 i = 0; i < AllSettings.Num(); ++i)
            {
                const OceanCompute::FSettings& S = AllSettings[i];

                FRDGTextureRef Noise = GraphBuilder.CreateTexture(
                    OceanCompute::SpectrumDesc(S.GridSize), TEXT("Ocean.Noise"));

                OceanCompute::AddNoisePass(GraphBuilder, S, Noise);

                // Keep the noise alive across frames
                GraphBuilder.QueueTextureExtraction(Noise, &NewState->Noise[i]);
            }

            GraphBuilder.Execute();
        });

    RenderState = NewState;
    bSpectrumReady = true;
}


// Called when the game starts or when spawned
void AOceanComputeDispatcher::BeginPlay()
{
	Super::BeginPlay();


    RegenrateSpectrum();

	
}

void AOceanComputeDispatcher::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    if (!bSpectrumReady || !RenderState)
    {
        return;
    }

    ResolveSeaState();

    //const float Time = GetWorld()->GetTimeSeconds();
    OceanTime += double(DeltaTime) * double(TimeScale);
    const float Time = float(OceanTime);


    TArray<OceanCompute::FCascadeFrame> Frames;
    
    Frames.Reserve(Cascades.Num());



    for (int32 i = 0; i < Cascades.Num(); ++i)
    {
        if (!Cascades[i].RenderTarget || !Cascades[i].DerivativeTarget)
        {
            return;
        }

        OceanCompute::FCascadeFrame& Frame = Frames.AddDefaulted_GetRef();
        Frame.Settings = OceanCompute::MakeCascadeSettings(*this, i, Time);
        Frame.Output = Cascades[i].RenderTarget->GameThread_GetRenderTargetResource();
        Frame.DerivativeOutput = Cascades[i].DerivativeTarget->GameThread_GetRenderTargetResource();
        Frame.MomentOuptut = Cascades[i].MomentTarget->GameThread_GetRenderTargetResource();
        Frame.Settings.DeltaTime = DeltaTime * TimeScale;
        
    }

    ENQUEUE_RENDER_COMMAND(OceanSimulate)(
        [State = RenderState, Frames](FRHICommandListImmediate& RHICmdList)
        {
            FRDGBuilder GraphBuilder(RHICmdList);

            for (int32 i = 0; i < Frames.Num(); ++i)
            {
                const OceanCompute::FSettings& S = Frames[i].Settings;
                FTextureRenderTargetResource* DispOut = Frames[i].Output;
                FTextureRenderTargetResource* DerivOut = Frames[i].DerivativeOutput;
                FTextureRenderTargetResource* MomentOut = Frames[i].MomentOuptut;

                if (!State->Noise.IsValidIndex(i) || !State->Noise[i].IsValid() ||
                    !DispOut || !DispOut->GetTextureRHI() ||
                    !DerivOut || !DerivOut->GetTextureRHI() ||
                    !MomentOut || !MomentOut->GetTextureRHI() ||
                    State->Noise[i]->GetDesc().Extent != S.GridSize)
                {
                    continue;   // RT size changed during play: call RegenrateSpectrum
                }

                FRDGTextureRef Noise = GraphBuilder.RegisterExternalTexture(State->Noise[i], TEXT("Ocean.Noise"));
                FRDGTextureRef DispTarget = OceanCompute::RegisterTarget(GraphBuilder, DispOut, TEXT("Ocean.DisplacementOutput"));
                FRDGTextureRef DerivTarget = OceanCompute::RegisterTarget(GraphBuilder, DerivOut, TEXT("Ocean.DerivativeOutput"));
                FRDGTextureRef MomentTarget = OceanCompute::RegisterTarget(GraphBuilder, MomentOut, TEXT("Ocean.MomentOutput"));

                const FRDGTextureDesc Desc = OceanCompute::SpectrumDesc(S.GridSize);

                // 1. Band-limited JONSWAP -> four packed spectra
                FRDGTextureRef HeightSpec = GraphBuilder.CreateTexture(Desc, TEXT("Ocean.Spec.HeightDxy"));
                FRDGTextureRef SlopeSpec = GraphBuilder.CreateTexture(Desc, TEXT("Ocean.Spec.Slope"));
                FRDGTextureRef DispSpec = GraphBuilder.CreateTexture(Desc, TEXT("Ocean.Spec.Displacement"));
                FRDGTextureRef DerivSpec = GraphBuilder.CreateTexture(Desc, TEXT("Ocean.Spec.Derivative"));
                OceanCompute::AddEvolutionPass(GraphBuilder, S, Noise, HeightSpec, SlopeSpec, DispSpec, DerivSpec);

                // 2. Four inverse FFTs
                FRDGTextureRef HeightSpatial = OceanCompute::AddInverseFFT(GraphBuilder, S, HeightSpec);
                FRDGTextureRef SlopeSpatial = OceanCompute::AddInverseFFT(GraphBuilder, S, SlopeSpec);
                FRDGTextureRef DispSpatial = OceanCompute::AddInverseFFT(GraphBuilder, S, DispSpec);
                FRDGTextureRef DerivSpatial = OceanCompute::AddInverseFFT(GraphBuilder, S, DerivSpec);

                const int32 NumMips = OceanCompute::NumMipsFor(S.GridSize);
                // 3. Pack into two RGBA textures
                FRDGTextureRef PackedDisp = GraphBuilder.CreateTexture(OceanCompute::PackedDesc(S.GridSize, NumMips), TEXT("Ocean.Packed.Displacement"));
                FRDGTextureRef PackedDeriv = GraphBuilder.CreateTexture(OceanCompute::PackedDesc(S.GridSize, NumMips), TEXT("Ocean.Packed.Derivatives"));
                FRDGTextureRef PackedMoments = GraphBuilder.CreateTexture(OceanCompute::PackedDesc(S.GridSize, NumMips), TEXT("Ocean.Packed.Moments"));
                
                FRDGTextureRef PrevFoam;
                if (State->Foam.IsValidIndex(i) && State->Foam[i].IsValid() &&
                    State->Foam[i]->GetDesc().Extent == S.GridSize)
                {
                    PrevFoam = GraphBuilder.RegisterExternalTexture(State->Foam[i], TEXT("Ocean.Foam.Prev"));
                }
                else
                {
                    PrevFoam = GraphBuilder.CreateTexture(OceanCompute::FoamDesc(S.GridSize), TEXT("Ocean.Foam.Prev"));
                    AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(PrevFoam), 0.0f);
                }

                FRDGTextureRef NewFoam = GraphBuilder.CreateTexture(OceanCompute::FoamDesc(S.GridSize), TEXT("Ocean.Foam"));
                OceanCompute::AddFoamPass(GraphBuilder, S, HeightSpatial, DerivSpatial, PrevFoam, NewFoam);

                OceanCompute::AddPackPass(GraphBuilder, S,
                    HeightSpatial, SlopeSpatial, DispSpatial, DerivSpatial,
                    PackedDisp, PackedDeriv, PackedMoments, NewFoam);

                OceanCompute::AddGeneratedMips(GraphBuilder, PackedDisp);
                OceanCompute::AddGeneratedMips(GraphBuilder, PackedDeriv);
                OceanCompute::AddGeneratedMips(GraphBuilder, PackedMoments);


                OceanCompute::CopyWithMips(GraphBuilder, PackedDisp, DispTarget);
                OceanCompute::CopyWithMips(GraphBuilder, PackedDeriv, DerivTarget);
                OceanCompute::CopyWithMips(GraphBuilder, PackedMoments, MomentTarget);

                /*AddCopyTexturePass(GraphBuilder, PackedDisp, DispTarget);
                AddCopyTexturePass(GraphBuilder, PackedDeriv, DerivTarget);*/

            }

            GraphBuilder.Execute();
        });

}


