// Copyright Epic Games, Inc. All Rights Reserved.

#include "FFTWaterLearn.h"
#include "Modules/ModuleManager.h"
#include "Misc/Paths.h"
#include "ShaderCore.h"
#include "HAL/FileManager.h"

class FFFTWaterLearnModule : public FDefaultGameModuleImpl
{
public:
    virtual void StartupModule() override
    {
        const FString ShaderDirectory =
            FPaths::Combine(FPaths::ProjectDir(), TEXT("Shaders"));

        AddShaderSourceDirectoryMapping(
            TEXT("/OceanShader"),
            ShaderDirectory
        );

        const FString ShaderFile = FPaths::Combine(
            ShaderDirectory,
            TEXT("OceanCompute.usf")
        );

        UE_LOG(
            LogTemp,
            Display,
            TEXT("Ocean compute shader file exists: %s"),
            IFileManager::Get().FileExists(*ShaderFile) ? TEXT("YES") : TEXT("NO")
        );
    }
};

IMPLEMENT_PRIMARY_GAME_MODULE(
    FFFTWaterLearnModule,
    FFTWaterLearn,
    "FFTWaterLearn"
);