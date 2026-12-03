// Fill out your copyright notice in the Description page of Project Settings.


#include "WeatherSimDispatch.h"
#include "Engine/TextureRenderTarget2D.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderTargetPool.h"
#include "ShaderParameterUtils.h"

IMPLEMENT_GLOBAL_SHADER(FWeatherAdvectCS, "/OceanShader/WeatherSim2D.usf", "AdvectCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FWeatherMacCormackCS, "/OceanShader/WeatherSim2D.usf", "MacCormackCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FWeatherCurlCS, "/OceanShader/WeatherSim2D.usf", "CurlCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FWeatherVorticityForceCS, "/OceanShader/WeatherSim2D.usf", "VorticityForceCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FWeatherSplatCS, "/OceanShader/WeatherSim2D.usf", "SplatCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FWeatherDivergenceCS, "/OceanShader/WeatherSim2D.usf", "DivergenceCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FWeatherJacobiCS, "/OceanShader/WeatherSim2D.usf", "JacobiCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FWeatherSubtractGradientCS, "/OceanShader/WeatherSim2D.usf", "SubtractGradientCS", SF_Compute);
IMPLEMENT_GLOBAL_SHADER(FWeatherVisualizeCS, "/OceanShader/WeatherSim2D.usf", "VisualizeCS", SF_Compute);

struct FWeatherSimFrameParams
{
    FIntPoint GridSize;
    float CellSize, DeltaTime, VelDamping, ScalarDamping, VisMaxSpeed;
    int32 PressureIterations;
    FVector2f SplatCenter, SplatForce;
    float SplatRadius;
    FVector4f SplatScalar;
    FTextureRenderTargetResource* DebugRTResource = nullptr;
    bool bMacCormack = false;
    float VorticityStrength = 0.0f;
    float MacCormackStrength = 0.0f;
};


struct FWeatherSimRenderState
{
    TRefCountPtr<IPooledRenderTarget> Velocity[2], Scalar[2], Pressure[2], Divergence;
    int32 Vel = 0, Sca = 0, Prs = 0;
    bool bInitialized = false;
};

static void RunWeatherSim2D(FRHICommandListImmediate& RHICmdList, FWeatherSimRenderState& S, const FWeatherSimFrameParams& F)
{
    FRDGBuilder GraphBuilder(RHICmdList);
    FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(GMaxRHIFeatureLevel);
    FRHISamplerState* Linear = TStaticSamplerState<SF_Bilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
    const FIntVector Groups = FComputeShaderUtils::GetGroupCount(F.GridSize, 8);

    auto Make = [&](EPixelFormat Fmt, const TCHAR* Name)
        {
            FRDGTextureDesc Desc = FRDGTextureDesc::Create2D(F.GridSize, Fmt, FClearValueBinding::Black,
                TexCreate_ShaderResource | TexCreate_UAV);
            FRDGTextureRef T = GraphBuilder.CreateTexture(Desc, Name);
            AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(T), 0.0f);
            return GraphBuilder.ConvertToExternalTexture(T);
        };

    if (!S.bInitialized)
    {
        for (int32 i = 0; i < 2; ++i)
        {
            S.Velocity[i] = Make(PF_G32R32F, TEXT("Weather.Velocity"));
            S.Scalar[i] = Make(PF_FloatRGBA, TEXT("Weather.Scalar"));
            S.Pressure[i] = Make(PF_R32_FLOAT, TEXT("Weather.Pressure"));
        }
        S.Divergence = Make(PF_R32_FLOAT, TEXT("Weather.Divergence"));
        S.bInitialized = true;
    }

    FRDGTextureRef Vel[2] = { GraphBuilder.RegisterExternalTexture(S.Velocity[0]), GraphBuilder.RegisterExternalTexture(S.Velocity[1]) };
    FRDGTextureRef Sca[2] = { GraphBuilder.RegisterExternalTexture(S.Scalar[0]),   GraphBuilder.RegisterExternalTexture(S.Scalar[1]) };
    FRDGTextureRef Prs[2] = { GraphBuilder.RegisterExternalTexture(S.Pressure[0]), GraphBuilder.RegisterExternalTexture(S.Pressure[1]) };
    FRDGTextureRef Div = GraphBuilder.RegisterExternalTexture(S.Divergence);

    FWeatherCommonParams Common;
    Common.GridSize = F.GridSize;
    Common.CellSize = F.CellSize;
    Common.DeltaTime = F.DeltaTime;

    // 1) Forces + dye (in place)
    {
        auto* P = GraphBuilder.AllocParameters<FWeatherSplatCS::FParameters>();
        P->Common = Common;
        P->SplatCenter = F.SplatCenter;  P->SplatRadius = F.SplatRadius;
        P->SplatForce = F.SplatForce;   P->SplatScalar = F.SplatScalar;
        P->VelocityRW = GraphBuilder.CreateUAV(Vel[S.Vel]);
        P->ScalarRW = GraphBuilder.CreateUAV(Sca[S.Sca]);
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Weather.Splat"),
            TShaderMapRef<FWeatherSplatCS>(ShaderMap), P, Groups);
    }

    auto AddAdvectPass = [&](FRDGTextureRef VelN, FRDGTextureRef In, FRDGTextureRef Out,
        bool bVel, float DtSign, float Diss)
        {
            FWeatherAdvectCS::FPermutationDomain Perm;
            Perm.Set<FWeatherIsVelocityDim>(bVel);
            auto* P = GraphBuilder.AllocParameters<FWeatherAdvectCS::FParameters>();
            P->Common = Common;  P->DtSign = DtSign;  P->Dissipation = Diss;
            P->VelocityIn = VelN; P->FieldIn = In;  P->LinearClamp = Linear;
            P->FieldOut = GraphBuilder.CreateUAV(Out);
            FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Weather.Advect"),
                TShaderMapRef<FWeatherAdvectCS>(ShaderMap, Perm), P, Groups);
        };

    auto AdvectField = [&](FRDGTextureRef VelN, FRDGTextureRef Src, FRDGTextureRef Dst, bool bVel, float Damping, float MacCormackStrength)
        {
            const float Diss = FMath::Exp(-Damping * F.DeltaTime);
            if (!F.bMacCormack) { AddAdvectPass(VelN, Src, Dst, bVel, 1.f, Diss); return; }

            // Transient: RDG pools these, they don't need to survive the frame
            FRDGTextureRef Fwd = GraphBuilder.CreateTexture(Src->Desc, TEXT("Weather.MC.Fwd"));
            FRDGTextureRef Bwd = GraphBuilder.CreateTexture(Src->Desc, TEXT("Weather.MC.Bwd"));
            AddAdvectPass(VelN, Src, Fwd, bVel, 1.f, 1.f);
            AddAdvectPass(VelN, Fwd, Bwd, bVel, -1.f, 1.f);

            FWeatherMacCormackCS::FPermutationDomain Perm;
            Perm.Set<FWeatherIsVelocityDim>(bVel);
            auto* P = GraphBuilder.AllocParameters<FWeatherMacCormackCS::FParameters>();
            P->Common = Common;  P->Dissipation = Diss; P->MacCormackStrength = MacCormackStrength;
            P->VelocityIn = VelN; P->FieldIn = Src; P->FieldFwd = Fwd; P->FieldBwd = Bwd;
            P->FieldOut = GraphBuilder.CreateUAV(Dst);
            FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Weather.MacCormack"),
                TShaderMapRef<FWeatherMacCormackCS>(ShaderMap, Perm), P, Groups);
        };

    // 2) + 3) Advect scalar, then velocity — both by velocity at time n
    AdvectField(Vel[S.Vel], Sca[S.Sca], Sca[1 - S.Sca], false, F.ScalarDamping,F.MacCormackStrength);  S.Sca = 1 - S.Sca;
    AdvectField(Vel[S.Vel], Vel[S.Vel], Vel[1 - S.Vel], true, F.VelDamping,F.MacCormackStrength);     S.Vel = 1 - S.Vel;

    // 3b) Vorticity confinement (a force, so it goes before projection)
    if (F.VorticityStrength > 0.f)
    {
        FRDGTextureRef Curl = GraphBuilder.CreateTexture(
            FRDGTextureDesc::Create2D(F.GridSize, PF_R32_FLOAT, FClearValueBinding::Black,
                TexCreate_ShaderResource | TexCreate_UAV), TEXT("Weather.Curl"));
        {
            auto* P = GraphBuilder.AllocParameters<FWeatherCurlCS::FParameters>();
            P->Common = Common;  P->VelocityIn = Vel[S.Vel];  P->CurlOut = GraphBuilder.CreateUAV(Curl);
            FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Weather.Curl"),
                TShaderMapRef<FWeatherCurlCS>(ShaderMap), P, Groups);
        }
        {
            auto* P = GraphBuilder.AllocParameters<FWeatherVorticityForceCS::FParameters>();
            P->Common = Common;  P->VorticityStrength = F.VorticityStrength;
            P->CurlIn = Curl;    P->VelocityRW = GraphBuilder.CreateUAV(Vel[S.Vel]);
            FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Weather.VorticityForce"),
                TShaderMapRef<FWeatherVorticityForceCS>(ShaderMap), P, Groups);
        }
    }

    // 4) Divergence
    {
        auto* P = GraphBuilder.AllocParameters<FWeatherDivergenceCS::FParameters>();
        P->Common = Common;
        P->VelocityIn = Vel[S.Vel];
        P->DivergenceOut = GraphBuilder.CreateUAV(Div);
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Weather.Divergence"),
            TShaderMapRef<FWeatherDivergenceCS>(ShaderMap), P, Groups);
    }

    // 5) Pressure solve (warm-started from last frame)
    for (int32 i = 0; i < F.PressureIterations; ++i)
    {
        auto* P = GraphBuilder.AllocParameters<FWeatherJacobiCS::FParameters>();
        P->Common = Common;
        P->PressureIn = Prs[S.Prs];
        P->DivergenceIn = Div;
        P->PressureOut = GraphBuilder.CreateUAV(Prs[1 - S.Prs]);
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Weather.Jacobi"),
            TShaderMapRef<FWeatherJacobiCS>(ShaderMap), P, Groups);
        S.Prs = 1 - S.Prs;
    }

    // 6) Projection
    {
        auto* P = GraphBuilder.AllocParameters<FWeatherSubtractGradientCS::FParameters>();
        P->Common = Common;
        P->PressureIn = Prs[S.Prs];
        P->VelocityRW = GraphBuilder.CreateUAV(Vel[S.Vel]);
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Weather.Project"),
            TShaderMapRef<FWeatherSubtractGradientCS>(ShaderMap), P, Groups);
    }

    // 7) Debug view
    if (F.DebugRTResource)
    {
        FRDGTextureRef Debug = GraphBuilder.RegisterExternalTexture(
            CreateRenderTarget(F.DebugRTResource->GetRenderTargetTexture(), TEXT("Weather.Debug")));
        auto* P = GraphBuilder.AllocParameters<FWeatherVisualizeCS::FParameters>();
        P->Common = Common;
        P->VisMaxSpeed = F.VisMaxSpeed;
        P->VelocityIn = Vel[S.Vel];
        P->ScalarIn = Sca[S.Sca];
        P->DebugOut = GraphBuilder.CreateUAV(Debug);
        FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("Weather.Visualize"),
            TShaderMapRef<FWeatherVisualizeCS>(ShaderMap), P, Groups);
    }

    GraphBuilder.Execute();
}

// Sets default values
AWeatherSimDispatch::AWeatherSimDispatch()
{
 	// Set this actor to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
	PrimaryActorTick.bCanEverTick = true;

}

// Called when the game starts or when spawned
void AWeatherSimDispatch::BeginPlay()
{
	Super::BeginPlay();
    RenderState = MakeShared<FWeatherSimRenderState, ESPMode::ThreadSafe>();

    DebugRT = NewObject<UTextureRenderTarget2D>(this);
    DebugRT->RenderTargetFormat = RTF_RGBA16f;
    DebugRT->bCanCreateUAV = true;
    DebugRT->InitAutoFormat(GridResolution, GridResolution);
    DebugRT->UpdateResourceImmediate(true);

	
}

// Called every frame
void AWeatherSimDispatch::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

    if (!RenderState) return;

    FWeatherSimFrameParams F;
    F.GridSize = FIntPoint(GridResolution);
    F.CellSize = CellSizeMeters;
    F.DeltaTime = FMath::Min(DeltaSeconds, 1.f / 30.f) * TimeScale;
    F.VelDamping = VelocityDamping;
    F.ScalarDamping = ScalarDamping;
    F.VisMaxSpeed = VisMaxSpeed;
    F.PressureIterations = PressureIterations;
    F.SplatCenter = FVector2f(SplatPositionUV) * float(GridResolution);
    F.SplatRadius = SplatRadiusCells;
    F.SplatForce = FVector2f(SplatForce);
    F.SplatScalar = FVector4f(SplatDye, 0, 0, 0);
    F.DebugRTResource = DebugRT ? DebugRT->GameThread_GetRenderTargetResource() : nullptr;
    F.bMacCormack = bUseMacCormack;
    F.VorticityStrength = VorticityStrength;
    F.MacCormackStrength = MacCormackStrength;

    ENQUEUE_RENDER_COMMAND(WeatherSim2D)(
        [State = RenderState, F](FRHICommandListImmediate& RHICmdList)
        {
            RunWeatherSim2D(RHICmdList, *State, F);
        });


}

