// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "ProceduralMeshComponent.h"
#include "KismetProceduralMeshLibrary.h"
#include "GlobalShader.h"
#include "ShaderParameterStruct.h"
#include "RenderGraphUtils.h"
#include "FFTWater.generated.h"

UCLASS()
class FFTWATERLEARN_API AFFTWater : public AActor
{
	GENERATED_BODY()
	
public:	
	// Sets default values for this actor's properties
	AFFTWater();

protected:
	// Called when the game starts or when spawned
	virtual void BeginPlay() override;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UProceduralMeshComponent> Mesh;

	UPROPERTY(EditAnywhere, Category = "FFT")
	int SampleCount = 64;

	UPROPERTY(EditAnywhere, Category = "FFT")
	float DomainLength = 1000.0f;

	UPROPERTY(EditAnywhere, Category = "FFT")
	float Amplitude = 100.0f;

	UPROPERTY(EditAnywhere, Category = "FFT")
	int32 WaveMode = 2;


	double ElapsedTime = 0.0;
	
	TArray<FVector2D> InitialSpectrum;

	TArray<FVector> OceanVertices;
	TArray<FVector2D> OceanUVs;
	TArray<int32> OceanTriangles;


	void GenerateWave();

	void BuildOceanMesh(const TArray<float>& Heights, int32 N, float Spacing);
	void FFT2DWaves();

	void AddSwellMode(
		TArray<FVector2D>& Spectrum,
		int32 N,
		int32 KX,
		int32 KZ,
		double AmplitudeCm,
		double phase
	);

	void GenerateSwellSpectrum2D(
		TArray<FVector2D>& Specturm,
		int32 N
	);

	void GenerateWindSwellSpectrum2D(
		TArray<FVector2D>& Spectrum,
		int32 N
	);

	double PhillpsSpectrum(
		double KX,
		double KY,
		double WindX,
		double WindY,
		double WindSpeed,
		double A
	);

	void GeneratePhillipSpectrum(
		TArray<FVector2D>& Spectrum,
		int32 N,
		double PatchLengthMeters,
		double WindSpeed,
		double WindX,
		double WindY,
		double PhillipsA
	);

	void EvolveSpectrum(
		TArray<FVector2D>& Spectrum,
		int32 N,
		double PatchMeterLength,
		double TimeSeconds,
		double WindX,
		double WindY
	);

	void InitializeOceanMesh(int32 N, float Spacing);

	void UpdateOceanMesh(const TArray<float>& Heights, int32 N);

	double RandomGaussian();

	void RunWaveShader(int32 GridResolution, float currentTime, UTextureRenderTarget2D* RenderTarget);


public:	
	// Called every frame
	virtual void Tick(float DeltaTime) override;

};
