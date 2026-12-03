// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "RenderGraphResources.h"
#include "WeatherSimDispatch.generated.h"


BEGIN_SHADER_PARAMETER_STRUCT(FWeatherCommonParams, )
    SHADER_PARAMETER(FIntPoint, GridSize)
    SHADER_PARAMETER(float, CellSize)
    SHADER_PARAMETER(float, DeltaTime)
END_SHADER_PARAMETER_STRUCT()

#define WEATHER_CS(ClassName) \
    DECLARE_GLOBAL_SHADER(ClassName); \
    SHADER_USE_PARAMETER_STRUCT(ClassName, FGlobalShader); \
    static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& P) \
    { return IsFeatureLevelSupported(P.Platform, ERHIFeatureLevel::SM5); }

class FWeatherIsVelocityDim : SHADER_PERMUTATION_BOOL("FIELD_IS_VELOCITY");

class FWeatherAdvectCS : public FGlobalShader
{
public:
    WEATHER_CS(FWeatherAdvectCS)
        using FPermutationDomain = TShaderPermutationDomain<FWeatherIsVelocityDim>;
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER_STRUCT_INCLUDE(FWeatherCommonParams, Common)
        SHADER_PARAMETER(float, DtSign)
        SHADER_PARAMETER(float, Dissipation)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, VelocityIn)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, FieldIn)
        SHADER_PARAMETER_SAMPLER(SamplerState, LinearClamp)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D, FieldOut)
    END_SHADER_PARAMETER_STRUCT()
};

class FWeatherMacCormackCS : public FGlobalShader
{
public:
    WEATHER_CS(FWeatherMacCormackCS)
        using FPermutationDomain = TShaderPermutationDomain<FWeatherIsVelocityDim>;
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER_STRUCT_INCLUDE(FWeatherCommonParams, Common)
        SHADER_PARAMETER(float, Dissipation)
        SHADER_PARAMETER(float, MacCormackStrength)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, VelocityIn)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, FieldIn)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, FieldFwd)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D, FieldBwd)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D, FieldOut)
    END_SHADER_PARAMETER_STRUCT()
};

class FWeatherCurlCS : public FGlobalShader
{
public:
    WEATHER_CS(FWeatherCurlCS)
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER_STRUCT_INCLUDE(FWeatherCommonParams, Common)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, VelocityIn)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, CurlOut)
    END_SHADER_PARAMETER_STRUCT()
};

class FWeatherVorticityForceCS : public FGlobalShader
{
public:
    WEATHER_CS(FWeatherVorticityForceCS)
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER_STRUCT_INCLUDE(FWeatherCommonParams, Common)
        SHADER_PARAMETER(float, VorticityStrength)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, CurlIn)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, VelocityRW)
    END_SHADER_PARAMETER_STRUCT()
};

class FWeatherSplatCS : public FGlobalShader
{
public:
    WEATHER_CS(FWeatherSplatCS)
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER_STRUCT_INCLUDE(FWeatherCommonParams, Common)
        SHADER_PARAMETER(FVector2f, SplatCenter)
        SHADER_PARAMETER(float, SplatRadius)
        SHADER_PARAMETER(FVector2f, SplatForce)
        SHADER_PARAMETER(FVector4f, SplatScalar)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, VelocityRW)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, ScalarRW)
    END_SHADER_PARAMETER_STRUCT()
};

class FWeatherDivergenceCS : public FGlobalShader
{
public:
    WEATHER_CS(FWeatherDivergenceCS)
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER_STRUCT_INCLUDE(FWeatherCommonParams, Common)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, VelocityIn)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, DivergenceOut)
    END_SHADER_PARAMETER_STRUCT()
};

class FWeatherJacobiCS : public FGlobalShader
{
public:
    WEATHER_CS(FWeatherJacobiCS)
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER_STRUCT_INCLUDE(FWeatherCommonParams, Common)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, PressureIn)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, DivergenceIn)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float>, PressureOut)
    END_SHADER_PARAMETER_STRUCT()
};

class FWeatherSubtractGradientCS : public FGlobalShader
{
public:
    WEATHER_CS(FWeatherSubtractGradientCS)
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER_STRUCT_INCLUDE(FWeatherCommonParams, Common)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float>, PressureIn)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float2>, VelocityRW)
    END_SHADER_PARAMETER_STRUCT()
};

class FWeatherVisualizeCS : public FGlobalShader
{
public:
    WEATHER_CS(FWeatherVisualizeCS)
    BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
        SHADER_PARAMETER_STRUCT_INCLUDE(FWeatherCommonParams, Common)
        SHADER_PARAMETER(float, VisMaxSpeed)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float2>, VelocityIn)
        SHADER_PARAMETER_RDG_TEXTURE(Texture2D<float4>, ScalarIn)
        SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture2D<float4>, DebugOut)
    END_SHADER_PARAMETER_STRUCT()
};

struct FWeatherSimRenderState;
class UTextureRenderTarget2D;


UCLASS()
class FFTWATERLEARN_API AWeatherSimDispatch : public AActor
{
	GENERATED_BODY()
	
public:	
	// Sets default values for this actor's properties
	AWeatherSimDispatch();
    virtual void BeginPlay() override;
    virtual void Tick(float DeltaSeconds) override;
    UPROPERTY(EditAnywhere, Category = "Weather|Grid")   int32 GridResolution = 256;
    UPROPERTY(EditAnywhere, Category = "Weather|Grid")   float CellSizeMeters = 50.f;
    UPROPERTY(EditAnywhere, Category = "Weather|Solver") int32 PressureIterations = 40;
    UPROPERTY(EditAnywhere, Category = "Weather|Solver") float TimeScale = 60.f;        // sim sec per real sec
    UPROPERTY(EditAnywhere, Category = "Weather|Solver") float VelocityDamping = 0.001f; // 1/sim-sec
    UPROPERTY(EditAnywhere, Category = "Weather|Solver") float ScalarDamping = 0.002f;
    UPROPERTY(EditAnywhere, Category = "Weather|Solver") bool  bUseMacCormack = true;
    UPROPERTY(EditAnywhere, Category = "Weather|Solver", meta = (ClampMin = "0.0")) float VorticityStrength = 0.05f;
    UPROPERTY(EditAnywhere, Category = "Weather|Solver", meta = (ClampMin = "0.0")) float MacCormackStrength = 1.0f;

    UPROPERTY(EditAnywhere, Category = "Weather|Test")   FVector2D SplatPositionUV = FVector2D(0.2, 0.5);
    UPROPERTY(EditAnywhere, Category = "Weather|Test")   float SplatRadiusCells = 6.f;
    UPROPERTY(EditAnywhere, Category = "Weather|Test")   FVector2D SplatForce = FVector2D(0.5, 0.0); // m/s^2
    UPROPERTY(EditAnywhere, Category = "Weather|Test")   float SplatDye = 0.05f;
    UPROPERTY(EditAnywhere, Category = "Weather|Debug")  float VisMaxSpeed = 20.f;

    UPROPERTY(Transient, VisibleAnywhere, BlueprintReadOnly, Category = "Weather|Debug")
    TObjectPtr<UTextureRenderTarget2D> DebugRT;

private:
    TSharedPtr<FWeatherSimRenderState, ESPMode::ThreadSafe> RenderState;
};
