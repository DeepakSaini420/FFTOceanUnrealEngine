// Fill out your copyright notice in the Description page of Project Settings.


#include "AOceanGridActor.h"
#include "ProceduralMeshComponent.h"
#include "Materials/MaterialInterface.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"

// Sets default values
AAOceanGridActor::AAOceanGridActor()
{
 	// Set this actor to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;

	Mesh = CreateDefaultSubobject<UProceduralMeshComponent>(TEXT("Ocean Mesh"));
	RootComponent = Mesh;

	Mesh->SetCastShadow(false);
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetMobility(EComponentMobility::Movable);

}

void AAOceanGridActor::OnConstruction(const FTransform& Transform) {
	Super::OnConstruction(Transform);

	if (Mesh && Mesh->GetNumSections() == 0) {
		GenrateGrid();
	}
}


void AAOceanGridActor::GenrateGrid() {

	if (!Mesh) {
		return;
	}

	QuadPerSide = FMath::Clamp(int32(FMath::RoundUpToPowerOfTwo(uint32(FMath::Max(QuadPerSide, 16)))), 16, 512);

	Mesh->ClearAllMeshSections();

	const float Extent0 = QuadPerSide * 0.5 * BaseSpacing;

	const float ViewCm = ViewDistance * 100.0f;

	NumLevels = 1;
	while (Extent0 * float(1 << (NumLevels - 1)) < ViewCm && NumLevels < 20)
	{
		++NumLevels;
	}

	NumTriangles = 0;
	for (int32 Level = 0; Level < NumLevels; ++Level)
	{
		BuildLevel(Level);
		Mesh->SetMaterial(Level, Material);
	}

	InnerExtent = Extent0 / 100.0f;
	OuterExtent = Extent0 * float(1 << (NumLevels - 1)) / 100.0f;
}

void AAOceanGridActor::BuildLevel(int32 Level)
{
    const int32 N = QuadPerSide;
    const int32 Half = N / 2;
    const int32 HoleHalf = (Level == 0) ? 0 : N / 4;           // hole = previous level's area
    const float Spacing = BaseSpacing * float(1 << Level);     // cm
    const float Extent = Half * Spacing;                      // outer half-size (cm)
    const int32 Row = N + 1;

    TArray<FVector>          Vertices;
    TArray<int32>            Triangles;
    TArray<FVector>          Normals;
    TArray<FVector2D>        UV0;
    TArray<FVector2D>        UV1;
    TArray<FProcMeshTangent> Tangents;

    Vertices.Reserve(Row * Row);
    Normals.Reserve(Row * Row);
    UV0.Reserve(Row * Row);
    UV1.Reserve(Row * Row);
    Tangents.Reserve(Row * Row);
    Triangles.Reserve(N * N * 6);

    for (int32 j = 0; j <= N; ++j)
    {
        for (int32 i = 0; i <= N; ++i)
        {
            const float X = (i - Half) * Spacing;
            const float Y = (j - Half) * Spacing;

            Vertices.Add(FVector(X, Y, 0.0f));
            Normals.Add(FVector::UpVector);
            Tangents.Add(FProcMeshTangent(1.0f, 0.0f, 0.0f));
            UV0.Add(FVector2D(X, Y) / 100.0);           // local metres (debug)
            UV1.Add(FVector2D(Spacing, Extent));        // read by the material for snapping and morphing
        }
    }

    for (int32 j = 0; j < N; ++j)
    {
        for (int32 i = 0; i < N; ++i)
        {
            const int32 QX = i - Half;
            const int32 QY = j - Half;

            // Skip the inner area, which the finer level covers
            const bool bInHole = HoleHalf > 0 &&
                QX >= -HoleHalf && QX < HoleHalf &&
                QY >= -HoleHalf && QY < HoleHalf;

            if (bInHole)
            {
                continue;
            }

            const int32 V00 = j * Row + i;
            const int32 V10 = V00 + 1;
            const int32 V01 = V00 + Row;
            const int32 V11 = V01 + 1;

            // Clockwise seen from above (UE front face)
            Triangles.Add(V00); Triangles.Add(V01); Triangles.Add(V10);
            Triangles.Add(V10); Triangles.Add(V01); Triangles.Add(V11);
        }
    }

    Mesh->CreateMeshSection_LinearColor(Level, Vertices, Triangles, Normals,
        UV0, UV1, TArray<FVector2D>(), TArray<FVector2D>(),
        TArray<FLinearColor>(), Tangents, false);

    NumTriangles += Triangles.Num() / 3;
}

void AAOceanGridActor::Tick(float DeltaTime)
{
    Super::Tick(DeltaTime);

    UWorld* World = GetWorld();
    if (!World)
    {
        return;
    }

    FVector CameraLocation;
    bool bHasCamera = false;

    // In Play: the player camera, this frame
    if (APlayerController* PC = World->GetFirstPlayerController())
    {
        if (PC->PlayerCameraManager)
        {
            CameraLocation = PC->PlayerCameraManager->GetCameraLocation();
            bHasCamera = true;
        }
    }

    // In the editor viewport (or no player): the last rendered view
    if (!bHasCamera && World->ViewLocationsRenderedLastFrame.Num() > 0)
    {
        CameraLocation = World->ViewLocationsRenderedLastFrame[0];
        bHasCamera = true;
    }

    if (bHasCamera)
    {
        // Follow continuously; the material snaps each level to its own world grid
        SetActorLocation(FVector(CameraLocation.X, CameraLocation.Y, SeaLevel));
    }
}
// Called when the game starts or when spawned
void AAOceanGridActor::BeginPlay()
{
	Super::BeginPlay();
	
}
