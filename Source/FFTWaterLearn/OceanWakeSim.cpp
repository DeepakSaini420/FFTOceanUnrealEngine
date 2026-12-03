#include "OceanWakeSim.h"
#include "OceanComputeDispatcher.h"      // FOceanBitReverseCS, FOceanButterflyCS, FOceanFFTParameters
#include "GlobalShader.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderTargetPool.h"
#include "TextureResource.h"
#include "Kismet/KismetMaterialLibrary.h"
#include "Materials/MaterialParameterCollection.h"
#include "DrawDebugHelpers.h"

IMPLEMENT_GLOBAL_SHADER(FWakeSourceCS, "/OceanShader/OceanWake.usf", "SourceCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FWakePropagateCS, "/OceanShader/OceanWake.usf", "PropagateCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FWakeOutputCS, "/OceanShader/OceanWake.usf", "OutputCS", SF_Compute);

namespace OceanWake
{
    struct FSettings
    {
        FIntPoint GridSize = FIntPoint(512, 512);
        FIntPoint Shift = FIntPoint(0, 0);
        float     DomainSize = 400.0f;
        float     Dt = 0.0f;
        float     Depth = 1000.0f;
        float     Viscosity = 0.001f;
        float     SpongeWidth = 0.1f;
        float     SpongeStrength = 3.0f;
        float     Choppiness = 1.0f;
        float     HullCompensation = 1.0f;
        FVector2f ShipCenter = FVector2f::ZeroVector;
        FVector2f ShipDirection = FVector2f(1.0f, 0.0f);
        FVector4f ShipShape = FVector4f(30.0f, 6.0f, 3.0f, 0.0f);   // half length, half beam, draft, strength
    };

    static FIntVector GroupCount(const FIntPoint& Size)
    {
        return FComputeShaderUtils::GetGroupCount(Size, 8);
    }

    static FRDGTextureDesc StateDesc(const FIntPoint& Size)
    {
        return FRDGTextureDesc::Create2D(Size, PF_G32R32F, FClearValueBinding::Black,
            TexCreate_ShaderResource | TexCreate_UAV);
    }

    // 2D inverse FFT (unnormalised), reusing the ocean's FFT shaders
    static FRDGTextureRef AddInverseFFT(FRDGBuilder& GraphBuilder, const FIntPoint& Size, FRDGTextureRef Input)
    {
        const FRDGTextureDesc Desc = StateDesc(Size);
        FRDGTextureRef Ping = GraphBuilder.CreateTexture(Desc, TEXT("Wake.FFT.Ping"));
        FRDGTextureRef Pong = GraphBuilder.CreateTexture(Desc, TEXT("Wake.FFT.Pong"));

        const int32 NumStages = FMath::FloorLog2(Size.X);

        TShaderMapRef<FOceanBitReverseCS> BitReverse(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        TShaderMapRef<FOceanButterflyCS>  Butterfly(GetGlobalShaderMap(GMaxRHIFeatureLevel));

        FRDGTextureRef Current = Input;

        auto AddPass = [&](int32 Axis, int32 Stage, bool bBitReverse)
            {
                FRDGTextureRef Target = (Current == Ping) ? Pong : Ping;

                auto* Params = GraphBuilder.AllocParameters<FOceanFFTParameters>();
                Params->GridSize = Size;
                Params->Axis = Axis;
                Params->Stage = Stage;
                Params->InputSpectrum = Current;
                Params->OutputSpectrum = GraphBuilder.CreateUAV(Target);

                if (bBitReverse)
                {
                    FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Wake FFT BitReverse Axis%d", Axis),
                        BitReverse, Params, GroupCount(Size));
                }
                else
                {
                    FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Wake FFT Axis%d Stage%d", Axis, Stage),
                        Butterfly, Params, GroupCount(Size));
                }

                Current = Target;
            };

        for (int32 Axis = 0; Axis < 2; ++Axis)
        {
            AddPass(Axis, 0, true);
            for (int32 Stage = 0; Stage < NumStages; ++Stage)
            {
                AddPass(Axis, Stage, false);
            }
        }

        return Current;
    }

    static void AddSourcePass(FRDGBuilder& GraphBuilder, const FSettings& S,
        FRDGTextureRef StateIn, FRDGTextureRef StateOut)
    {
        auto* Params = GraphBuilder.AllocParameters<FWakeSourceCS::FParameters>();
        Params->GridSize = S.GridSize;
        Params->Shift = S.Shift;
        Params->DomainSize = S.DomainSize;
        Params->Dt = S.Dt;
        Params->SpongeWidth = S.SpongeWidth;
        Params->SpongeStrength = S.SpongeStrength;
        Params->ShipCenter = S.ShipCenter;
        Params->ShipDirection = S.ShipDirection;
        Params->ShipShape = S.ShipShape;
        Params->StateIn = StateIn;
        Params->StateOut = GraphBuilder.CreateUAV(StateOut);

        TShaderMapRef<FWakeSourceCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Wake Sources"),
            Shader, Params, GroupCount(S.GridSize));
    }

    static void AddPropagatePass(FRDGBuilder& GraphBuilder, const FSettings& S,
        FRDGTextureRef SpectrumIn,
        FRDGTextureRef SpectrumOut,
        FRDGTextureRef DisplacementSpectrumOut)
    {
        auto* Params = GraphBuilder.AllocParameters<FWakePropagateCS::FParameters>();
        Params->GridSize = S.GridSize;
        Params->DomainSize = S.DomainSize;
        Params->Dt = S.Dt;
        Params->Depth = S.Depth;
        Params->Viscosity = S.Viscosity;
        Params->InvNormalization = 1.0f / float(S.GridSize.X * S.GridSize.Y);
        Params->SpectrumIn = SpectrumIn;
        Params->SpectrumOut = GraphBuilder.CreateUAV(SpectrumOut);
        Params->DisplacementSpectrumOut = GraphBuilder.CreateUAV(DisplacementSpectrumOut);

        TShaderMapRef<FWakePropagateCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Wake Propagate"),
            Shader, Params, GroupCount(S.GridSize));
    }

    static void AddOutputPass(FRDGBuilder& GraphBuilder, const FSettings& S,
        FRDGTextureRef StateIn, FRDGTextureRef DisplacementIn,
        FRDGTextureRef OutputDisplacement, FRDGTextureRef OutputDerivatives)
    {
        auto* Params = GraphBuilder.AllocParameters<FWakeOutputCS::FParameters>();
        Params->GridSize = S.GridSize;
        Params->DomainSize = S.DomainSize;
        Params->Choppiness = S.Choppiness;
        Params->HullCompensation = S.HullCompensation;
        Params->ShipCenter = S.ShipCenter;
        Params->ShipDirection = S.ShipDirection;
        Params->ShipShape = S.ShipShape;
        Params->StateIn = StateIn;
        Params->DisplacementIn = DisplacementIn;
        Params->OutputDisplacement = GraphBuilder.CreateUAV(OutputDisplacement);
        Params->OutputDerivatives = GraphBuilder.CreateUAV(OutputDerivatives);

        TShaderMapRef<FWakeOutputCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Wake Output"),
            Shader, Params, GroupCount(S.GridSize));
    }
}

// ===========================================================================
// Actor
// ===========================================================================

AOceanWakeSim::AOceanWakeSim()
{
    PrimaryActorTick.bCanEverTick = true;
}

void AOceanWakeSim::BeginPlay()
{
    Super::BeginPlay();
    ResetSimulation();
}

void AOceanWakeSim::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
    ReleaseRenderState();
    Super::EndPlay(EndPlayReason);
}

void AOceanWakeSim::ReleaseRenderState()
{
    if (!RenderState)
    {
        return;
    }

    // Pooled render targets must be released on the render thread
    ENQUEUE_RENDER_COMMAND(WakeReleaseState)(
        [State = MoveTemp(RenderState)](FRHICommandListImmediate&) mutable
        {
            State.Reset();
        });
}

void AOceanWakeSim::ResetSimulation()
{
    ReleaseRenderState();     // next Tick starts from calm water

    const FVector Location = GetActorLocation();
    TestShipWorld = FVector2D(Location.X, Location.Y) * 0.01 + ShipStart;
    LeadDirection = FVector2D::ZeroVector;
    bDomainValid = false;
    SimTime = 0.0;
}

void AOceanWakeSim::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    if (!DisplacementRenderTarget || !DerivativeRenderTarget)
    {
        return;
    }

    const int32 Size = DisplacementRenderTarget->SizeX;
    if (Size != DisplacementRenderTarget->SizeY || !FMath::IsPowerOfTwo(Size) ||
        DerivativeRenderTarget->SizeX != Size || DerivativeRenderTarget->SizeY != Size ||
        DisplacementRenderTarget->GetFormat() != PF_FloatRGBA ||
        DerivativeRenderTarget->GetFormat() != PF_FloatRGBA)
    {
        UE_LOG(LogTemp, Error, TEXT("Wake: both render targets must be RGBA16f, square, power-of-two and the same size."));
        return;
    }

    const float Dt = FMath::Min(DeltaTime, MaxDeltaTime);

    // ---- 1. Ship position (world metres) and heading ----
    FVector2D ShipWorld;
    FVector2D Direction;

    if (TargetShip)
    {
        const FVector Location = TargetShip->GetActorLocation();
        const FVector Forward = TargetShip->GetActorForwardVector();
        ShipWorld = FVector2D(Location.X, Location.Y) * 0.01;
        Direction = FVector2D(Forward.X, Forward.Y).GetSafeNormal();
    }
    else
    {
        const float HeadingRad = FMath::DegreesToRadians(ShipHeading);
        Direction = FVector2D(FMath::Cos(HeadingRad), FMath::Sin(HeadingRad));
        TestShipWorld += Direction * ShipSpeed * Dt;
        ShipWorld = TestShipWorld;
    }

    if (Direction.IsNearlyZero())
    {
        Direction = FVector2D(1.0, 0.0);
    }

    // ---- 2. Smoothed lead direction (domain swings gently when the ship turns) ----
    if (LeadDirection.IsNearlyZero())
    {
        LeadDirection = Direction;
    }
    else
    {
        const double Alpha = LeadSmoothingTime > 0.0f ? 1.0 - FMath::Exp(-double(Dt) / LeadSmoothingTime) : 1.0;
        LeadDirection = (LeadDirection + (Direction - LeadDirection) * Alpha).GetSafeNormal();
        if (LeadDirection.IsNearlyZero())
        {
            LeadDirection = Direction;
        }
    }

    // ---- 3. Domain centre, snapped to whole texels ----
    const double Texel = double(DomainSize) / double(Size);
    const double MaxLead = FMath::Max(0.0, 0.5 - SpongeWidth - 0.5 * ShipLength / DomainSize - 0.02);   // keep the ship out of the sponge
    const double Lead = FMath::Min(double(LeadFraction), MaxLead) * DomainSize;

    const FVector2D Desired = ShipWorld - LeadDirection * Lead;   // centre sits behind the ship
    const FIntPoint NewIndex(FMath::FloorToInt32(Desired.X / Texel), FMath::FloorToInt32(Desired.Y / Texel));

    const bool bGridChanged = !FMath::IsNearlyEqual(Texel, DomainTexel);

    FIntPoint Shift(0, 0);
    if (bDomainValid && !bGridChanged)
    {
        Shift = NewIndex - DomainIndex;
    }

    if (!bDomainValid || bGridChanged || FMath::Abs(Shift.X) >= Size || FMath::Abs(Shift.Y) >= Size)
    {
        // First frame, resized domain or teleport: start from calm water
        ReleaseRenderState();
        Shift = FIntPoint(0, 0);
        SimTime = 0.0;
    }

    DomainIndex = NewIndex;
    DomainTexel = Texel;
    bDomainValid = true;

    const FVector2D Center(NewIndex.X * Texel, NewIndex.Y * Texel);   // world metres

    if (!RenderState)
    {
        RenderState = MakeShared<FWakeRenderState, ESPMode::ThreadSafe>();
    }

    SimTime += Dt;

    // ---- 4. Tell the material where the domain is (world cm) ----
    if (WakeParameters)
    {
        UKismetMaterialLibrary::SetVectorParameterValue(this, WakeParameters, TEXT("WakeCenterSize"),
            FLinearColor(float(Center.X * 100.0), float(Center.Y * 100.0), DomainSize * 100.0f, 0.0f));
    }

    if (bDrawDebugShip)
    {
        const double Z = GetActorLocation().Z;
        DrawDebugBox(GetWorld(), FVector(ShipWorld.X * 100.0, ShipWorld.Y * 100.0, Z),
            FVector(ShipLength * 50.0f, ShipBeam * 50.0f, ShipDraft * 100.0f),
            FQuat(FVector::UpVector, FMath::Atan2(Direction.Y, Direction.X)),
            FColor::Orange, false, -1.0f, 0, 20.0f);

        DrawDebugBox(GetWorld(), FVector(Center.X * 100.0, Center.Y * 100.0, Z),
            FVector(DomainSize * 50.0f, DomainSize * 50.0f, 10.0f),
            FColor::Cyan, false, -1.0f, 0, 50.0f);
    }

    // ---- 5. Simulate ----
    OceanWake::FSettings S;
    S.GridSize = FIntPoint(Size, Size);
    S.Shift = Shift;
    S.DomainSize = DomainSize;
    S.Dt = Dt;
    S.Depth = FMath::Max(Depth, 0.5f);
    S.Viscosity = Viscosity;
    S.SpongeWidth = SpongeWidth;
    S.SpongeStrength = SpongeStrength;
    S.Choppiness = WakeChoppiness;
    S.HullCompensation = HullCompensation;
    S.ShipCenter = FVector2f(ShipWorld - Center);
    S.ShipDirection = FVector2f(Direction);
    S.ShipShape = FVector4f(
        ShipLength * 0.5f,
        ShipBeam * 0.5f,
        ShipDraft,
        RampTime > 0.0f ? FMath::Clamp(float(SimTime) / RampTime, 0.0f, 1.0f) : 1.0f);

    FTextureRenderTargetResource* DispResource = DisplacementRenderTarget->GameThread_GetRenderTargetResource();
    FTextureRenderTargetResource* DerivResource = DerivativeRenderTarget->GameThread_GetRenderTargetResource();

    ENQUEUE_RENDER_COMMAND(WakeSimulate)(
        [State = RenderState, S, DispResource, DerivResource](FRHICommandListImmediate& RHICmdList)
        {
            if (!DispResource || !DispResource->GetTextureRHI() ||
                !DerivResource || !DerivResource->GetTextureRHI())
            {
                return;
            }

            FRDGBuilder GraphBuilder(RHICmdList);

            const FRDGTextureDesc Desc = OceanWake::StateDesc(S.GridSize);

            // Current state (calm water on the first frame)
            FRDGTextureRef StateTex;
            if (State->Sim.IsValid() && State->Sim->GetDesc().Extent == S.GridSize)
            {
                StateTex = GraphBuilder.RegisterExternalTexture(State->Sim, TEXT("Wake.State"));
            }
            else
            {
                StateTex = GraphBuilder.CreateTexture(Desc, TEXT("Wake.State"));
                AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(StateTex), 0.0f);
            }

            // 1. Domain scroll + ship pressure + sponge -> conjugated state
            FRDGTextureRef Forced = GraphBuilder.CreateTexture(Desc, TEXT("Wake.Forced"));
            OceanWake::AddSourcePass(GraphBuilder, S, StateTex, Forced);

            // 2. Forward FFT (inverse FFT of the conjugate)
            FRDGTextureRef SpectrumConj = OceanWake::AddInverseFFT(GraphBuilder, S.GridSize, Forced);

            // 3. Propagate + displacement spectrum
            FRDGTextureRef SpectrumNext = GraphBuilder.CreateTexture(Desc, TEXT("Wake.SpectrumNext"));
            FRDGTextureRef DispSpectrum = GraphBuilder.CreateTexture(Desc, TEXT("Wake.DisplacementSpectrum"));
            OceanWake::AddPropagatePass(GraphBuilder, S, SpectrumConj, SpectrumNext, DispSpectrum);

            // 4. Back to space: new state + horizontal displacement
            FRDGTextureRef NewState = OceanWake::AddInverseFFT(GraphBuilder, S.GridSize, SpectrumNext);
            FRDGTextureRef Displacement = OceanWake::AddInverseFFT(GraphBuilder, S.GridSize, DispSpectrum);

            // 5. Cascade-format output
            const FRDGTextureDesc PackedDesc = FRDGTextureDesc::Create2D(S.GridSize, PF_FloatRGBA,
                FClearValueBinding::Black, TexCreate_ShaderResource | TexCreate_UAV);

            FRDGTextureRef PackedDisp = GraphBuilder.CreateTexture(PackedDesc, TEXT("Wake.Packed.Displacement"));
            FRDGTextureRef PackedDeriv = GraphBuilder.CreateTexture(PackedDesc, TEXT("Wake.Packed.Derivatives"));
            OceanWake::AddOutputPass(GraphBuilder, S, NewState, Displacement, PackedDisp, PackedDeriv);

            AddCopyTexturePass(GraphBuilder, PackedDisp, GraphBuilder.RegisterExternalTexture(
                CreateRenderTarget(DispResource->GetTextureRHI(), TEXT("Wake.DisplacementRT"))));
            AddCopyTexturePass(GraphBuilder, PackedDeriv, GraphBuilder.RegisterExternalTexture(
                CreateRenderTarget(DerivResource->GetTextureRHI(), TEXT("Wake.DerivativeRT"))));

            // Keep the state for the next frame
            GraphBuilder.QueueTextureExtraction(NewState, &State->Sim);

            GraphBuilder.Execute();
        });
}