// Fill out your copyright notice in the Description page of Project Settings.


#include "FFTWater.h"
#include "KismetProceduralMeshLibrary.h"
#include "ProceduralMeshComponent.h"


// Sets default values
AFFTWater::AFFTWater()
{
 	// Set this actor to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
	PrimaryActorTick.bCanEverTick = true;

	Mesh = CreateDefaultSubobject<UProceduralMeshComponent>(
		TEXT("OceanSliceMesh")
	);

	SetRootComponent(Mesh.Get());


}


static void DirectIDFT(const TArray<FVector2D>& Input, TArray<FVector2D>& Output) {
	const int32 N = Input.Num();
	Output.Init(FVector2D::ZeroVector, N);

	for (int32 n = 0; n < N; ++n) {
		double RealSum = 0.0f;
		double ImageSum = 0.0f;

		for (int32 k = 0; k < N; ++k) {
			const double Angle = 2.0 * PI * double(k) * double(n) / double(N);

			const double C = FMath::Cos(Angle);
			const double S = FMath::Sin(Angle);

			const double A = Input[k].X;
			const double B = Input[k].Y;

			RealSum += A * C - B * S;
			ImageSum += A * S + B * C;

		}

		Output[n] = FVector2D(
			RealSum / double(N),
			ImageSum / double(N)
		);
	}
}



static void InverseFFT(TArray<FVector2D>& Data)
{
	const int32 N = Data.Num();

	if (N < 2 || (N & (N - 1)) != 0)
	{
		UE_LOG(LogTemp, Error,
			TEXT("InverseFFT requires a power-of-two size."));
		return;
	}

	// Stage 1: Bit-reversal permutation.
	int32 j = 0;

	for (int32 i = 1; i < N; ++i)
	{
		int32 bit = N >> 1;

		while (j & bit)
		{
			j ^= bit;
			bit >>= 1;
		}

		j ^= bit;

		if (i < j)
		{
			Swap(Data[i], Data[j]);
		}
	}

	// Stage 2: Butterfly operations.
	for (int32 Length = 2; Length <= N; Length <<= 1)
	{
		const int32 Half = Length / 2;
		const double Angle = 2.0 * PI / double(Length);

		const FVector2D WStep(
			FMath::Cos(Angle),
			FMath::Sin(Angle)
		);

		for (int32 Start = 0; Start < N; Start += Length)
		{
			FVector2D W(1.0, 0.0);

			for (int32 k = 0; k < Half; ++k)
			{
				const int32 EvenIndex = Start + k;
				const int32 OddIndex = EvenIndex + Half;

				const FVector2D A = Data[EvenIndex];
				const FVector2D B = Data[OddIndex];

				// Complex multiplication: B * W.
				const FVector2D WB(
					B.X * W.X - B.Y * W.Y,
					B.X * W.Y + B.Y * W.X
				);

				Data[EvenIndex] = A + WB;
				Data[OddIndex] = A - WB;

				// Advance the complex rotation.
				W = FVector2D(
					W.X * WStep.X - W.Y * WStep.Y,
					W.X * WStep.Y + W.Y * WStep.X
				);
			}
		}
	}

	// Normalize the inverse transform.
	for (FVector2D& Value : Data)
	{
		Value /= double(N);
	}
}

static void GenerateSimpleSpectrum2D(
	TArray<FVector2D>& Spectrum,
	int32 N
) {
	Spectrum.Init(FVector2D::ZeroVector, N * N);

	TArray<bool> visited;
	visited.Init(false, N * N);

	for (int32 Z = 0; Z < N; ++Z) {
		for (int32 X = 0; X < N; ++X) {
			const int32 index = Z * N + X;

			if (visited[index]) continue;

			const int32 PartnerX = (N - X) % N;
			const int32 PartnerZ = (N - Z) % N;

			const int32 PartnerIndex = PartnerZ * N + PartnerX;

			visited[index] = true;
			visited[PartnerIndex] = true;

			if (X == 0 && Z == 0) continue;

			const int32 FX = (X <= N / 2) ? X : X - N;
			const int32 FZ = (Z <= N / 2) ? Z : Z - N;

			const double KSquared = double(FX * FX + FZ * FZ);

			const double Magnitude = 100.0 / (1.0 + KSquared);

			if (index == PartnerIndex) {
				Spectrum[index] = FVector2D(FMath::RandBool() ? Magnitude : -Magnitude, 0.0);
				continue;
			}

			const double phase = FMath::FRandRange(0.0f, 2.0f * PI);

			const double Real = Magnitude * FMath::Cos(phase);

			const double Imag = Magnitude * FMath::Sin(phase);

			Spectrum[index] = FVector2D(Real, Imag);

			Spectrum[PartnerIndex] = FVector2D(Real, -Imag);

		}
	}
}

void AFFTWater::GeneratePhillipSpectrum(
	TArray<FVector2D>& Spectrum,
	int32 N,
	double PatchLengthMeters,
	double WindSpeed,
	double WindX,
	double WindY,
	double PhillipsA
) {
	Spectrum.Init(FVector2D::ZeroVector, N * N);

	TArray<bool> Visisted;
	Visisted.Init(false, N * N);

	constexpr double gravity = 9.81;

	const double DeltaKX = 2.0 * PI / PatchLengthMeters;
	const double DeltaKY = 2.0 * PI / PatchLengthMeters;

	const double DeltaKArea = DeltaKX * DeltaKY;

	const double WindLength = WindSpeed * WindSpeed / gravity;

	const double WindMangintude = FMath::Sqrt(WindX * WindX + WindY * WindY);

	if (WindMangintude < 1.e-8 || WindMangintude <= 0.0) {
		return;
	}

	WindX /= WindMangintude;
	WindY /= WindMangintude;

	for (int32 Y = 0; Y < N; ++Y) {
		for (int X = 0; X < N; ++X) {
			const int32 index = Y * N + X;

			if (Visisted[index]) continue;

			const int32 MirrorX = (N - X) % N;
			const int32 MirrorY = (N - Y) % N;

			const int32 MirrorIndex = MirrorY * N + MirrorX;

			Visisted[index] = true;
			Visisted[MirrorIndex] = true;

			if (X == 0 && Y == 0) {
				continue;
			}

			const int32 MX = (X <= N / 2) ? X : X - N;
			const int32 MY = (Y <= N / 2) ? Y : Y - N;

			if (FMath::Abs(MX) == N / 2 || FMath::Abs(MY) == N / 2) {
				continue;
			}

			const double KX = DeltaKX * double(MX);
			const double KY = DeltaKY * double(MY);

			const double KSquared = KX * KX + KY * KY;

			if (KSquared < 1.e-12) {
				continue;
			}

			const double K = FMath::Sqrt(KSquared);

			const double KDotW = (KX * WindX + KY * WindY) / K;

			const double DirectionalWeight = KDotW * KDotW;

			const double LongWaveSuppression = FMath::Exp(
				-1.0 /
				(KSquared * WindLength * WindLength)
			);

			const double KFourth = KSquared * KSquared;

			const double P = PhillipsA * LongWaveSuppression * DirectionalWeight / KFourth;

			if (P < 0.0) {
				continue;
			}

			const double BinVariance = P * DeltaKArea;

			const double GaussianReal = RandomGaussian();
			const double GaussianImag = RandomGaussian();

			const double ScaleMeters = FMath::Sqrt(BinVariance * 0.5);

			const double RealMeters = GaussianReal * ScaleMeters;
			const double ImageMeters = GaussianImag * ScaleMeters;

			const double FFTScale = double(N) * double(N) * 100.0;

			const FVector2D Coefficient(
				RealMeters * FFTScale,
				ImageMeters * FFTScale
			);

			if (index == MirrorIndex) {
				Spectrum[index] = FVector2D(
					Coefficient.X, 0.0
				);
			}
			else {
				Spectrum[index] = Coefficient;

				Spectrum[MirrorIndex] = FVector2D(
					Coefficient.X,
					-Coefficient.Y
				);
			}
		}
	}
}

static void InverseFFT2D(TArray<FVector2D>& Data, int32 N) {
	if (N < 2 || (N & (N - 1)) != 0 || Data.Num() != N * N) {
		UE_LOG(LogTemp, Error, TEXT("InverseFFT2D: Invalid Grid Size or data length."));
		return;
	}

	TArray<FVector2D> Line;
	Line.SetNum(N);

	for (int32 Z = 0; Z < N; ++Z) {

		for (int32 X = 0; X < N; ++X) {
			Line[X] = Data[Z * N + X];
		}

		InverseFFT(Line);

		for (int32 X = 0; X < N; ++X) {
			Data[Z * N + X] = Line[X];
		}

	}

	for (int32 X = 0; X < N; ++X) {
		for (int32 Z = 0; Z < N; ++Z) {
			Line[Z] = Data[Z * N + X];
		}

		InverseFFT(Line);

		for (int32 Z = 0; Z < N; ++Z) {
			Data[Z * N + X] = Line[Z];
		}
	}

}

static void DirectIDFT2D(
	const TArray<FVector2D>& Input,
	TArray<FVector2D>& Output,
	int32 N
) {
	Output.Init(FVector2D::ZeroVector, N * N);

	for (int32 Z = 0; Z < N; ++Z) {
		for (int32 X = 0; X < N; ++X) {
			double RealSum = 0.0f;
			double ImagSum = 0.0f;

			for (int KZ = 0; KZ < N; ++KZ) {
				for (int KX = 0; KX < N; ++KX) {
					const double Angle = 2.0 * PI * (double(KX * X) + double(KZ * Z)) / double(N);

					const double C = FMath::Cos(Angle);
					const double S = FMath::Sin(Angle);

					const FVector2D H = Input[KZ * N + KX];

					RealSum += double(H.X) * C - double(H.Y) * S;
					ImagSum += double(H.X) * S + double(H.Y) * C;

				}
			}

			const double Normalization = double(N) * double(N);

			Output[Z * N + X] = FVector2D(
				RealSum / Normalization,
				ImagSum / Normalization
			);
		}
	}
}


static void TestInverseFFT2D()
{
	const int32 N = 4;

	TArray<FVector2D> Original;
	Original.SetNum(N * N);

	// Deterministic complex values for repeatable testing.
	for (int32 Z = 0; Z < N; ++Z)
	{
		for (int32 X = 0; X < N; ++X)
		{
			const int32 I = Z * N + X;

			Original[I] = FVector2D(
				double(I + 1),
				double((I % 3) - 1)
			);
		}
	}

	// Slow, direct mathematical reference.
	TArray<FVector2D> Reference;
	DirectIDFT2D(Original, Reference, N);

	// Our fast, two-pass FFT.
	TArray<FVector2D> FFTResult = Original;
	InverseFFT2D(FFTResult, N);

	double MaxRealError = 0.0;
	double MaxImagError = 0.0;

	for (int32 I = 0; I < N * N; ++I)
	{
		MaxRealError = FMath::Max(
			MaxRealError,
			FMath::Abs(
				double(Reference[I].X) -
				double(FFTResult[I].X)
			)
		);

		MaxImagError = FMath::Max(
			MaxImagError,
			FMath::Abs(
				double(Reference[I].Y) -
				double(FFTResult[I].Y)
			)
		);
	}

	UE_LOG(
		LogTemp,
		Display,
		TEXT("2D FFT Validation: N=%d, Max real error=%.9f, Max imaginary error=%.9f"),
		N,
		MaxRealError,
		MaxImagError
	);
}


void AFFTWater::BuildOceanMesh(const TArray<float>& Heights, int32 N, float Spacing) {
	if (N < 2 || Heights.Num() != N * N) {
		UE_LOG(LogTemp, Error, TEXT("BuildOceanMesh: Invalid HeightMap"));
		return;
	}

	TArray<FVector> Vertices;
	TArray<int32> Traingles;
	TArray<FVector2D> UVs;
	TArray<FVector> Normals;
	TArray<FProcMeshTangent> Tangents;
	TArray<FColor> Colors;

	Vertices.Reserve(N * N);
	UVs.Reserve(N * N);

	for (int32 Z = 0; Z < N; ++Z) {
		for (int X = 0; X < N; ++X) {
			const int32 Index = Z * N + X;

			Vertices.Add(FVector(
				X * Spacing,
				Z * Spacing,
				Heights[Index]));

			UVs.Add(FVector2D(
				float(X) / float(N - 1),
				float(Z) / float(N - 1)
			));
		}
	}

	for (int32 Z = 0; Z < N - 1; ++Z)
	{
		for (int32 X = 0; X < N - 1; ++X)
		{
			const int32 A = Z * N + X;
			const int32 B = A + 1;
			const int32 C = A + N;
			const int32 D = C + 1;

			// Triangle 1
			Traingles.Add(A);
			Traingles.Add(C);
			Traingles.Add(B);

			// Triangle 2
			Traingles.Add(B);
			Traingles.Add(C);
			Traingles.Add(D);
		}
	}

	/*UKismetProceduralMeshLibrary::CalculateTangentsForMesh(
		Vertices,
		Traingles,
		UVs,
		Normals,
		Tangents
	);*/

	// Let Unreal calculate normals and tangents.
	Mesh->CreateMeshSection(
		0,
		Vertices,
		Traingles,
		Normals,
		UVs,
		Colors,
		Tangents,
		true
	);


}

double AFFTWater::RandomGaussian() {
	const double U1 = FMath::Max(double(FMath::FRand()), 1.e-7);

	const double U2 = double(FMath::FRand());

	return FMath::Sqrt(-2.0 * FMath::Loge(U1)) * FMath::Cos(2.0 * PI * U2);
	;
}

void AFFTWater::FFT2DWaves() {
	const int N = 128;

	const float DebugHeightScale = 100000.0f;

	TArray<FVector2D> Spectrum;
	//GenerateSimpleSpectrum2D(Spectrum, N);

	//GenerateWindSwellSpectrum2D(Spectrum, N);

	GeneratePhillipSpectrum(
		Spectrum,
		N,
		100.0,
		10.0,
		1.0,
		0.0,
		0.0001
	);


	//GenerateSwellSpectrum2D(Spectrum, N);

	InverseFFT2D(Spectrum, N);

	double MinHeight = DBL_MAX;
	double MaxHeight = -DBL_MAX;
	double SumSquared = 0.0;

	for (const FVector2D& value : Spectrum) {
		const double H = value.X;

		MinHeight = FMath::Min(MinHeight, double(H));
		MaxHeight = FMath::Max(MaxHeight, double(H));

		SumSquared += H * H;

	}

	const double RMSHeight = FMath::Sqrt(SumSquared / double(N * N));

	const double CurrentRange = MaxHeight - MinHeight;

	const double TargetRangeCm = 100.0;

	const double Scale = CurrentRange > 1.e-8 ? TargetRangeCm / CurrentRange : 1.0;

	TArray<float> Heights;
	Heights.SetNum(N * N);

	double MaxImaginary = 0.0;

	for (int I = 0; I < N * N; ++I) {
		//Heights[I] = float(Spectrum[I].X * Scale);
		Heights[I] = Spectrum[I].X;

		MinHeight = FMath::Min(
			MinHeight,
			double(Spectrum[I].X)
		);

		MaxHeight = FMath::Max(
			MaxHeight,
			double(Spectrum[I].X)
		);

		MaxImaginary = FMath::Max(
			MaxImaginary,
			FMath::Abs(double(Spectrum[I].Y))
		);
	}

	//UE_LOG(LogTemp, Display, TEXT("2D Ocean: N=%d, Max Imaginary Height=%.9f"), N, MaxImaginary);
	UE_LOG(LogTemp, Display, TEXT("Phillips Ocean, Min=%.4f cm, Max=%.4f cm, Range=%.4f cm, MaxImag=%.9f"), MinHeight, MaxHeight, MaxHeight - MinHeight, MaxImaginary);

	BuildOceanMesh(Heights, N, 10000.0f / float(N - 1));
}

void AFFTWater::AddSwellMode(
	TArray<FVector2D>& Spectrum,
	int32 N,
	int32 KX,
	int32 KZ,
	double AmplitudeCm,
	double phase
) {
	const int32 X = ((KX % N) + N) % N;
	const int32 Z = ((KZ % N) + N) % N;

	const int32 MirrorX = (N - X) % N;
	const int32 MirrorZ = (N - Z) % N;

	const int32 Index = Z * N + X;
	const int32 MirrorIndex = MirrorZ * N + MirrorX;

	const double Magnitude = double(N) * double(N) * AmplitudeCm * 0.5;

	const double Real = Magnitude * FMath::Cos(phase);
	const double Imag = Magnitude * FMath::Sin(phase);

	Spectrum[Index] += FVector2D(Real, Imag);

	if (Index == MirrorIndex) {
		Spectrum[Index].Y = 0.0;
	}
	else {
		Spectrum[MirrorIndex] += FVector2D(Real, -Imag);
	}
}

void AFFTWater::GenerateSwellSpectrum2D(
	TArray<FVector2D>& Specturm,
	int32 N
) {
	Specturm.Init(FVector2D::ZeroVector, N * N);

	AddSwellMode(Specturm, N, 1, 0, 80.0, FMath::FRandRange(0.0f, 2.0f * PI));

	AddSwellMode(Specturm, N, 2, 0, 35.0, FMath::FRandRange(0.0f, 2.0f * PI));

	AddSwellMode(Specturm, N, 1, 1, 25.0, FMath::FRandRange(0.0f, 2.0f * PI));

	AddSwellMode(Specturm, N, 2, 1, 15.0, FMath::FRandRange(0.0f, 2.0f * PI));
}

void AFFTWater::GenerateWindSwellSpectrum2D(
	TArray<FVector2D>& Spectrum,
	int32 N)
{
	Spectrum.Init(FVector2D::ZeroVector, N * N);

	TArray<bool> Visited;
	Visited.Init(false, N * N);

	// Wind direction along Unreal +X.l
	const double WindX = 0.0;
	const double WindY = 1.0;

	// Higher values concentrate energy closer to the wind axis.
	const double DirectionExponent = 4.0;

	// Maximum cosine-wave amplitude in centimeters.
	const double BaseAmplitudeCm = 10.0;

	for (int32 Y = 0; Y < N; ++Y)
	{
		for (int32 X = 0; X < N; ++X)
		{
			const int32 Index = Y * N + X;

			if (Visited[Index])
			{
				continue;
			}

			// Conjugate partner: (-kx, -ky), wrapped into the grid.
			const int32 MirrorX = (N - X) % N;
			const int32 MirrorY = (N - Y) % N;
			const int32 MirrorIndex = MirrorY * N + MirrorX;

			Visited[Index] = true;
			Visited[MirrorIndex] = true;

			// Remove the DC component (mean height).
			if (X == 0 && Y == 0)
			{
				continue;
			}

			// Convert wrapped array indices to signed frequency bins.
			const int32 MX = (X <= N / 2) ? X : X - N;
			const int32 MY = (Y <= N / 2) ? Y : Y - N;

			// Nyquist modes are self-conjugate and not needed
			// for this broad-swell demonstration.
			if (FMath::Abs(MX) == N / 2 ||
				FMath::Abs(MY) == N / 2)
			{
				continue;
			}

			const double KX = 2.0 * PI * double(MX) / 100.0;
			const double KY = 2.0 * PI * double(MY) / 100.0;
			const double KLength = FMath::Sqrt(KX * KX + KY * KY);

			if (KLength <= 1.e-8)
			{
				continue;
			}

			// Directional alignment with the wind.
			const double Dot =
				(KX * WindX + KY * WindY) / KLength;

			// Absolute value preserves conjugate symmetry:
			// this static surface favors the X axis, not a travel sign.
			const double Alignment = FMath::Abs(Dot);

			const double DirectionWeight =
				FMath::Pow(Alignment, DirectionExponent);

			// Keep the longer wavelengths dominant.
			const double ModeNumber =
				FMath::Sqrt(double(MX * MX + MY * MY));

			const double WavelengthWeight =
				1.0 / (1.0 + 0.5 * (ModeNumber - 1.0));

			// This is a handcrafted amplitude envelope, not a
			// physically calibrated ocean energy spectrum.
			const double AmplitudeCm =
				BaseAmplitudeCm *
				DirectionWeight *
				WavelengthWeight;

			if (AmplitudeCm <= 1.e-6)
			{
				continue;
			}

			const double Phase =
				FMath::FRandRange(0.0f, 2.0f * PI);

			AddSwellMode(
				Spectrum,
				N,
				MX,
				MY,
				AmplitudeCm,
				Phase
			);
		}
	}
}

double AFFTWater::PhillpsSpectrum(
	double KX,
	double KY,
	double WindX,
	double WindY,
	double WindSpeed,
	double A
) {
	constexpr double Gravity = 9.81;

	const double KSquared = KX * KX + KY * KY;

	if (KSquared < 1.e-12 || WindSpeed <= 0.8) {
		return 0.0;
	}

	const double K = FMath::Sqrt(KSquared);

	const double WindLength = WindSpeed * WindSpeed / Gravity;

	const double WindMagnitude = FMath::Sqrt(WindX * WindX + WindY * WindY);

	if (WindMagnitude < 1.e-8) {
		return 0.0;
	}

	const double WX = WindX / WindMagnitude;
	const double WY = WindY / WindMagnitude;

	const double KDotW = (KX * WX + KY * WY) / K;

	const double DirectionalWeight = KDotW * KDotW;

	const double LongWaveSuppression = FMath::Exp(-1.0 / (KSquared * WindLength * WindLength));

	const double KFourth = KSquared * KSquared;

	return A * LongWaveSuppression * DirectionalWeight / KFourth;
}


void AFFTWater::GenerateWave() {
	const int32 N = FMath::Max(8, SampleCount);

	TArray<FVector2D> H;
	H.Init(FVector2D::ZeroVector, N);

	const double L = double(DomainLength) / 100.0;

	const double DeltaK = 2.0 * PI / L;

	const double PeakK = 1.2;
	const double BandWidth = 0.8;
	const double PeakDensity = 0.8;

	for (int m = 1; m < N / 2; ++m) {
		const double K = 2.0 * PI * double(m) / L;

		const double D = (K - PeakK) / BandWidth;

		const double S = PeakDensity * FMath::Exp(-0.5 * D * D);

		const double Variance = S * DeltaK;

		const double AmplitudeMeters = FMath::Sqrt(2.0 * Variance);

		const double AmplitudeCm = AmplitudeMeters * 100.0;

		const double CoeffMagnitude = double(N) * AmplitudeCm * 0.5;

		const double Phase = FMath::FRandRange(0.0f, 2.0f * PI);

		H[m] = FVector2D(
			CoeffMagnitude * FMath::Cos(Phase),
			CoeffMagnitude * FMath::Sin(Phase)
		);

		H[N - m] = FVector2D(H[m].X, -H[m].Y);
	}

	const TArray<FVector2D> OrignalH = H;

	TArray<FVector2D> Refrence;
	DirectIDFT(OrignalH, Refrence);

	TArray<float> Heights;

	/*const int32 M = FMath::Clamp(WaveMode, 1, N / 2 - 1);

	H[M] = FVector2D(N * Amplitude * 0.5, 0.0f);
	H[N - M] = FVector2D(N * Amplitude * 0.5, 1.0f);*/

	TArray<FVector2D> FFTResult = OrignalH;
	InverseFFT(FFTResult);

	InverseFFT2D(FFTResult, 4);

	double MaxRealError = 0.0f;
	double MaxImageError = 0.0f;


	for (int32 n = 0; n < N; ++n) {
		MaxRealError = FMath::Max(
			MaxRealError,
			FMath::Abs(double(Refrence[n].X) - double(FFTResult[n].X)));

		MaxImageError = FMath::Max(
			MaxImageError,
			FMath::Abs(
				double(Refrence[n].Y) - double(Refrence[n].Y)
			)
		);
	}

	UE_LOG(LogTemp, Display, TEXT("FFT Validation: N=%d, Max real Error=%.9f, Max imaginary error=%.9f"), N, MaxRealError, MaxImageError);


	/*for (int n = 0; n < N; ++n) {
		double sum = 0.0;

		for (int32 k = 0; k < N; ++k) {
			const double angle = 2.0 * PI * double(k) * double(n) / double(N);

			sum += H[k].X * FMath::Cos(angle) - H[k].Y * FMath::Sin(angle);
		}

		Heights[n] = float(sum / double(N));
	}*/


	TArray<FVector> Vertices;
	TArray<int32> Traingles;
	TArray<FVector> Normals;
	TArray<FVector2D> UVs;
	TArray<FColor> Colors;
	TArray<FProcMeshTangent> Tangents;

	for (int32 n = 0; n < N; ++n) {
		const float x = DomainLength * float(n) / float(N);

		Vertices.Add(FVector(x, 0.0f, Heights[n]));
		Vertices.Add(FVector(x, 0.0f, 0.0f));

		UVs.Add(FVector2D(float(n) / float(N), 0.0f));
		UVs.Add(FVector2D(float(n) / float(N), 1.0f));
	}

	for (int32 n = 0; n < N - 1; ++n) {
		const int32 A = 2 * n;
		const int32 B = A + 1;
		const int32 C = A + 2;
		const int32 D = A + 3;

		Traingles.Add(A);
		Traingles.Add(C);
		Traingles.Add(B);

		Traingles.Add(B);
		Traingles.Add(C);
		Traingles.Add(D);
	}

	Mesh->CreateMeshSection(
		0, Vertices, Traingles, Normals, UVs, Colors, Tangents, false
	);

}

void AFFTWater::EvolveSpectrum(
	TArray<FVector2D>& Spectrum,
	int N,
	double PatchLengthMeters,
	double TimeSeconds,
	double WindX,
	double WindY
) {
	constexpr double gravity = 9.81;

	const double windLength = FMath::Sqrt(WindX * WindX + WindY * WindY);

	if (windLength < 1.e-8) return;

	WindX /= windLength;
	WindY /= windLength;

	for (int32 Y = 0; Y < N; ++Y) {
		for (int32 X = 0; X < N; ++X) {
			const int32 index = Y * N + X;

			const int32 MX = (X <= N / 2) ? X : X - N;
			const int32 MY = (Y <= N / 2) ? Y : Y - N;

			const double KX = 2.0 * PI * MX / PatchLengthMeters;
			const double KY = 2.0 * PI * MY / PatchLengthMeters;

			const double K = FMath::Sqrt(KX * KX + KY * KY);

			if (K < 1.e-8) continue;

			const double omega = FMath::Sqrt(gravity * K);

			const double Alingment = KX * WindX + KY * WindY;

			if (FMath::Abs(Alingment) < 1.e-8) continue;

			const double SignedOmega = (Alingment > 0.0) ? omega : -omega;

			const double angle = SignedOmega * TimeSeconds;

			const double C = FMath::Cos(angle);
			const double S = FMath::Sin(angle);

			const FVector2D H = Spectrum[index];

			Spectrum[index] = FVector2D(
				H.X * C + H.Y * S,
				H.Y * C - H.X * S
			);
		}
	}
}

void AFFTWater::InitializeOceanMesh(int32 N,float spacing) {
	Mesh->CreateMeshSection(
		N,
		OceanVertices,
		OceanTriangles,
		TArray<FVector>(),
		OceanUVs,
		TArray<FColor>(),
		TArray<FProcMeshTangent>(),
		false // No collision for this visual ocean
	);
}

void AFFTWater::UpdateOceanMesh(
	const TArray<float>& Heights,
	int32 N)
{
	if (Heights.Num() != N * N ||
		OceanVertices.Num() != N * N)
	{
		return;
	}

	for (int32 Z = 0; Z < N; ++Z)
	{
		for (int32 X = 0; X < N; ++X)
		{
			const int32 Index = Z * N + X;

			OceanVertices[Index].Z = Heights[Index];
		}
	}

	Mesh->UpdateMeshSection(
		0,
		OceanVertices,
		TArray<FVector>(),
		OceanUVs,
		TArray<FColor>(),
		TArray<FProcMeshTangent>()
	);
}


// Called when the game starts or when spawned
void AFFTWater::BeginPlay()
{
	Super::BeginPlay();
	/*FFT2DWaves();*/
	GeneratePhillipSpectrum(
		InitialSpectrum,
		SampleCount,
		100.0,
		10.0,
		1.0,
		0.0,
		0.0001
	);
	InverseFFT2D(InitialSpectrum, SampleCount);

	TArray<float> Heights;
	Heights.SetNum(SampleCount * SampleCount);

	for (int32 I = 0; I < Heights.Num(); ++I)
	{
		Heights[I] = InitialSpectrum[I].X;
	}

	BuildOceanMesh(Heights, SampleCount, 1000.0f / (SampleCount - 1));

	//InitializeOceanMesh(64, 1000.0 / 63.0);
}



// Called every frame
void AFFTWater::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	ElapsedTime += double(DeltaTime);

	// Start each frame from the original spectrum.
	TArray<FVector2D> AnimatedSpectrum = InitialSpectrum;

	EvolveSpectrum(
		AnimatedSpectrum,
		SampleCount,
		100.0,
		ElapsedTime,
		1.0,
		0.0
	);

	InverseFFT2D(AnimatedSpectrum, SampleCount);

	TArray<float> Heights;
	Heights.SetNum(SampleCount * SampleCount);

	for (int32 I = 0; I < Heights.Num(); ++I)
	{
		Heights[I] = AnimatedSpectrum[I].X;
	}

	/*BuildOceanMesh(
		Heights,
		64,
		10000.0f / 63.0f
	);*/

	UpdateOceanMesh(Heights, SampleCount);

}

