#include "SnorkelerWaterAudio.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "BreathComponent.h"

#include "AudioDevice.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/CoreMisc.h"
#include "Sound/SoundAttenuation.h"
#include "Sound/SoundGenerator.h"

// Live A/B switch for the phone: 0 silences the procedural water sounds (the WAV ambience beds keep
// playing). Read at spawn by CanPlayWaterAudio and every tick by the local voice.
static TAutoConsoleVariable<int32> CVarSnorkelerWaterAudio(
	TEXT("snorkeler.WaterAudio"),
	1,
	TEXT("Procedural water sounds (docs/audio.md).\n")
	TEXT("  1: on (default)\n")
	TEXT("  0: silent (no remote splash voices are started; the local voice is muted)"),
	ECVF_Default);

// Live A/B switch for the other swimmers' fin strokes and bubbles in the player's own voice.
static TAutoConsoleVariable<int32> CVarSnorkelerNearbySwimmerAudio(
	TEXT("snorkeler.NearbySwimmerAudio"),
	1,
	TEXT("Fin strokes and bubbles of nearby swimmers, heard under water (docs/audio.md).\n")
	TEXT("  1: on (default)\n")
	TEXT("  0: off (other swimmers are silent under water, as before)"),
	ECVF_Default);

// Anonymous-namespace names carry a prefix: the module is unity-built.
namespace
{
	/** Remote splash voices playing right now, across all swimmers (single world, single-player). */
	int32 GSnorkelerWaterRemoteVoices = 0;

	/** The generator the audio mixer renders: a thin ISoundGenerator shell around the DSP. */
	class FSnorkelerWaterGenerator final : public ISoundGenerator
	{
	public:
		FSnorkelerWaterGenerator(const FSoundGeneratorInitParams& InParams,
			TSharedPtr<FSnorkelerWaterParams, ESPMode::ThreadSafe> InShared, bool bInLocal)
			: Shared(MoveTemp(InShared))
			, ChannelCount(FMath::Max(1, InParams.NumChannels))
			, Dsp(*Shared, InParams.SampleRate, ChannelCount, bInLocal)
		{
		}

		virtual int32 OnGenerateAudio(float* OutAudio, int32 NumSamples) override
		{
			const int32 Frames = NumSamples / ChannelCount;
			Dsp.Render(OutAudio, Frames);
			for (int32 Tail = Frames * ChannelCount; Tail < NumSamples; ++Tail) { OutAudio[Tail] = 0.f; }
			return NumSamples;
		}

		virtual int32 GetDesiredNumSamplesToRenderPerCallback() const override { return 1024 * ChannelCount; }

	private:
		// Declaration order matters: Dsp holds a reference into *Shared.
		TSharedPtr<FSnorkelerWaterParams, ESPMode::ThreadSafe> Shared;
		int32 ChannelCount;
		FSnorkelerWaterDsp Dsp;
	};

	/** Number of flutter-kick downbeats between two phase samples (each leg's down-stroke is one: phase 0 and pi). */
	int32 SnorkelerWaterKickDownbeats(float From, float To)
	{
		const bool bWrapped = To < From;
		int32 Count = bWrapped ? 1 : 0;
		if (!bWrapped && From < UE_PI && To >= UE_PI) { ++Count; }
		if (bWrapped && (From < UE_PI || To >= UE_PI)) { ++Count; }
		return Count;
	}
}

USnorkelerWaterAudioComponent::USnorkelerWaterAudioComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
	// After movement, so this frame's swim state and velocity are final when they are polled.
	PrimaryComponentTick.TickGroup = TG_PostPhysics;
	bAutoActivate = false;
	bAllowSpatialization = false;
	Params = MakeShared<FSnorkelerWaterParams, ESPMode::ThreadSafe>();
}

bool USnorkelerWaterAudioComponent::CanPlayWaterAudio(const UWorld* InWorld)
{
	if (!InWorld || !InWorld->IsGameWorld()) { return false; }
	if (IsRunningDedicatedServer() || !FApp::CanEverRender() || !FApp::CanEverRenderAudio()) { return false; }
	if (CVarSnorkelerWaterAudio.GetValueOnGameThread() == 0) { return false; }
	return InWorld->GetAudioDevice().IsValid();
}

USnorkelerWaterAudioComponent* USnorkelerWaterAudioComponent::CreateFor(ASnorkelerCharacter* Swimmer, bool bInLocalSwimmer)
{
	if (!Swimmer || !CanPlayWaterAudio(Swimmer->GetWorld())) { return nullptr; }

	USnorkelerWaterAudioComponent* Comp = NewObject<USnorkelerWaterAudioComponent>(Swimmer, TEXT("WaterAudio"));
	Comp->bLocalSwimmer = bInLocalSwimmer;
	Comp->bAllowSpatialization = !bInLocalSwimmer;
	if (!bInLocalSwimmer)
	{
		Comp->bOverrideAttenuation = true;
		FSoundAttenuationSettings& Att = Comp->AttenuationOverrides;
		Att.bAttenuate = true;
		Att.bSpatialize = true;
		Att.AttenuationShape = EAttenuationShape::Sphere;
		Att.AttenuationShapeExtents = FVector(Comp->RemoteInnerRadius, 0., 0.);
		Att.FalloffDistance = FMath::Max(1.f, Comp->RemoteMaxDistance - Comp->RemoteInnerRadius);
		Att.DistanceAlgorithm = EAttenuationDistanceModel::NaturalSound;
		Att.dBAttenuationAtMax = -45.f;
	}
	if (USceneComponent* Root = Swimmer->GetRootComponent())
	{
		Comp->SetupAttachment(Root);
	}
	Comp->RegisterComponent();
	if (bInLocalSwimmer)
	{
		Comp->Start();
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[WaterAudio] %s voice on %s (%s)"), bInLocalSwimmer ? TEXT("local") : TEXT("remote"),
		*Swimmer->GetName(), Comp->IsActive() ? TEXT("running") : TEXT("idle"));
	return Comp;
}

bool USnorkelerWaterAudioComponent::Init(int32& InOutSampleRate)
{
	// Stereo for the player's own ears; mono for a spatialised remote splash.
	NumChannels = bLocalSwimmer ? 2 : 1;
	return true;
}

ISoundGeneratorPtr USnorkelerWaterAudioComponent::CreateSoundGenerator(const FSoundGeneratorInitParams& InParams)
{
	return ISoundGeneratorPtr(new FSnorkelerWaterGenerator(InParams, Params, bLocalSwimmer));
}

void USnorkelerWaterAudioComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	ReleaseRemoteVoice();
	Super::EndPlay(Reason);
}

// ---------------------------------------------------------------------------
// Polling (game thread). Swim-state transitions are the dive / surface events; everything else is a
// continuous control. Nothing here writes back to the pawn.
// ---------------------------------------------------------------------------
void USnorkelerWaterAudioComponent::TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);

	ASnorkelerCharacter* Swimmer = Cast<ASnorkelerCharacter>(GetOwner());
	const USnorkelerMovementComponent* Move = Swimmer ? Swimmer->GetSnorkelerMovement() : nullptr;
	if (!Swimmer || !Move || !Params.IsValid() || DeltaTime <= 0.f) { return; }

	const ESwimState State = Move->GetSwimState();
	const FVector Loc = Swimmer->GetActorLocation();
	const FVector Vel = Move->Velocity;
	const bool bTeleported = bHasPrevState && FVector::DistSquared(Loc, PrevLocation) > FMath::Square((double)TeleportDistance);

	if (State == ESwimState::Underwater) { SubmergedTime += DeltaTime; }

	if (bHasPrevState && !bTeleported && State != PrevState)
	{
		if (PrevState == ESwimState::Surface && State == ESwimState::Underwater)
		{
			// Duck-dive: the hand-over happens once the capsule clears the float band, i.e. as the head goes in.
			const float Planar = FVector(Vel.X, Vel.Y, 0.).Size();
			FireDive(FMath::Clamp(0.75f + 0.45f * Planar / FMath::Max(Move->MaxSurfaceSwimSpeed, 1.f), 0.6f, 1.2f), false);
		}
		else if (PrevState == ESwimState::None && State != ESwimState::None)
		{
			// Into the water off the deck. The movement component has already bled 55% of the speed off.
			FireDive(FMath::Clamp(0.9f + FMath::Abs((float)Vel.Z) / 300.f, 0.9f, 1.4f), true);
		}
		else if (PrevState == ESwimState::Underwater && State == ESwimState::Surface)
		{
			const float Rise = FMath::Max(0.f, (float)Vel.Z);
			const float Clear = (SubmergedTime >= SnorkelClearMinSubmerged)
				? FMath::Clamp(0.55f + 0.45f * SubmergedTime / 4.f, 0.f, 1.f) : 0.f;
			FireSurface(FMath::Clamp(0.6f + 0.5f * Rise / FMath::Max(Move->AscendSpeed, 1.f), 0.5f, 1.15f), Clear);
		}
		else if (State == ESwimState::None)
		{
			// Climbing out (or dropping out of the box): water pouring off the body, no snorkel blast.
			FireSurface(0.4f, 0.f);
		}
	}
	if (State != ESwimState::Underwater)
	{
		SubmergedTime = 0.f;
		bExhaledThisDive = false;
	}

	if (bLocalSwimmer)
	{
		UpdateLocal(Swimmer, Move, State, DeltaTime);
	}
	else if (bHoldsRemoteVoice)
	{
		const UWorld* W = GetWorld();
		if (!W || W->GetTimeSeconds() - LastRemoteEventTime > RemoteTailSeconds)
		{
			Stop();
			ReleaseRemoteVoice();
		}
	}

	PrevState = State;
	PrevLocation = Loc;
	bHasPrevState = true;
}

void USnorkelerWaterAudioComponent::UpdateLocal(ASnorkelerCharacter* Swimmer, const USnorkelerMovementComponent* Move, ESwimState State, float DeltaTime)
{
	FSnorkelerWaterParams& P = *Params;
	const FVector Loc = Swimmer->GetActorLocation();
	const FVector Vel = Move->Velocity;
	const float SpeedCm = Vel.Size();
	const float SpeedNorm = SpeedCm / FMath::Max(Move->MaxUnderwaterSwimSpeed, 1.f);
	const float SurfaceCentreZ = Move->GetWaterSurfaceZ() - Move->SurfaceFloatDepth;
	const UBreathComponent* BreathComp = Swimmer->GetBreath();
	const float BreathFrac = BreathComp ? BreathComp->GetBreathFraction() : 1.f;

	const bool bMuted = CVarSnorkelerWaterAudio.GetValueOnGameThread() == 0;
	P.MasterGain.store(bMuted ? 0.f : MasterVolume);
	P.BedGain.store(BedVolume);
	P.KickGain.store(KickVolume);
	P.BubbleGain.store(BubbleVolume);
	P.SplashGain.store(SplashVolume);
	P.BreathGain.store(BreathingVolume);
	P.SelfVoiceGain.store(Swimmer->IsFirstPerson() ? 1.f : ThirdPersonBreathingScale);

	// The camera the player looks through decides "my ears are under", exactly like the post-process.
	P.ListenerUnder.store(Swimmer->GetUnderwaterBlend());
	P.SpeedNorm.store(SpeedNorm);
	P.Depth01.store(State == ESwimState::Underwater ? FMath::Clamp((SurfaceCentreZ - (float)Loc.Z) / 200.f, 0.f, 1.f) : 0.f);
	const bool bStillOnBottom = State == ESwimState::Underwater && Move->bSnappedToBottom && SpeedCm < 25.f;
	BottomStillSmoothed = FMath::FInterpTo(BottomStillSmoothed, bStillOnBottom ? 1.f : 0.f, DeltaTime, 1.5f);
	P.BottomStill.store(BottomStillSmoothed);
	P.SurfaceActivity.store(State == ESwimState::Surface ? 1.f : (State == ESwimState::None ? 0.25f : 0.f));
	const bool bSnorkelOpen = State == ESwimState::Surface && (!BreathComp || !BreathComp->IsSnorkelSubmerged());
	P.SnorkelOpen.store(bSnorkelOpen ? 1.f : 0.f);
	P.BreathRate01.store(FMath::Clamp((0.95f - BreathFrac) / 0.7f, 0.f, 1.f));

	// ---- flutter kick: one whoosh per leg down-stroke, locked to the animation's KickPhase -----
	// A real mannequin leaves KickPhase frozen (UpdateBodyAnimation returns early), so after a
	// moment of no change fall back to a private accumulator on the same 0.9-1.6 Hz range.
	float Phase = Swimmer->GetKickPhase();
	float Weight = Swimmer->GetKickWeight();
	StaleKickPhaseTime = FMath::IsNearlyEqual(Phase, PrevKickPhase) ? StaleKickPhaseTime + DeltaTime : 0.f;
	PrevKickPhase = Phase;
	float FromPhase = PrevKickPhaseForBeats;
	if (StaleKickPhaseTime > 0.3f)
	{
		Weight = State != ESwimState::None ? FMath::Clamp((SpeedCm - 20.f) / 100.f, 0.f, 1.f) : 0.f;
		const float Hz = FMath::Lerp(0.9f, 1.6f, FMath::Clamp(SpeedNorm - 0.6f, 0.f, 1.f));
		OwnKickPhase = FMath::Fmod(OwnKickPhase + 2.f * UE_PI * Hz * DeltaTime, 2.f * UE_PI);
		Phase = OwnKickPhase;
	}
	PrevKickPhaseForBeats = Phase;
	if (State != ESwimState::None && Weight >= KickMinWeight && SnorkelerWaterKickDownbeats(FromPhase, Phase) > 0)
	{
		P.KickStrength.store(FMath::Clamp(Weight * (0.45f + 0.55f * FMath::Min(SpeedNorm, 1.4f)), 0.f, 1.3f));
		P.KickAtSurface.store(State == ESwimState::Surface ? 1.f : 0.f);
		P.KickSeq.fetch_add(1);
	}

	// ---- one deliberate exhale per dive: low on air, or blowing out on the way up to surface ---
	if (State == ESwimState::Underwater && !bExhaledThisDive)
	{
		const bool bLowAir = BreathFrac < ExhaleBreathFraction;
		const bool bRisingToSurface = SubmergedTime > 2.f && Vel.Z > 50. && Loc.Z > SurfaceCentreZ - 90.;
		if (bLowAir || bRisingToSurface)
		{
			bExhaledThisDive = true;
			P.ExhaleStrength.store(bLowAir ? 1.f : 0.7f);
			P.ExhaleSeq.fetch_add(1);
		}
	}

	UpdateNearbySwimmers(Swimmer, DeltaTime);
}

// ---------------------------------------------------------------------------
// Other swimmers, heard by the player under water. Nothing is spatialised by the engine and no voice
// is started: the events go into the player's own voice with a level and a left/right position worked
// out here. Reads the other pawns, writes nothing to them.
// ---------------------------------------------------------------------------
void USnorkelerWaterAudioComponent::UpdateNearbySwimmers(const ASnorkelerCharacter* Self, float DeltaTime)
{
	UWorld* W = GetWorld();
	if (!W || !Self) { return; }

	// The list of swimmers changes rarely (a new game, a substitution): look once a second.
	NearbyRefreshTimer -= DeltaTime;
	if (NearbyRefreshTimer <= 0.f)
	{
		NearbyRefreshTimer = 1.f;
		NearbySwimmers.RemoveAll([](const FNearbySwimmer& N) { return !N.Swimmer.IsValid(); });
		for (TActorIterator<ASnorkelerCharacter> It(W); It; ++It)
		{
			ASnorkelerCharacter* Other = *It;
			if (Other == Self) { continue; }
			if (!NearbySwimmers.ContainsByPredicate([Other](const FNearbySwimmer& N) { return N.Swimmer.Get() == Other; }))
			{
				FNearbySwimmer& N = NearbySwimmers.AddDefaulted_GetRef();
				N.Swimmer = Other;
				N.BubbleTimer = FMath::FRandRange(0.f, FMath::Max(NearbyBubbleIntervalMax, 0.1f));
			}
		}
	}

	const APlayerController* PC = W->GetFirstPlayerController();
	const bool bListening = PC && PC->PlayerCameraManager
		&& CVarSnorkelerNearbySwimmerAudio.GetValueOnGameThread() != 0
		&& NearbyVolume > 0.f && NearbyMaxSwimmers > 0
		&& Self->GetUnderwaterBlend() > 0.5f;
	const FVector Ear = bListening ? PC->PlayerCameraManager->GetCameraLocation() : FVector::ZeroVector;
	const FVector EarRight = bListening ? FRotationMatrix(PC->PlayerCameraManager->GetCameraRotation()).GetUnitAxis(EAxis::Y) : FVector::RightVector;

	struct FHeard { int32 Index; float Dist; int32 Beats; bool bBubbles; };
	TArray<FHeard, TInlineAllocator<24>> Heard;
	for (int32 Index = 0; Index < NearbySwimmers.Num(); ++Index)
	{
		FNearbySwimmer& N = NearbySwimmers[Index];
		const ASnorkelerCharacter* Other = N.Swimmer.Get();
		const USnorkelerMovementComponent* Move = Other ? Other->GetSnorkelerMovement() : nullptr;
		if (!Move || Other->IsHidden() || Move->GetSwimState() != ESwimState::Underwater)
		{
			N.bHasPhase = false;
			continue;
		}
		// The stroke and bubble clocks run whether or not the swimmer is heard, so coming into range
		// never plays a backlog.
		const float Phase = Other->GetKickPhase();
		// One whoosh per kick cycle (the phase wrapping), not per leg: with three swimmers in earshot
		// every leg stroke ran together into a wash that hid the player's own strokes.
		const int32 Beats = (N.bHasPhase && Other->GetKickWeight() >= KickMinWeight && Phase < N.PrevKickPhase) ? 1 : 0;
		N.PrevKickPhase = Phase;
		N.bHasPhase = true;
		N.BubbleTimer -= DeltaTime;
		const bool bBubbles = N.BubbleTimer <= 0.f;
		if (bBubbles)
		{
			N.BubbleTimer = FMath::FRandRange(NearbyBubbleIntervalMin, FMath::Max(NearbyBubbleIntervalMin, NearbyBubbleIntervalMax));
		}
		if (!bListening || (Beats == 0 && !bBubbles)) { continue; }
		const float Dist = (float)FVector::Dist(Ear, Other->GetActorLocation());
		if (Dist < NearbyMaxDistance) { Heard.Add({ Index, Dist, Beats, bBubbles }); }
	}
	if (Heard.Num() == 0) { return; }

	// Only the nearest few: count how many under-water swimmers are nearer than each candidate.
	for (const FHeard& H : Heard)
	{
		int32 Nearer = 0;
		for (const FNearbySwimmer& N : NearbySwimmers)
		{
			const ASnorkelerCharacter* Other = N.Swimmer.Get();
			if (N.bHasPhase && Other && &N != &NearbySwimmers[H.Index] && (float)FVector::Dist(Ear, Other->GetActorLocation()) < H.Dist) { ++Nearer; }
		}
		if (Nearer >= NearbyMaxSwimmers) { continue; }

		const ASnorkelerCharacter* Other = NearbySwimmers[H.Index].Swimmer.Get();
		const USnorkelerMovementComponent* Move = Other->GetSnorkelerMovement();
		const float Level = NearbyVolume * FSnorkelerWaterDsp::NearbyLevel(H.Dist, NearbyRefDistance, NearbyMaxDistance);
		const FVector To = (Other->GetActorLocation() - Ear).GetSafeNormal();
		const float Pan = 0.5f + 0.42f * (float)FVector::DotProduct(To, EarRight);
		const float Far = FMath::Clamp((H.Dist - NearbyRefDistance) / FMath::Max(NearbyMaxDistance - NearbyRefDistance, 1.f), 0.f, 1.f);
		if (H.Beats > 0)
		{
			const float SpeedNorm = (float)Move->Velocity.Size() / FMath::Max(Move->MaxUnderwaterSwimSpeed, 1.f);
			const float Strength = FMath::Clamp(Other->GetKickWeight() * (0.45f + 0.55f * FMath::Min(SpeedNorm, 1.4f)), 0.f, 1.3f);
			PostNearbyEvent(0, Level * Strength, Pan, Far);
		}
		if (H.bBubbles) { PostNearbyEvent(1, Level, Pan, Far); }
	}
}

void USnorkelerWaterAudioComponent::PostNearbyEvent(uint32 Kind, float Level, float Pan, float Far)
{
	if (!(Level > 0.001f)) { return; }
	FSnorkelerWaterParams& P = *Params;
	const uint32 Seq = P.NearbySeq.load();
	const uint32 Slot = Seq % FSnorkelerWaterParams::NearbySlots;
	P.NearbyKind[Slot].store(Kind);
	P.NearbyGain[Slot].store(Level);
	P.NearbyPan[Slot].store(FMath::Clamp(Pan, 0.f, 1.f));
	P.NearbyFar[Slot].store(Far);
	P.NearbySeq.store(Seq + 1);
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
void USnorkelerWaterAudioComponent::FireDive(float Strength, bool bEntry)
{
	if (!bLocalSwimmer && !BeginRemoteEvent()) { return; }
	FSnorkelerWaterParams& P = *Params;
	P.DiveStrength.store(Strength);
	P.DiveIsEntry.store(bEntry ? 1.f : 0.f);
	P.DiveSeq.fetch_add(1);
	if (!bLocalSwimmer && !IsActive()) { Start(); }
}

void USnorkelerWaterAudioComponent::FireSurface(float Strength, float Clear)
{
	if (!bLocalSwimmer && !BeginRemoteEvent()) { return; }
	FSnorkelerWaterParams& P = *Params;
	P.SurfaceStrength.store(Strength);
	P.SurfaceSnorkelClear.store(Clear);
	P.SurfaceSeq.fetch_add(1);
	if (!bLocalSwimmer && !IsActive()) { Start(); }
}

bool USnorkelerWaterAudioComponent::BeginRemoteEvent()
{
	const UWorld* W = GetWorld();
	if (!W || CVarSnorkelerWaterAudio.GetValueOnGameThread() == 0) { return false; }
	const APlayerController* PC = W->GetFirstPlayerController();
	if (!PC) { return false; }

	FVector ListenerLoc = FVector::ZeroVector;
	if (PC->PlayerCameraManager) { ListenerLoc = PC->PlayerCameraManager->GetCameraLocation(); }
	else if (const APawn* ListenerPawn = PC->GetPawn()) { ListenerLoc = ListenerPawn->GetActorLocation(); }
	else { return false; }
	if (FVector::DistSquared(ListenerLoc, GetComponentLocation()) > FMath::Square((double)RemoteMaxDistance)) { return false; }

	const ASnorkelerCharacter* Listener = Cast<ASnorkelerCharacter>(PC->GetPawn());
	FSnorkelerWaterParams& P = *Params;
	P.ListenerUnder.store(Listener && Listener->IsCameraUnderwater() ? 1.f : 0.f);
	P.MasterGain.store(RemoteVolume);
	P.SplashGain.store(SplashVolume);
	P.BubbleGain.store(BubbleVolume);

	if (!bHoldsRemoteVoice || !IsActive())
	{
		if (!bHoldsRemoteVoice && GSnorkelerWaterRemoteVoices >= RemoteMaxVoices) { return false; }
		// Everything already fired is "heard": the new generator plays only the event about to be written.
		P.BaseDiveSeq.store(P.DiveSeq.load());
		P.BaseSurfaceSeq.store(P.SurfaceSeq.load());
		P.BaseKickSeq.store(P.KickSeq.load());
		P.BaseExhaleSeq.store(P.ExhaleSeq.load());
		if (!bHoldsRemoteVoice)
		{
			++GSnorkelerWaterRemoteVoices;
			bHoldsRemoteVoice = true;
		}
	}
	LastRemoteEventTime = W->GetTimeSeconds();
	return true;
}

void USnorkelerWaterAudioComponent::ReleaseRemoteVoice()
{
	if (bHoldsRemoteVoice)
	{
		bHoldsRemoteVoice = false;
		GSnorkelerWaterRemoteVoices = FMath::Max(0, GSnorkelerWaterRemoteVoices - 1);
	}
}
