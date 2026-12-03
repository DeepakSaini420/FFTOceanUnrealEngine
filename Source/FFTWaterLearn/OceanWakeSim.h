// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "RenderGraphResources.h"
#include "Engine/TextureRenderTarget2D.h"
#include "OceanWakeSim.generated.h"

class UMaterialParameterCollection;

// ===========================================================================
// Shaders (OceanWake.usf)
// ===========================================================================

class FWakeSourceCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FWakeSourceCS);
    SHADER_USE_PARAMETER_STRUCT(FWakeSourceCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(FIntPoint, GridSize)
        SHADER_PARAMETER(FIntPoint, Shift)
        SHADER_PARAMETER(float, DomainSize)
        SHADER_PARAMETER(float, Dt)
        SHADER_PARAMETER(float, SpongeWidth)
        SHADER_PARAMETER(float, SpongeStrength)
        SHADER_PARAMETER(FVector2f, ShipCenter)
        SHADER_PARAMETER(FVector2f, ShipDirection)
        SHADER_PARAMETER(FVector4f, ShipShape)          // half length, half beam, draft, strength
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, StateIn)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, StateOut)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

class FWakePropagateCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FWakePropagateCS);
    SHADER_USE_PARAMETER_STRUCT(FWakePropagateCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(FIntPoint, GridSize)
        SHADER_PARAMETER(float, DomainSize)
        SHADER_PARAMETER(float, Dt)
        SHADER_PARAMETER(float, Depth)
        SHADER_PARAMETER(float, Viscosity)
        SHADER_PARAMETER(float, InvNormalization)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, SpectrumIn)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, SpectrumOut)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, DisplacementSpectrumOut)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

class FWakeOutputCS : public FGlobalShader
{
public:
    DECLARE_GLOBAL_SHADER(FWakeOutputCS);
    SHADER_USE_PARAMETER_STRUCT(FWakeOutputCS, FGlobalShader);

    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER(FIntPoint, GridSize)
        SHADER_PARAMETER(float, DomainSize)
        SHADER_PARAMETER(float, Choppiness)
        SHADER_PARAMETER(float, HullCompensation)
        SHADER_PARAMETER(FVector2f, ShipCenter)
        SHADER_PARAMETER(FVector2f, ShipDirection)
        SHADER_PARAMETER(FVector4f, ShipShape)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, StateIn)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, DisplacementIn)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutputDisplacement)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutputDerivatives)
    END_SHADER_PARAMETER_STRUCT()

    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
    {
        return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
    }
};

// ===========================================================================
// Render-thread state: the simulation texture (h + i*phi)
// ===========================================================================

struct FWakeRenderState
{
    TRefCountPtr<IPooledRenderTarget> Sim;
};

// ===========================================================================
// Actor
// ===========================================================================

UCLASS()
class FFTWATERLEARN_API AOceanWakeSim : public AActor
{
    GENERATED_BODY()

public:
    AOceanWakeSim();

    virtual void Tick(float DeltaTime) override;

    // Clears the water and puts the test ship back at its start position
    UFUNCTION(CallInEditor, BlueprintCallable, Category = "Wake Sim")
    void ResetSimulation();

    // ---- Output -----------------------------------------------------------

    // RGBA16f, square, power-of-two (512), Clamp: R = Dx, G = Dy, B = h, A = dDx/dy
    UPROPERTY(EditAnywhere, Category = "Wake Sim|Output")
    TObjectPtr<UTextureRenderTarget2D> DisplacementRenderTarget;

    // RGBA16f, same size, Clamp: R = dh/dx, G = dh/dy, B = dDx/dx, A = dDy/dy
    UPROPERTY(EditAnywhere, Category = "Wake Sim|Output")
    TObjectPtr<UTextureRenderTarget2D> DerivativeRenderTarget;

    // Collection with a vector parameter "WakeCenterSize": (world X cm, world Y cm, size cm, 0)
    UPROPERTY(EditAnywhere, Category = "Wake Sim|Output")
    TObjectPtr<UMaterialParameterCollection> WakeParameters;

    // Horizontal displacement of wake crests (0 = rounded, 1 = physical)
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Output", meta = (ClampMin = "0.0", ClampMax = "2.0"))
    float WakeChoppiness = 1.0f;

    // 1 = water meets the hull at the waterline (hides the static depression), 0 = raw physics
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Output", meta = (ClampMin = "0.0", ClampMax = "1.0"))
    float HullCompensation = 1.0f;

    // ---- Domain -----------------------------------------------------------

    // Side length of the simulated area (m)
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Domain", meta = (ClampMin = "10.0"))
    float DomainSize = 400.0f;

    // Water depth (m). ~1000 = deep water
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Domain", meta = (ClampMin = "0.5"))
    float Depth = 1000.0f;

    // Effective viscosity (m^2/s): how fast short waves die out
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Domain", meta = (ClampMin = "0.0"))
    float Viscosity = 0.001f;

    // Absorbing band at the edges, as a fraction of the domain
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Domain", meta = (ClampMin = "0.01", ClampMax = "0.4"))
    float SpongeWidth = 0.1f;

    // Absorption rate in the band (1/s)
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Domain", meta = (ClampMin = "0.0"))
    float SpongeStrength = 3.0f;

    // Largest time step per frame (s); longer frames are clamped
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Domain", meta = (ClampMin = "0.005"))
    float MaxDeltaTime = 1.0f / 30.0f;

    // How far ahead of the domain centre the ship sits (fraction of DomainSize). More = longer trail
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Domain", meta = (ClampMin = "0.0", ClampMax = "0.4"))
    float LeadFraction = 0.3f;

    // How smoothly the domain swings round when the ship turns (s)
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Domain", meta = (ClampMin = "0.0"))
    float LeadSmoothingTime = 2.0f;

    // ---- Ship -------------------------------------------------------------

    // Ship the wake follows. Empty = built-in test ship (ShipSpeed / ShipHeading)
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Ship")
    TObjectPtr<AActor> TargetShip;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Ship", meta = (ClampMin = "1.0"))
    float ShipLength = 60.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Ship", meta = (ClampMin = "0.5"))
    float ShipBeam = 12.0f;

    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Ship", meta = (ClampMin = "0.0"))
    float ShipDraft = 3.0f;

    // Test ship only. Degrees, 0 = +X
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Ship")
    float ShipHeading = 0.0f;

    // Test ship only. m/s, ~5 m/s = 10 knots
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Ship", meta = (ClampMin = "0.0"))
    float ShipSpeed = 0.0f;

    // Test ship start, relative to the actor (m)
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Ship")
    FVector2D ShipStart = FVector2D(-120.0, 0.0);

    // Pressure fades in over this time, to avoid a big start-up splash (s)
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Ship", meta = (ClampMin = "0.0"))
    float RampTime = 3.0f;

    // Draw the ship footprint (orange) and the domain bounds (cyan)
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Wake Sim|Ship")
    bool bDrawDebugShip = true;

protected:
    virtual void BeginPlay() override;
    virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
    void ReleaseRenderState();

    TSharedPtr<FWakeRenderState, ESPMode::ThreadSafe> RenderState;

    FVector2D TestShipWorld = FVector2D::ZeroVector;   // test ship position, world metres
    FVector2D LeadDirection = FVector2D::ZeroVector;   // smoothed heading used to place the domain
    FIntPoint DomainIndex = FIntPoint::ZeroValue;    // domain centre in whole texels
    double    DomainTexel = 0.0;                     // texel size the index refers to (m)
    bool      bDomainValid = false;
    double    SimTime = 0.0;
};