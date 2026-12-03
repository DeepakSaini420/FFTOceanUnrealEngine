// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "AOceanGridActor.generated.h"


class UProceduralMeshComponent;
class UMaterialInterface;

UCLASS()
class FFTWATERLEARN_API AAOceanGridActor : public AActor
{
	GENERATED_BODY()
	
public:	
	// Sets default values for this actor's properties
	AAOceanGridActor();

	virtual void Tick(float DeltaTime) override;
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual bool ShouldTickIfViewportsOnly() const override { return bFollowCameraInEditor; }

	UFUNCTION(CallInEditor, BlueprintCallable, Category = "Ocean Grid")
	void GenrateGrid();

	UPROPERTY(VisibleAnywhere, Category = "Ocean Grid")
	TObjectPtr<UProceduralMeshComponent> Mesh;

	UPROPERTY(EditAnywhere, Category = "Ocean Grid")
	TObjectPtr<UMaterialInterface> Material;

	UPROPERTY(EditAnywhere, Category = "Ocean Grid|Layout", meta = (ClampMin = "16", ClampMax = "512"))
	int32 QuadPerSide = 128;

	UPROPERTY(EditAnywhere, Category = "Ocean Grid|Layout", meta=(ClampMin = "5.0"))
	float BaseSpacing = 50.0f;

	UPROPERTY(EditAnywhere, Category = "Ocean Grid|Layout", meta = (ClampMin = "100.0"))
	float ViewDistance = 20000.0f;

	UPROPERTY(EditAnywhere, Category = "Ocean Grid|Follow")
	bool bFollowCameraInEditor = true;

	UPROPERTY(EditAnywhere, Category = "Ocean Grid|Follow")
	float SeaLevel = 0.0;

	UPROPERTY(VisibleInstanceOnly, Category = "Ocean Grid|Stats")
	int32 NumLevels = 0.0;

	UPROPERTY(VisibleInstanceOnly, Category = "Ocean Grid|Stats")
	int32 NumTriangles = 0.0;

	UPROPERTY(VisibleInstanceOnly, Category = "Ocean Grid|Stats")
	float InnerExtent = 0.0f;

	UPROPERTY(VisibleInstanceOnly, Category = "Ocean Grid|Stats")
	float OuterExtent = 0.0f;

protected:
	// Called when the game starts or when spawned
	virtual void BeginPlay() override;

public:	

	void BuildLevel(int32 Level);
	// Called every frame
	//virtual void Tick(float DeltaTime) override;

};
