//// Fill out your copyright notice in the Description page of Project Settings.
//
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "RenderGraphUtils.h"
#include "Engine/TextureRenderTarget2D.h"
#include "OceanComputeDispatcher.generated.h"


class FBasicWaveCST : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FBasicWaveCST);
	SHADER_USE_PARAMETER_STRUCT(FBasicWaveCST, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(FIntPoint, GridSize)
		SHADER_PARAMETER(uint32, Seed)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, OutputSpectrum)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

// Live band-limited JONSWAP + four packed spectra (OceanEvolution.usf)
class FOceanEvolutionCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FOceanEvolutionCS);
	SHADER_USE_PARAMETER_STRUCT(FOceanEvolutionCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(FIntPoint, GridSize)
		SHADER_PARAMETER(float, PatchSize)
		SHADER_PARAMETER(float, Time)
		SHADER_PARAMETER(float, Depth)
		SHADER_PARAMETER(float, ShortWaveLength)
		SHADER_PARAMETER(float, KLow)
		SHADER_PARAMETER(float, KHigh)
		SHADER_PARAMETER(float, WindDirectionality)
		SHADER_PARAMETER(FVector4f, WindParams)       // Hs, wp, gamma, sPeak
		SHADER_PARAMETER(FVector2f, WindDirection)
		SHADER_PARAMETER(FVector4f, SwellParams)      // Hs, wp, gamma, sPeak
		SHADER_PARAMETER(FVector2f, SwellDirection)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, InitialSpectrum)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, OutputSpectrum)               // h + i*Dxy
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, OutputSlopeSpectrum)          // dh/dx + i*dh/dy
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, OutputDisplacementSpectrum)   // Dx + i*Dy
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, OutputDerivativeSpectrum)     // dDx/dx + i*dDy/dy
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

// Shared by bit-reverse and butterfly passes (OceanFFT.usf)
BEGIN_SHADER_PARAMETER_STRUCT(FOceanFFTParameters, )
	SHADER_PARAMETER(FIntPoint, GridSize)
	SHADER_PARAMETER(int32, Axis)
	SHADER_PARAMETER(int32, Stage)
	SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, InputSpectrum)
	SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, OutputSpectrum)
END_SHADER_PARAMETER_STRUCT()

class FOceanBitReverseCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FOceanBitReverseCS);
	using FParameters = FOceanFFTParameters;
	SHADER_USE_PARAMETER_STRUCT(FOceanBitReverseCS, FGlobalShader);

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FOceanButterflyCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FOceanButterflyCS);
	using FParameters = FOceanFFTParameters;
	SHADER_USE_PARAMETER_STRUCT(FOceanButterflyCS, FGlobalShader);

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

// Sign correction + scale + choppiness, packs into two RGBA textures (OceanPack.usf)
class FOceanPackCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FOceanPackCS);
	SHADER_USE_PARAMETER_STRUCT(FOceanPackCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(FIntPoint, GridSize)
		SHADER_PARAMETER(float, Scale)
		SHADER_PARAMETER(float, Choppiness)
		SHADER_PARAMETER(float, DeltaTime)
		SHADER_PARAMETER(float, FoamDecayRate)
		SHADER_PARAMETER(float, JacobianThreshold)
		SHADER_PARAMETER(float, FoamMultiplier)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, HeightTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, SlopeTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, DisplacementTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, DerivativeTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, FoamTexture)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutputDisplacement)   // Dx, Dy, h, Dxy
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutputDerivatives)    // hx, hy, Dxx, Dyy
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, OutputMoments)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

struct FOceanMipCS : public FGlobalShader {
public:
	DECLARE_GLOBAL_SHADER(FOceanMipCS);
	SHADER_USE_PARAMETER_STRUCT(FOceanMipCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(FIntPoint, DestSize)
		SHADER_PARAMETER_RDG_TEXTURE_SRV(Texture2D<float4>, SourceMip)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(Texture2D<float4>, DestMip)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters) {
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

class FOceanFoamCS : public FGlobalShader
{
public:
	DECLARE_GLOBAL_SHADER(FOceanFoamCS);
	SHADER_USE_PARAMETER_STRUCT(FOceanFoamCS, FGlobalShader);

	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER(FIntPoint, GridSize)
		SHADER_PARAMETER(float, Scale)
		SHADER_PARAMETER(float, Choppiness)
		SHADER_PARAMETER(float, DeltaTime)
		SHADER_PARAMETER(float, FoamDecayRate)
		SHADER_PARAMETER(float, JacobianThreshold)
		SHADER_PARAMETER(float, FoamMultiplier)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, HeightTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, DerivativeTexture)
		SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, PrevFoam)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, OutputFoam)
	END_SHADER_PARAMETER_STRUCT()

	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};

// ===========================================================================
// Render-thread state: per-cascade noise, only touched on the render thread
// ===========================================================================

struct FOceanRenderState
{
	TArray<TRefCountPtr<IPooledRenderTarget>> Noise;
	TArray<TRefCountPtr<IPooledRenderTarget>> Foam;
};

// ===========================================================================
// Cascade settings
// ===========================================================================

USTRUCT(BlueprintType)
struct FOceanCascade
{
	GENERATED_BODY()

	// Metres. Cascades must be ordered largest first.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean", meta = (ClampMin = "1.0"))
	float PatchSize = 100.0f;

	// RGBA16f, Wrap: R = Dx, G = Dy, B = height, A = dDx/dy. Size = cascade resolution.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean")
	TObjectPtr<UTextureRenderTarget2D> RenderTarget;

	// RGBA16f, Wrap: R = dh/dx, G = dh/dy, B = dDx/dx, A = dDy/dy. Same size as RenderTarget.
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean")
	TObjectPtr<UTextureRenderTarget2D> DerivativeTarget;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean")
	TObjectPtr<UTextureRenderTarget2D> MomentTarget;
};



UCLASS()
class FFTWATERLEARN_API AOceanComputeDispatcher : public AActor
{
	GENERATED_BODY()
	
public:	
	// Sets default values for this actor's properties
	AOceanComputeDispatcher();

	UFUNCTION(BlueprintCallable, Category = "Ocean Compute")
	void RegenrateSpectrum();

	bool ValidateVariables() const;

	virtual void OnConstruction(const FTransform& Transform) override;

#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

	// ---- Cascades ---------------------------------------------------------

	// Largest patch first. The material samples up to 4.
	UPROPERTY(EditAnywhere, Category = "Ocean Compute|Cascades")
	TArray<FOceanCascade> Cascades;

	// Band boundary between cascade i and i+1 = CutoffFactor * 2pi / PatchSize[i+1]
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean Compute|Cascades", meta = (ClampMin = "1.0", ClampMax = "16.0"))
	float CascadeCutoffFactor = 6.0f;

	// Same seed + same time = same sea (repeatable scenarios)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean Compute|Cascades")
	int32 RandomSeed = 0;

	// ---- Environment ------------------------------------------------------

	// Water depth in metres. ~1000 = deep water
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Environment", meta = (ClampMin = "0.5"))
	float Depth = 1000.0f;

	// Fade waves shorter than this (metres). 0 = off
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Environment", meta = (ClampMin = "0.0"))
	float ShortWaveCutoff = 0.0f;

	// ------- Time ------------------------------------------------------------

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Time", meta = (ClampMin = "0.0", UIMax = "4.0"))
	float TimeScale = 1.0f;

	// Ocean clock in seconds (read-only, advances by DeltaTime * TimeScale)
	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Ocean Compute|Time")
	double OceanTime = 0.0;

	// Jump the ocean to a specific time, e.g. to sync with the simulation clock or replay a scenario
	UFUNCTION(BlueprintCallable, Category = "Ocean Compute|Time")
	void SetOceanTime(double NewTime) { OceanTime = FMath::Max(NewTime, 0.0); }

	// ---- Wind sea ---------------------------------------------------------

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean Compute|Wind Sea")
	bool bUseWindAndFetch = false;

	// m/s at 10 m height
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Wind Sea", meta = (ClampMin = "0.5", EditCondition = "bUseWindAndFetch"))
	float WindSpeed = 10.0f;

	// Kilometres of open water the wind has blown over
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Wind Sea", meta = (ClampMin = "0.1", EditCondition = "bUseWindAndFetch"))
	float FetchKm = 100.0f;

	// Significant wave height (m)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Wind Sea", meta = (ClampMin = "0.0", EditCondition = "!bUseWindAndFetch"))
	float WindHs = 2.0f;

	// Peak period (s)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Wind Sea", meta = (ClampMin = "1.0", EditCondition = "!bUseWindAndFetch"))
	float WindTp = 7.0f;

	// ~10 = standard Hasselmann, lower = confused sea, higher = long crests
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Wind Sea", meta = (ClampMin = "1.0", ClampMax = "100.0", EditCondition = "!bUseWindAndFetch"))
	float WindSpreadPeak = 10.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Ocean Compute|Wind Sea")
	bool bAutoWindGamma = true;

	// 1 = Pierson-Moskowitz, 3.3 = typical JONSWAP
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Wind Sea", meta = (ClampMin = "1.0", ClampMax = "10.0", EditCondition = "!bAutoWindGamma"))
	float WindGamma = 3.3f;

	// Degrees, 0 = +X, 90 = +Y
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Wind Sea", meta = (UIMin = "0", UIMax = "360"))
	float WindAngle = 0.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Wind Sea", meta = (ClampMin = "0.0", ClampMax = "1.0"))
	float WindDirectionality = 1.0;

	// ---- Swell ------------------------------------------------------------

	// Significant wave height (m). 0 = no swell
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Swell", meta = (ClampMin = "0.0"))
	float SwellHs = 0.0f;

	// Peak period (s). Typically 10-16 s
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Swell", meta = (ClampMin = "1.0"))
	float SwellTp = 12.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Swell", meta = (ClampMin = "1.0", ClampMax = "20.0"))
	float SwellGamma = 5.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Swell", meta = (UIMin = "0", UIMax = "360"))
	float SwellAngle = 30.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Swell", meta = (ClampMin = "1.0", ClampMax = "150.0"))
	float SwellSpreadPeak = 50.0f;

	// ---- Output -----------------------------------------------------------

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Output")
	float HeightScale = 1.0f;

	// Horizontal displacement toward crests. 0 = rounded, 1 = physical, >1 = sharper (may fold)
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Output", meta = (ClampMin = "0.0", ClampMax = "2.0"))
	float Chopiness = 1.0f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Output", meta = (ClampMin = "0.0", ClampMax = "10.0"))
	float FoamDecayRate = 0.4f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Output", meta = (ClampMin = "0.0", ClampMax = "3.0"))
	float JacobianThreshold = 0.8f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Interp, Category = "Ocean Compute|Output", meta = (ClampMin = "0.0", ClampMax = "10.0"))
	float FoamMultiplier = 3.0f;


	// ---- Resolved sea state (read-only) -----------------------------------

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Ocean Compute|Resolved")
	float EffectiveWindHs = 0.0f;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Ocean Compute|Resolved")
	float EffectiveWindTp = 7.0f;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Ocean Compute|Resolved")
	float EffectiveWindGamma = 1.0f;

	UPROPERTY(VisibleInstanceOnly, BlueprintReadOnly, Category = "Ocean Compute|Resolved")
	float EffectiveWindSpread = 10.0f;

protected:
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaTime) override;
	//virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;
	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

private:
	void ResolveSeaState();
	void ReleaseRenderState();

	TSharedPtr<FOceanRenderState, ESPMode::ThreadSafe> RenderState;
	bool bSpectrumReady = false;


};


