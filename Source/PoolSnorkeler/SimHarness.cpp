// Underwater Hockey - headless simulation harness. See SimHarness.h and docs/sim_harness.md.
//
// Two halves share this file: USimScenarioLibrary (build a scenario, write a sample row - static,
// so PIE Python and the headless process run the same code) and USimHarnessSubsystem (the batch
// runner behind `-SimSpec=`). Everything is null-guarded: a malformed spec is reported, never a
// crash, because the headless process has nobody watching it.

#include "SimHarness.h"
#include "PoolSnorkeler.h"
#include "BreathComponent.h"
#include "OlympicPoolActor.h"
#include "PuckActor.h"
#include "SnorkelerAIController.h"
#include "SnorkelerCameraRig.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerMovementComponent.h"
#include "SnorkelerRefereeController.h"
#include "SnorkelerVenue.h"
#include "UwhReplay.h"
#include "UwhPlaybook.h"
#include "UwhPlaybookSubsystem.h"
#include "UwhTypes.h"

#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/Controller.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformTime.h"
#include "JsonObjectConverter.h"
#include "Kismet/GameplayStatics.h"
#include "Math/RandomStream.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/FileHelper.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "TimerManager.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UnrealType.h"

namespace
{
	// Everything in here carries a "SimHarness" prefix: UBT unity-builds the module, which merges
	// every file's anonymous namespace into one (see the note in SnorkelerGameMode.cpp).

	using FSimHarnessJsonWriter = TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>;
	using FSimHarnessJsonWriterFactory = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>;

	/** What GetHarnessStatusJson reports; written by the subsystem, read by anybody. */
	struct FSimHarnessStatus
	{
		bool bActive = false;
		FString Phase = TEXT("idle");
		FString Batch;
		int32 Total = 0;
		int32 Done = 0;
		FString Current;
		double RunT = 0.0;
		double WallSeconds = 0.0;
		double SimSeconds = 0.0;
		FString Error;
	};
	FSimHarnessStatus GSimHarnessStatus;

	/** A number with a fixed number of decimals, trailing zeros trimmed ("12.300" -> "12.3",
	    "1.000" -> "1"), so a row reads like the Python sampler's round(x, n) output. */
	FString SimHarnessFixed(double Value, int32 Decimals)
	{
		FString S;
		switch (Decimals)
		{
		case 0:  S = FString::Printf(TEXT("%.0f"), Value); break;
		case 1:  S = FString::Printf(TEXT("%.1f"), Value); break;
		case 2:  S = FString::Printf(TEXT("%.2f"), Value); break;
		default: S = FString::Printf(TEXT("%.3f"), Value); break;
		}
		if (Decimals > 0 && S.Contains(TEXT(".")))
		{
			while (S.Len() > 1 && S.EndsWith(TEXT("0"))) { S.LeftChopInline(1); }
			if (S.EndsWith(TEXT(".")))                    { S.LeftChopInline(1); }
		}
		if (S == TEXT("-0")) { S = TEXT("0"); }
		return S;
	}

	/** Skills.Name when it has one, else the actor name - the row's "n" and "carrier". */
	FString SimHarnessNameOf(const ASnorkelerCharacter* C)
	{
		if (!C) { return FString(); }
		const FString N = C->GetSkills().Name;
		return N.IsEmpty() ? C->GetName() : N;
	}

	double SimHarnessNumber(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, double Default)
	{
		double V = Default;
		if (Obj.IsValid() && Obj->TryGetNumberField(Field, V)) { return V; }
		return Default;
	}

	FString SimHarnessString(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, const FString& Default)
	{
		FString V;
		if (Obj.IsValid() && Obj->TryGetStringField(Field, V)) { return V; }
		return Default;
	}

	bool SimHarnessBool(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, bool bDefault)
	{
		bool V = bDefault;
		if (Obj.IsValid() && Obj->TryGetBoolField(Field, V)) { return V; }
		return bDefault;
	}

	/** True if the field exists and is a number (so a missing X can be told from X = 0). */
	bool SimHarnessHasNumber(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field)
	{
		double V = 0.0;
		return Obj.IsValid() && Obj->TryGetNumberField(Field, V);
	}

	/** "White" / "Black" (any case, first letter is enough), as the AddBot console command reads it. */
	bool SimHarnessParseTeam(const FString& In, EUwhTeam& Out)
	{
		const FString S = In.TrimStartAndEnd();
		if (S.StartsWith(TEXT("W"), ESearchCase::IgnoreCase)) { Out = EUwhTeam::White; return true; }
		if (S.StartsWith(TEXT("B"), ESearchCase::IgnoreCase)) { Out = EUwhTeam::Black; return true; }
		return false;
	}

	/** "White" / "Black" in title case, for the "Bot-<Team>-<n>" default names (matches
	    claude_experiments.spawn and the game mode's own line-up names). */
	const TCHAR* SimHarnessTeamWord(EUwhTeam Team)
	{
		return (Team == EUwhTeam::White) ? TEXT("White") : TEXT("Black");
	}

	/** FSnorkelerSkills -> JSON with the UPROPERTY spellings ("SwimSpeed", not the camelCase
	    "swimSpeed" FJsonObjectConverter standardises to), so the echo matches the spec's own keys. */
	TSharedRef<FJsonObject> SimHarnessSkillsToJson(const FSnorkelerSkills& Skills)
	{
		TSharedRef<FJsonObject> Exported = MakeShared<FJsonObject>();
		FJsonObjectConverter::UStructToJsonObject(FSnorkelerSkills::StaticStruct(), &Skills, Exported, 0, 0);

		TSharedRef<FJsonObject> Out = MakeShared<FJsonObject>();
		for (TFieldIterator<FProperty> It(FSnorkelerSkills::StaticStruct()); It; ++It)
		{
			const FString PropName = It->GetName();
			// FJsonObject keys are FStrings, whose lookup is case-insensitive, so the standardised
			// camelCase key is found under the property's own spelling.
			TSharedPtr<FJsonValue> V = Exported->TryGetField(PropName);
			if (V.IsValid()) { Out->SetField(PropName, V); }
		}
		return Out;
	}

	/** Serialise a JSON object condensed (no whitespace). */
	FString SimHarnessToString(const TSharedRef<FJsonObject>& Obj)
	{
		FString Out;
		TSharedRef<FSimHarnessJsonWriter> Writer = FSimHarnessJsonWriterFactory::Create(&Out);
		FJsonSerializer::Serialize(Obj, Writer);
		return Out;
	}

	/** Capsule-centre Z of a floating swimmer: the game mode's GetSurfaceCapsuleZ (protected there),
	    replicated - water surface minus the float depth, else the mode's fallback. */
	double SimHarnessSurfaceZ(const ASnorkelerCharacter* Who, const ASnorkelerGameMode* GM)
	{
		if (Who)
		{
			if (const USnorkelerMovementComponent* MC = Who->GetSnorkelerMovement())
			{
				if (MC->bHasWater)
				{
					return static_cast<double>(MC->GetWaterSurfaceZ() - MC->SurfaceFloatDepth);
				}
			}
		}
		return GM ? static_cast<double>(GM->FallbackSurfaceZ) : -65.0;
	}

	/** Capsule-centre Z of a swimmer resting on the bottom: floor + the 40 cm swim capsule. */
	double SimHarnessBottomZ(const ASnorkelerCharacter* Who)
	{
		if (Who)
		{
			if (const USnorkelerMovementComponent* MC = Who->GetSnorkelerMovement())
			{
				if (MC->bHasWater)
				{
					return MC->WaterBounds.Min.Z + 40.0;
				}
			}
		}
		return -260.0;
	}

	/** Shrink the collision capsule to the 40 cm swim size before a bottom placement. A bot spawned
	    this same frame still carries the 90 cm deck capsule (ASnorkelerCharacter::UpdateMeshPose only
	    resizes it on its first Tick), and teleporting that onto the floor at Z -260 puts its bottom 50 cm
	    into the tile - the depenetration then parks the swimmer at Z -210 and it sinks for ~1.4 s
	    before the scenario really starts. Same numbers as UpdateMeshPose (40 = the swim half-height). */
	void SimHarnessSwimCapsule(ASnorkelerCharacter* Who)
	{
		if (!Who) { return; }
		if (UCapsuleComponent* Cap = Who->GetCapsuleComponent())
		{
			const float SwimHalfHeight = 40.f;
			if (!FMath::IsNearlyEqual(Cap->GetUnscaledCapsuleHalfHeight(), SwimHalfHeight, 0.05f))
			{
				Cap->SetCapsuleHalfHeight(SwimHalfHeight, true);
			}
		}
	}

	/** Face yaw Yaw: the body, and the controller if there is one (the AI aims bumps along the
	    control rotation, and the human's camera follows it). */
	void SimHarnessSetYaw(ASnorkelerCharacter* Who, double Yaw)
	{
		if (!Who) { return; }
		const FRotator Facing(0.0, Yaw, 0.0);
		Who->SetActorRotation(Facing);
		if (AController* C = Who->GetController())
		{
			C->SetControlRotation(Facing);
		}
	}

	/** Drop whatever Who is carrying, both sides, before a teleport. */
	void SimHarnessDropPuck(ASnorkelerCharacter* Who)
	{
		if (!Who) { return; }
		if (APuckActor* Held = Who->CarriedPuck.Get())
		{
			Held->ClearCarrier();
		}
		Who->CarriedPuck = nullptr;
	}

	APuckActor* SimHarnessFindPuck(UWorld* World)
	{
		if (!World) { return nullptr; }
		for (TActorIterator<APuckActor> It(World); It; ++It)
		{
			if (IsValid(*It)) { return *It; }
		}
		return nullptr;
	}

	bool SimHarnessHasPool(UWorld* World)
	{
		if (!World) { return false; }
		for (TActorIterator<AOlympicPoolActor> It(World); It; ++It)
		{
			if (IsValid(*It)) { return true; }
		}
		return false;
	}

	// ---- coach mode (docs/coach_mode.md) --------------------------------------------------------
	// Two world timers the scenario setup may arm. They are file-static (one headless process runs
	// one world at a time) so a run can clear whatever the previous run of the batch left armed -
	// otherwise a pending "start the play at the buzzer" poll could fire into the NEXT scenario.
	FTimerHandle GSimHarnessPlayStartTimer;
	FTimerHandle GSimHarnessAdvantageTimer;

	/** The JSON text of one "plays" entry: an inline play object serialised, or the contents of the
	    file a "file:<path>" string names (relative to <Project>/Content/Playbook, ".json" optional,
	    or absolute). */
	bool SimHarnessPlayJson(const TSharedPtr<FJsonValue>& Value, FString& OutJson, FString& OutError)
	{
		OutJson.Reset();
		if (!Value.IsValid())
		{
			OutError = TEXT("empty value");
			return false;
		}
		const TSharedPtr<FJsonObject>* ObjPtr = nullptr;
		if (Value->TryGetObject(ObjPtr) && ObjPtr && ObjPtr->IsValid())
		{
			OutJson = SimHarnessToString(ObjPtr->ToSharedRef());
			return true;
		}
		FString Text;
		if (!Value->TryGetString(Text))
		{
			OutError = TEXT("must be a play object or a \"file:<path>\" string");
			return false;
		}
		FString Path = Text;
		Path.RemoveFromStart(TEXT("file:"));
		Path = Path.TrimStartAndEnd();
		if (Path.IsEmpty())
		{
			OutError = TEXT("empty file path");
			return false;
		}
		if (FPaths::IsRelative(Path))
		{
			Path = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Playbook"), Path);
		}
		if (FPaths::GetExtension(Path).IsEmpty())
		{
			Path += TEXT(".json");
		}
		if (!FFileHelper::LoadFileToString(OutJson, *Path))
		{
			OutError = FString::Printf(TEXT("cannot read %s"), *Path);
			return false;
		}
		return true;
	}

	/** "real" / "generous" / "off" -> 0 / 1 / 2, the mode ordinals UBreathComponent::SetBreathMode takes. */
	bool SimHarnessParseBreathMode(const FString& In, uint8& Out)
	{
		const FString S = In.TrimStartAndEnd().ToLower();
		if (S == TEXT("real"))     { Out = 0; return true; }
		if (S == TEXT("generous")) { Out = 1; return true; }
		if (S == TEXT("off"))      { Out = 2; return true; }
		return false;
	}

	bool SimHarnessParseOpponentMode(const FString& In, EUwhOpponentMode& Out)
	{
		const FString S = In.TrimStartAndEnd().ToLower();
		if (S == TEXT("default"))  { Out = EUwhOpponentMode::Default;  return true; }
		if (S == TEXT("static"))   { Out = EUwhOpponentMode::Static;   return true; }
		if (S == TEXT("passive"))  { Out = EUwhOpponentMode::Passive;  return true; }
		if (S == TEXT("scripted")) { Out = EUwhOpponentMode::Scripted; return true; }
		return false;
	}

	/** The bots of one team, in spawn order. */
	TArray<ASnorkelerCharacter*> SimHarnessBotsOf(const TArray<ASnorkelerCharacter*>& Bots, EUwhTeam Team)
	{
		TArray<ASnorkelerCharacter*> Out;
		for (ASnorkelerCharacter* Bot : Bots)
		{
			if (IsValid(Bot) && Bot->GetTeam() == Team) { Out.Add(Bot); }
		}
		return Out;
	}

	/** "Scripted(drive/RW#1)" -> "drive/RW#1"; empty for any other state, so a row's "rule" is only
	    filled in while the playbook actually drives that bot. */
	FString SimHarnessRuleOf(const FString& StateName, const FString& Detail)
	{
		if (StateName != TEXT("Scripted")) { return FString(); }
		int32 Open = INDEX_NONE;
		int32 Close = INDEX_NONE;
		if (Detail.FindChar(TEXT('('), Open) && Detail.FindLastChar(TEXT(')'), Close) && Close > Open + 1)
		{
			return Detail.Mid(Open + 1, Close - Open - 1);
		}
		return FString();
	}

	/** "<dir>/<name>.spec.json" -> "<dir>/<name>.spec.done", the mark that serve mode has run it. */
	FString SimHarnessServeDonePath(const FString& SpecFile)
	{
		FString Out = SpecFile;
		if (Out.EndsWith(TEXT(".json"))) { Out.LeftChopInline(5); }
		return Out + TEXT("done");
	}

	/** Write Text to Path (UTF-8, no BOM), logging a failure. */
	bool SimHarnessSaveFile(const FString& Path, const FString& Text)
	{
		if (!FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			UE_LOG(LogSnorkeler, Error, TEXT("[Sim] could not write %s"), *Path);
			return false;
		}
		return true;
	}
}

// ===========================================================================
// USimScenarioLibrary
// ===========================================================================
bool USimScenarioLibrary::SetupScenario(UObject* WorldContextObject, const FString& SpecJson, FString& OutError)
{
	OutError.Reset();
	UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	if (!World)
	{
		OutError = TEXT("SetupScenario: no world for the context object");
		return false;
	}

	TSharedPtr<FJsonObject> Spec;
	TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(SpecJson);
	if (!FJsonSerializer::Deserialize(Reader, Spec) || !Spec.IsValid())
	{
		OutError = FString::Printf(TEXT("SetupScenario: spec is not a JSON object (%s)"), *Reader->GetErrorMessage());
		return false;
	}
	return SetupScenarioFromObject(World, Spec.ToSharedRef(), OutError, nullptr);
}

bool USimScenarioLibrary::SetupScenarioFromObject(UWorld* World, const TSharedRef<FJsonObject>& Spec, FString& OutError,
	TArray<TSharedPtr<FJsonValue>>* OutBotsEcho)
{
	OutError.Reset();
	if (OutBotsEcho) { OutBotsEcho->Reset(); }
	if (!World)
	{
		OutError = TEXT("SetupScenario: no world");
		return false;
	}
	ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>();
	if (!GM)
	{
		OutError = TEXT("SetupScenario: the world has no ASnorkelerGameMode");
		return false;
	}
	const TSharedPtr<FJsonObject> SpecPtr = Spec;
	const FString RunName = SimHarnessString(SpecPtr, TEXT("name"), TEXT("scenario"));

	// ---- 1. a clean sheet: no automatic line-up, no bots ------------------------
	// bSpawnOpponent off first, or ResetMatch below would put the default line-up straight back.
	GM->bSpawnOpponent = false;

	// ---- 1b. court size ("standard" 25x15 m default, or "club" 21x12 m) ---------
	// Only apply when the spec explicitly requests a court, or in headless -SimSpec= batches
	// (where an omitted "court" defaults to standard so runs don't leak across a batch).
	// In-app callers (Coach Mode restage, Scenario Editor TRY IT) omit "court" and keep the active court.
	{
		FString CmdSpecPath;
		FString CmdServeDir;
		const bool bHasPoolField = Spec->HasField(TEXT("pool"));
		const bool bHasCourtField = Spec->HasField(TEXT("court"));
		const bool bHeadlessBatch =
			(FParse::Value(FCommandLine::Get(), TEXT("SimSpec="), CmdSpecPath) && !CmdSpecPath.IsEmpty())
			|| (FParse::Value(FCommandLine::Get(), TEXT("SimServe="), CmdServeDir) && !CmdServeDir.IsEmpty());
		if (bHasPoolField || bHasCourtField || bHeadlessBatch)
		{
			const FString PoolToken = SimHarnessString(SpecPtr, TEXT("pool"),
				bHasPoolField || bHeadlessBatch ? TEXT("50m") : UwhPoolSizeToken(GM->GetPoolSize()));
			EUwhPoolSize WantedPool = EUwhPoolSize::Pool50m;
			if (!UwhPoolSizeFromString(PoolToken, WantedPool))
			{
				OutError = FString::Printf(TEXT("SetupScenario: '%s' is not a pool size (50m | 25m)"), *PoolToken);
				return false;
			}
			const FString CourtToken = SimHarnessString(SpecPtr, TEXT("court"),
				bHasCourtField || bHeadlessBatch ? TEXT("standard") : UwhCourtSizeToken(GM->GetCourtSize()));
			EUwhCourtSize WantedCourt = EUwhCourtSize::Standard;
			if (!UwhCourtSizeFromString(CourtToken, WantedCourt))
			{
				OutError = FString::Printf(TEXT("SetupScenario: '%s' is not a court size (standard | club)"), *CourtToken);
				return false;
			}
			WantedCourt = UwhEffectiveCourtSize(WantedPool, WantedCourt);
			if (GM->GetPoolSize() != WantedPool || GM->GetCourtSize() != WantedCourt)
			{
				GM->ApplyPoolAndCourtSize(WantedPool, WantedCourt);
			}
		}
	}
	GM->RemoveAllBots();

	// ---- 2. formations -----------------------------------------------------------
	// Missing sides go back to the 3-3 default, so nothing leaks from the previous run of a batch.
	{
		// Not "White" / "Black": the unity build puts this next to OlympicPoolActor.cpp's colour
		// constants of those names, and Xcode's clang rejects the shadowing (-Werror,-Wshadow).
		EUwhFormation WhiteShape = EUwhFormation::F_3_3;
		EUwhFormation BlackShape = EUwhFormation::F_3_3;
		const TSharedPtr<FJsonObject>* Formations = nullptr;
		if (Spec->TryGetObjectField(TEXT("formations"), Formations) && Formations && Formations->IsValid())
		{
			FString Name;
			if ((*Formations)->TryGetStringField(TEXT("White"), Name) && !UwhFormationFromString(Name, WhiteShape))
			{
				OutError = FString::Printf(TEXT("SetupScenario: '%s' is not a formation (White)"), *Name);
				return false;
			}
			if ((*Formations)->TryGetStringField(TEXT("Black"), Name) && !UwhFormationFromString(Name, BlackShape))
			{
				OutError = FString::Printf(TEXT("SetupScenario: '%s' is not a formation (Black)"), *Name);
				return false;
			}
		}
		// Set directly rather than through SetFormation: the bots that read them are spawned below.
		GM->WhiteFormation = WhiteShape;
		GM->BlackFormation = BlackShape;
	}

	// ---- 3. seed -----------------------------------------------------------------
	// The engine's two global generators (the AI's per-controller streams are seeded off the pawn
	// name and the spawn time, which the fixed time step makes reproducible) plus the stream the
	// random skill profiles are drawn from.
	const int32 Seed = static_cast<int32>(SimHarnessNumber(SpecPtr, TEXT("seed"), 0.0));
	FMath::RandInit(Seed);
	FMath::SRandInit(Seed);
	// ...and pin the bots' own streams to this seed rather than to a draw from the global generator,
	// which in serve mode carries the state of every run before this one. Done BEFORE the bots are
	// spawned below, because OnPossess is what seeds each controller.
	ASnorkelerAIController::SetDeterministicSeed(Seed);
	FRandomStream Rng(Seed);

	// ---- 4. the human ------------------------------------------------------------
	// `-game` always has one. "spectator" (default) takes it out of the match: flagged, hidden,
	// floating at (600, 1250) - inside the pool, well outside the arena. "keep" leaves it alone.
	// Done BEFORE the bots spawn: the AI deals formation positions off the team roster as each bot
	// is possessed, and a human still on the roster at that moment would take the first slot and
	// push every bot one position along until the next refresh. ResetMatch below leaves a
	// spectator where it is (ResetPlayerToOwnWall skips it), so the parking spot survives it.
	{
		const FString HumanMode = SimHarnessString(SpecPtr, TEXT("human"), TEXT("spectator")).TrimStartAndEnd().ToLower();
		if (HumanMode == TEXT("spectator"))
		{
			// A camera run earlier in the batch left the rig holding the controller: hand the swimmer back
			// first (a no-op otherwise), so the parking below finds the swimmer, not the rig.
			GM->LeaveCameraRig();
			ASnorkelerCharacter* Human = Cast<ASnorkelerCharacter>(UGameplayStatics::GetPlayerPawn(World, 0));
			if (Human)
			{
				Human->bSpectator = true;
				Human->SetActorHiddenInGame(true);
				// A kickoff hold from the game mode's BeginPlay must not steer the parked pawn.
				Human->SetAutoPilot(false);
				SimHarnessDropPuck(Human);
				const UwhCourt::Vec3 ParkSpot = GM->GetCourtGeometry().human_park_spot;
				const FVector Park(ParkSpot.x, ParkSpot.y, SimHarnessSurfaceZ(Human, GM));
				if (USnorkelerMovementComponent* MC = Human->GetSnorkelerMovement())
				{
					MC->ResetToSurfaceAt(Park);
				}
				else
				{
					Human->SetActorLocation(Park, false, nullptr, ETeleportType::TeleportPhysics);
				}
			}
		}
		else if (HumanMode == TEXT("camera"))
		{
			// The CAMERA RIG setup's own parking (docs/camera_rig.md): the swimmer becomes the same hidden
			// spectator, the belt rig pawn is spawned and possessed, and once the line-up is in (ResetMatch
			// below resets the rig too) step 13 switches AUTO on, so the run measures the tracker against a
			// real bot match. Rows then carry a "rig" block.
			GM->EnterCameraRig();
			if (!GM->IsCameraRigActive())
			{
				OutError = TEXT("SetupScenario: human 'camera' asked for the rig but none was possessed");
				return false;
			}
		}
		else if (HumanMode != TEXT("keep"))
		{
			OutError = FString::Printf(TEXT("SetupScenario: human '%s' is not 'spectator', 'camera' or 'keep'"), *HumanMode);
			return false;
		}
	}

	// ---- 4b. referees --------------------------------------------------------------
	// "referees" (default 3, 0 to play without them). Spawned BEFORE the bots and kept across the
	// runs of a batch when the count already matches (a respawn would only re-play the log lines).
	// RefereeCount follows the spec so ResetMatch below neither adds referees to a run that asked
	// for none nor doubles the ones just spawned.
	{
		const int32 WantedReferees = FMath::Max(0, static_cast<int32>(SimHarnessNumber(SpecPtr, TEXT("referees"), 3.0)));
		GM->RefereeCount = WantedReferees;
		if (GM->GetReferees().Num() != WantedReferees)
		{
			GM->RemoveAllReferees();
			for (int32 Index = 0; Index < WantedReferees; ++Index)
			{
				if (!GM->SpawnReferee(Index))
				{
					OutError = FString::Printf(TEXT("SetupScenario: referee %d failed to spawn"), Index + 1);
					return false;
				}
			}
		}
	}

	// ---- 5. bots -----------------------------------------------------------------
	TArray<ASnorkelerCharacter*> SpawnedBots;
	{
		const TArray<TSharedPtr<FJsonValue>>* BotsArray = nullptr;
		if (Spec->TryGetArrayField(TEXT("bots"), BotsArray) && BotsArray)
		{
			int32 WhiteCount = 0;
			int32 BlackCount = 0;
			for (int32 Index = 0; Index < BotsArray->Num(); ++Index)
			{
				const TSharedPtr<FJsonObject>* BotObjPtr = nullptr;
				if (!(*BotsArray)[Index].IsValid() || !(*BotsArray)[Index]->TryGetObject(BotObjPtr) || !BotObjPtr || !BotObjPtr->IsValid())
				{
					OutError = FString::Printf(TEXT("SetupScenario: bots[%d] is not an object"), Index);
					return false;
				}
				const TSharedPtr<FJsonObject> BotObj = *BotObjPtr;

				EUwhTeam Team = EUwhTeam::White;
				const FString TeamName = SimHarnessString(BotObj, TEXT("team"), TEXT("White"));
				if (!SimHarnessParseTeam(TeamName, Team))
				{
					OutError = FString::Printf(TEXT("SetupScenario: bots[%d].team '%s' is not White or Black"), Index, *TeamName);
					return false;
				}
				const int32 IndexOnTeam = (Team == EUwhTeam::White) ? ++WhiteCount : ++BlackCount;
				const FString DefaultName = FString::Printf(TEXT("Bot-%s-%d"), SimHarnessTeamWord(Team), IndexOnTeam);
				// Default Y: the classic restart spot, the centre of lane 5 (PoolWidthY / 2 + 125).
				const float Y = static_cast<float>(SimHarnessNumber(BotObj, TEXT("y"), GM->GetCourtGeometry().default_restart_y));

				// Skills: an object overlays a default profile field by field (partial objects are
				// fine, and the keys are the UPROPERTY names, case-insensitively); null or missing
				// draws a random profile off the seeded stream.
				FSnorkelerSkills Skills;
				const TSharedPtr<FJsonObject>* SkillsObjPtr = nullptr;
				const bool bHasSkillsObject = BotObj->TryGetObjectField(TEXT("skills"), SkillsObjPtr) && SkillsObjPtr && SkillsObjPtr->IsValid();
				if (bHasSkillsObject)
				{
					if (!FJsonObjectConverter::JsonObjectToUStruct(SkillsObjPtr->ToSharedRef(), &Skills, 0, 0))
					{
						OutError = FString::Printf(TEXT("SetupScenario: bots[%d].skills could not be read into FSnorkelerSkills"), Index);
						return false;
					}
					if (!(*SkillsObjPtr)->HasField(TEXT("Name")) || Skills.Name.IsEmpty())
					{
						Skills.Name = DefaultName;
					}
				}
				else
				{
					Skills = FSnorkelerSkills::MakeRandom(Rng, DefaultName);
				}

				ASnorkelerCharacter* Bot = GM->SpawnBot(Team, Y, Skills);
				if (!Bot)
				{
					OutError = FString::Printf(TEXT("SetupScenario: bots[%d] (%s) failed to spawn"), Index, *Skills.Name);
					return false;
				}
				SpawnedBots.Add(Bot);

				// "position": the spec knows which position each bot is meant to hold (a play's
				// BuildRunSpec names them); pin it, because the AI's own dealing goes by roster index
				// and only agrees with the spec when the roster is a prefix of the formation order.
				FString PositionName;
				if (BotObj->TryGetStringField(TEXT("position"), PositionName) && !PositionName.IsEmpty())
				{
					EUwhPosition Position = EUwhPosition::LF;
					if (!UwhPositionFromName(PositionName, Position))
					{
						OutError = FString::Printf(TEXT("SetupScenario: bots[%d].position '%s' is not a position"), Index, *PositionName);
						return false;
					}
					if (ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(Bot->GetController()))
					{
						AI->PinPosition(Position);
					}
				}

				if (OutBotsEcho)
				{
					TSharedRef<FJsonObject> Echo = MakeShared<FJsonObject>();
					Echo->SetStringField(TEXT("team"), SimHarnessTeamWord(Team));
					Echo->SetNumberField(TEXT("y"), static_cast<double>(Y));
					Echo->SetObjectField(TEXT("skills"), SimHarnessSkillsToJson(Skills));
					OutBotsEcho->Add(MakeShareable(new FJsonValueObject(Echo)));
				}
			}
		}
	}

	// ---- 6. kickoff positions ----------------------------------------------------
	// Score to 0-0, puck to the centre spot, every swimmer to its wall (a spectator human stays
	// parked), every AI state reset.
	GM->ResetMatch();

	// ---- 7. full lungs all round -------------------------------------------------
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		ASnorkelerCharacter* Swimmer = *It;
		if (!IsValid(Swimmer)) { continue; }
		if (UBreathComponent* B = Swimmer->GetBreath()) { B->SetBreathFraction(1.f); }
	}

	// ---- 8. puck -----------------------------------------------------------------
	APuckActor* Puck = SimHarnessFindPuck(World);
	{
		const TArray<TSharedPtr<FJsonValue>>* PuckXY = nullptr;
		if (Spec->TryGetArrayField(TEXT("puck"), PuckXY) && PuckXY)
		{
			double PX = 0.0;
			double PY = 0.0;
			if (PuckXY->Num() < 2 || !(*PuckXY)[0].IsValid() || !(*PuckXY)[1].IsValid()
				|| !(*PuckXY)[0]->TryGetNumber(PX) || !(*PuckXY)[1]->TryGetNumber(PY))
			{
				OutError = TEXT("SetupScenario: puck must be [x, y]");
				return false;
			}
			if (!Puck)
			{
				OutError = TEXT("SetupScenario: puck given but the level has no APuckActor");
				return false;
			}
			// All three components double: FVector's (FArg, FArg, FArg) ctor takes one arithmetic type.
			Puck->ResetTo(FVector(PX, PY, static_cast<double>(Puck->GetRestZ())));
		}
	}

	// ---- 9. place ----------------------------------------------------------------
	TSet<int32> PlacedBots;
	{
		const TArray<TSharedPtr<FJsonValue>>* PlaceArray = nullptr;
		if (Spec->TryGetArrayField(TEXT("place"), PlaceArray) && PlaceArray)
		{
			for (int32 Index = 0; Index < PlaceArray->Num(); ++Index)
			{
				const TSharedPtr<FJsonObject>* EntryPtr = nullptr;
				if (!(*PlaceArray)[Index].IsValid() || !(*PlaceArray)[Index]->TryGetObject(EntryPtr) || !EntryPtr || !EntryPtr->IsValid())
				{
					OutError = FString::Printf(TEXT("SetupScenario: place[%d] is not an object"), Index);
					return false;
				}
				const TSharedPtr<FJsonObject> Entry = *EntryPtr;
				const int32 BotIndex = static_cast<int32>(SimHarnessNumber(Entry, TEXT("bot"), -1.0));
				if (!SpawnedBots.IsValidIndex(BotIndex) || !IsValid(SpawnedBots[BotIndex]))
				{
					OutError = FString::Printf(TEXT("SetupScenario: place[%d].bot %d is not a spawned bot (0..%d)"),
						Index, BotIndex, SpawnedBots.Num() - 1);
					return false;
				}
				ASnorkelerCharacter* Bot = SpawnedBots[BotIndex];
				USnorkelerMovementComponent* MC = Bot->GetSnorkelerMovement();
				const bool bDown = SimHarnessBool(Entry, TEXT("down"), false);

				// Missing coordinates keep the bot's current ones; a missing Z is the natural height
				// for the depth asked for (bottom rest or the float depth).
				FVector Loc = Bot->GetActorLocation();
				Loc.X = SimHarnessNumber(Entry, TEXT("x"), Loc.X);
				Loc.Y = SimHarnessNumber(Entry, TEXT("y"), Loc.Y);
				Loc.Z = SimHarnessHasNumber(Entry, TEXT("z"))
					? SimHarnessNumber(Entry, TEXT("z"), Loc.Z)
					: (bDown ? SimHarnessBottomZ(Bot) : SimHarnessSurfaceZ(Bot, GM));

				SimHarnessDropPuck(Bot);
				if (MC)
				{
					if (bDown) { SimHarnessSwimCapsule(Bot); MC->ResetToBottomAt(Loc); }
					else       { MC->ResetToSurfaceAt(Loc); }
				}
				else
				{
					Bot->SetActorLocation(Loc, false, nullptr, ETeleportType::TeleportPhysics);
				}
				if (SimHarnessHasNumber(Entry, TEXT("yaw")))
				{
					SimHarnessSetYaw(Bot, SimHarnessNumber(Entry, TEXT("yaw"), 0.0));
				}
				if (SimHarnessHasNumber(Entry, TEXT("breath")))
				{
					if (UBreathComponent* B = Bot->GetBreath())
					{
						B->SetBreathFraction(static_cast<float>(SimHarnessNumber(Entry, TEXT("breath"), 1.0)));
					}
				}
				PlacedBots.Add(BotIndex);
			}
		}
	}

	// ---- 10. carrier -------------------------------------------------------------
	// Hand the puck to one bot. A bot with no `place` entry of its own is first put on the bottom
	// 100 cm behind the puck (toward its own goal: White defends the WEST end, so -X for White and
	// +X for Black), facing its attack direction - its stick point then lands about where the puck
	// already is, so the hand-over hardly moves it. TransferTo accepts a puck that nobody holds
	// (the "victim" is simply nobody), so no special path is needed.
	if (SimHarnessHasNumber(SpecPtr, TEXT("carrier")))
	{
		const int32 BotIndex = static_cast<int32>(SimHarnessNumber(SpecPtr, TEXT("carrier"), -1.0));
		if (!SpawnedBots.IsValidIndex(BotIndex) || !IsValid(SpawnedBots[BotIndex]))
		{
			OutError = FString::Printf(TEXT("SetupScenario: carrier %d is not a spawned bot (0..%d)"), BotIndex, SpawnedBots.Num() - 1);
			return false;
		}
		if (!Puck)
		{
			OutError = TEXT("SetupScenario: carrier given but the level has no APuckActor");
			return false;
		}
		ASnorkelerCharacter* Bot = SpawnedBots[BotIndex];
		if (!PlacedBots.Contains(BotIndex))
		{
			const bool bWhite = (Bot->GetTeam() == EUwhTeam::White);
			const FVector PuckLoc = Puck->GetActorLocation();
			const FVector Loc(PuckLoc.X + (bWhite ? -100.0 : 100.0), PuckLoc.Y, SimHarnessBottomZ(Bot));
			if (USnorkelerMovementComponent* MC = Bot->GetSnorkelerMovement())
			{
				SimHarnessSwimCapsule(Bot);
				MC->ResetToBottomAt(Loc);
			}
			else
			{
				Bot->SetActorLocation(Loc, false, nullptr, ETeleportType::TeleportPhysics);
			}
			SimHarnessSetYaw(Bot, static_cast<double>(GM->GetTeamStartYaw(Bot->GetTeam())));
		}
		if (!Puck->TransferTo(Bot))
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Sim] %s: TransferTo refused the hand-over to %s"), *RunName, *SimHarnessNameOf(Bot));
		}
	}

	// ---- 11. every brain back to its opening state -------------------------------
	for (TActorIterator<ASnorkelerAIController> It(World); It; ++It)
	{
		if (IsValid(*It)) { It->ResetAiState(); }
	}

	// ---- 11b. the camera rig, if "human": "camera", follows the puck from the first sample ----------
	if (ASnorkelerCameraRigPawn* Rig = GM->GetCameraRig())
	{
		Rig->SetAutoTracking(true);
	}

	// ---- 11c. coach mode: plays, team modes, breath rule, opponent staging ---------
	// docs/coach_mode.md "The sim harness". Everything here is inert in an ordinary run spec: the
	// keys are optional and the subsystem is idle until a play is loaded.
	UUwhPlaybookSubsystem* Playbook = UUwhPlaybookSubsystem::Get(World);
	// Whatever the previous run of the batch armed must not fire into this one.
	World->GetTimerManager().ClearTimer(GSimHarnessPlayStartTimer);
	World->GetTimerManager().ClearTimer(GSimHarnessAdvantageTimer);
	// Nothing coach-mode survives from the previous run of the batch: no play, no team mode, no
	// breath rule. Without this a scripted run bled into the plain kick-off that followed it
	// (its play still started, its passive defence still could not steal), which is exactly the
	// A/B the harness exists to make honest. Referees and the parked human are not respawned per
	// run, so their breath mode is reset here too.
	if (Playbook)
	{
		Playbook->UnloadAll();
		Playbook->SetTeamMode(EUwhTeam::White, EUwhOpponentMode::Default);
		Playbook->SetTeamMode(EUwhTeam::Black, EUwhOpponentMode::Default);
	}
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		if (!IsValid(*It)) { continue; }
		if (UBreathComponent* B = It->GetBreath()) { B->SetBreathMode(0); }
	}
	bool bWhitePlay = false;
	bool bBlackPlay = false;
	{
		const TSharedPtr<FJsonObject>* PlaysPtr = nullptr;
		const bool bHasPlays = Spec->TryGetObjectField(TEXT("plays"), PlaysPtr) && PlaysPtr && PlaysPtr->IsValid();
		if (bHasPlays)
		{
			if (!Playbook)
			{
				OutError = TEXT("SetupScenario: \"plays\" needs the UUwhPlaybookSubsystem, which this world has not got");
				return false;
			}
			Playbook->UnloadAll();
			for (const TPair<FString, TSharedPtr<FJsonValue>> Entry : (*PlaysPtr)->Values)
			{
				EUwhTeam Team = EUwhTeam::White;
				if (!SimHarnessParseTeam(Entry.Key, Team))
				{
					OutError = FString::Printf(TEXT("SetupScenario: plays['%s'] is not White or Black"), *Entry.Key);
					return false;
				}
				FString PlayJson;
				FString Problem;
				if (!SimHarnessPlayJson(Entry.Value, PlayJson, Problem))
				{
					OutError = FString::Printf(TEXT("SetupScenario: plays['%s'] %s"), *Entry.Key, *Problem);
					return false;
				}
				if (!Playbook->LoadPlay(Team, PlayJson, Problem))
				{
					OutError = FString::Printf(TEXT("SetupScenario: plays['%s'] %s"), *Entry.Key, *Problem);
					return false;
				}
				if (Team == EUwhTeam::White) { bWhitePlay = true; }
				else                         { bBlackPlay = true; }
			}
		}
		else
		{
			// No play: the top-level strings stand in for the ones a play's setup would have carried,
			// so an ordinary run spec can still ask for a passive defence or an easy breath rule.
			FString ModeName;
			if (Spec->TryGetStringField(TEXT("opponents"), ModeName))
			{
				EUwhOpponentMode Mode = EUwhOpponentMode::Default;
				if (!SimHarnessParseOpponentMode(ModeName, Mode))
				{
					OutError = FString::Printf(TEXT("SetupScenario: opponents '%s' is not default / static / passive / scripted"), *ModeName);
					return false;
				}
				if (!Playbook)
				{
					OutError = TEXT("SetupScenario: \"opponents\" needs the UUwhPlaybookSubsystem, which this world has not got");
					return false;
				}
				// "The opponents" are the side the scenario is NOT built around: the carrier's
				// opposition when there is one, else Black (the human's opponents).
				EUwhTeam OpponentTeam = EUwhTeam::Black;
				if (SimHarnessHasNumber(SpecPtr, TEXT("carrier")))
				{
					const int32 CarrierIndex = static_cast<int32>(SimHarnessNumber(SpecPtr, TEXT("carrier"), -1.0));
					if (SpawnedBots.IsValidIndex(CarrierIndex) && IsValid(SpawnedBots[CarrierIndex]))
					{
						OpponentTeam = UwhOtherTeam(SpawnedBots[CarrierIndex]->GetTeam());
					}
				}
				Playbook->SetTeamMode(OpponentTeam, Mode);
			}
			FString BreathName;
			if (Spec->TryGetStringField(TEXT("breath"), BreathName))
			{
				uint8 BreathMode = 0;
				if (!SimHarnessParseBreathMode(BreathName, BreathMode))
				{
					OutError = FString::Printf(TEXT("SetupScenario: breath '%s' is not real / generous / off"), *BreathName);
					return false;
				}
				for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
				{
					if (!IsValid(*It)) { continue; }
					if (UBreathComponent* B = It->GetBreath()) { B->SetBreathMode(BreathMode); }
				}
			}
		}
	}

	// ---- 11d. opponent staging hooks ----------------------------------------------
	// docs/coach_mode.md: the three CMAS-ish starting pictures a play can ask for. "Their" side is
	// the one without a play (with neither side scripted, the carrier's opposition, else Black).
	{
		const FString OpponentStart = SimHarnessString(SpecPtr, TEXT("opponent_start"), FString()).TrimStartAndEnd().ToLower();
		if (!OpponentStart.IsEmpty())
		{
			EUwhTeam TheirTeam = EUwhTeam::Black;
			if (bWhitePlay != bBlackPlay)
			{
				TheirTeam = bWhitePlay ? EUwhTeam::Black : EUwhTeam::White;
			}
			else if (SimHarnessHasNumber(SpecPtr, TEXT("carrier")))
			{
				const int32 CarrierIndex = static_cast<int32>(SimHarnessNumber(SpecPtr, TEXT("carrier"), -1.0));
				if (SpawnedBots.IsValidIndex(CarrierIndex) && IsValid(SpawnedBots[CarrierIndex]))
				{
					TheirTeam = UwhOtherTeam(SpawnedBots[CarrierIndex]->GetTeam());
				}
			}
			const TArray<ASnorkelerCharacter*> Theirs = SimHarnessBotsOf(SpawnedBots, TheirTeam);
			const TArray<ASnorkelerCharacter*> Ours = SimHarnessBotsOf(SpawnedBots, UwhOtherTeam(TheirTeam));

			if (OpponentStart == TEXT("mirror_surface"))
			{
				// CMAS 17.5 equal puck: both sides face each other across the pool at the surface.
				// Bot i of theirs takes the point-mirror (through the pool centre) of bot i of ours.
				const double CentreX = GM->GetCourtGeometry().centre_spot.x;
				const double CentreY = GM->GetCourtGeometry().centre_spot.y;
				for (int32 Index = 0; Index < Theirs.Num(); ++Index)
				{
					if (!Ours.IsValidIndex(Index)) { break; }
					ASnorkelerCharacter* Bot = Theirs[Index];
					const FVector Counterpart = Ours[Index]->GetActorLocation();
					const FVector Mirror(2.0 * CentreX - Counterpart.X, 2.0 * CentreY - Counterpart.Y,
						SimHarnessSurfaceZ(Bot, GM));
					SimHarnessDropPuck(Bot);
					if (USnorkelerMovementComponent* MC = Bot->GetSnorkelerMovement())
					{
						MC->ResetToSurfaceAt(Mirror);
					}
					else
					{
						Bot->SetActorLocation(Mirror, false, nullptr, ETeleportType::TeleportPhysics);
					}
					SimHarnessSetYaw(Bot, static_cast<double>(GM->GetTeamStartYaw(Bot->GetTeam())));
				}
			}
			else if (OpponentStart == TEXT("advantage_line"))
			{
				// CMAS 17.6 advantage puck: the infringing side backs off 3 m toward its own goal.
				if (!Puck)
				{
					OutError = TEXT("SetupScenario: opponent_start 'advantage_line' needs a puck in the level");
					return false;
				}
				const FVector PuckLoc = Puck->GetActorLocation();
				const FBox Arena = GM->GetArena();
				for (ASnorkelerCharacter* Bot : Theirs)
				{
					const FVector Loc = Bot->GetActorLocation();
					const double Dist = FVector::Dist2D(Loc, PuckLoc);
					if (Dist > 300.0) { continue; }
					// Straight back down the line from the puck to their own goal line.
					FVector Dir(static_cast<double>(GM->GetGoalX(Bot->GetTeam())) - PuckLoc.X, 0.0, 0.0);
					if (!Dir.Normalize())
					{
						Dir = FVector((Bot->GetTeam() == EUwhTeam::White) ? -1.0 : 1.0, 0.0, 0.0);
					}
					FVector Target = PuckLoc + Dir * (Dist + 300.0);
					Target.X = FMath::Clamp(Target.X, Arena.Min.X + 60.0, Arena.Max.X - 60.0);
					Target.Y = FMath::Clamp(Loc.Y, Arena.Min.Y + 60.0, Arena.Max.Y - 60.0);
					Target.Z = SimHarnessBottomZ(Bot);
					SimHarnessDropPuck(Bot);
					if (USnorkelerMovementComponent* MC = Bot->GetSnorkelerMovement())
					{
						SimHarnessSwimCapsule(Bot);
						MC->ResetToBottomAt(Target);
					}
					else
					{
						Bot->SetActorLocation(Target, false, nullptr, ETeleportType::TeleportPhysics);
					}
				}
			}
			else if (OpponentStart == TEXT("advantage_taker"))
			{
				// They take possession a second after the buzzer, as the rule gives them five seconds
				// to. A timer rather than a hand-over now: the puck must be theirs in LIVE play, and
				// TransferTo on a dead ball would simply be undone by the restart.
				FTimerDelegate Delegate = FTimerDelegate::CreateWeakLambda(World, [World, TheirTeam]()
				{
					APuckActor* LivePuck = SimHarnessFindPuck(World);
					if (!LivePuck) { return; }
					const FVector PuckLoc = LivePuck->GetActorLocation();
					ASnorkelerCharacter* Nearest = nullptr;
					double Best = TNumericLimits<double>::Max();
					for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
					{
						ASnorkelerCharacter* Who = *It;
						if (!IsValid(Who) || Who->bSpectator || Who->bReferee) { continue; }
						if (Who->GetTeam() != TheirTeam) { continue; }
						const double D = FVector::Dist2D(Who->GetActorLocation(), PuckLoc);
						if (D < Best) { Best = D; Nearest = Who; }
					}
					if (Nearest) { LivePuck->TransferTo(Nearest); }
				});
				World->GetTimerManager().SetTimer(GSimHarnessAdvantageTimer, Delegate, 1.f, false);
			}
			else
			{
				OutError = FString::Printf(TEXT("SetupScenario: opponent_start '%s' is not mirror_surface / advantage_line / advantage_taker"),
					*OpponentStart);
				return false;
			}
		}
	}

	// ---- 12. kickoff or live play --------------------------------------------------
	// ResetMatch left the match in the Ready phase (referees signalling, players held on their walls
	// for KickoffReadySeconds, then the buzzer). That is the real kickoff and the default for a plain
	// line-up; a scenario that PLACES bots or hands the puck to a carrier is mid-play by construction,
	// so play is made live at once (the buzzer now) - otherwise the dead-ball rule would send every
	// placed bot back to its wall and drop the carried puck. "kickoff": true / false overrides.
	{
		const bool bStaged = Spec->HasField(TEXT("place")) || Spec->HasField(TEXT("carrier")) || Spec->HasField(TEXT("puck"));
		const bool bKickoff = SimHarnessBool(SpecPtr, TEXT("kickoff"), !bStaged);
		if (!bKickoff)
		{
			GM->OnBuzzer();
		}

		// ---- 12b. the play clock starts at LIVE play --------------------------------
		// A staged scenario is live now, so the play starts now. A kick-off one is still in Ready
		// (the game mode blows the buzzer itself KickoffReadySeconds later), and starting the clock
		// there would spend the play's first seconds on the dead ball: poll for the buzzer instead.
		if (Playbook && (bWhitePlay || bBlackPlay))
		{
			if (!bKickoff)
			{
				Playbook->Start();
			}
			else
			{
				FTimerDelegate Delegate = FTimerDelegate::CreateWeakLambda(World, [World]()
				{
					const ASnorkelerGameMode* Mode = World->GetAuthGameMode<ASnorkelerGameMode>();
					if (Mode && !Mode->IsPlayLive()) { return; }
					if (UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(World))
					{
						Book->Start();
					}
					World->GetTimerManager().ClearTimer(GSimHarnessPlayStartTimer);
				});
				World->GetTimerManager().SetTimer(GSimHarnessPlayStartTimer, Delegate, 0.05f, true);
			}
		}
	}

	UE_LOG(LogSnorkeler, Log, TEXT("[Sim] scenario '%s' set up: %d bot(s), %d referee(s), seed %d, White %s, Black %s, phase %s%s"),
		*RunName, SpawnedBots.Num(), GM->GetReferees().Num(), Seed,
		UwhFormationName(GM->WhiteFormation), UwhFormationName(GM->BlackFormation), UwhMatchPhaseName(GM->GetMatchPhase()),
		(bWhitePlay || bBlackPlay)
			? *FString::Printf(TEXT(", plays: %s%s"), bWhitePlay ? TEXT("White ") : TEXT(""), bBlackPlay ? TEXT("Black") : TEXT(""))
			: TEXT(""));
	return true;
}

FString USimScenarioLibrary::SampleRowJson(UObject* WorldContextObject, float T)
{
	UWorld* World = GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::ReturnNull) : nullptr;
	if (!World) { return TEXT("{}"); }

	const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>();
	const APuckActor* Puck = SimHarnessFindPuck(World);
	const FVector PuckLoc = Puck ? Puck->GetActorLocation() : FVector::ZeroVector;
	const ASnorkelerCharacter* Carrier = Puck ? Puck->GetCarrier() : nullptr;

	FString Out;
	TSharedRef<FSimHarnessJsonWriter> Writer = FSimHarnessJsonWriterFactory::Create(&Out);
	Writer->WriteObjectStart();

	Writer->WriteRawJSONValue(TEXT("t"), SimHarnessFixed(static_cast<double>(T), 3));

	Writer->WriteArrayStart(TEXT("puck"));
	Writer->WriteValue(FMath::RoundToInt32(PuckLoc.X));
	Writer->WriteValue(FMath::RoundToInt32(PuckLoc.Y));
	Writer->WriteRawJSONValue(SimHarnessFixed(PuckLoc.Z, 1));
	Writer->WriteArrayEnd();

	if (Puck)
	{
		const FRotator PuckRot = Puck->GetActorRotation();
		Writer->WriteArrayStart(TEXT("puck_rot"));
		Writer->WriteRawJSONValue(SimHarnessFixed(static_cast<double>(PuckRot.Pitch), 1));
		Writer->WriteRawJSONValue(SimHarnessFixed(static_cast<double>(PuckRot.Yaw), 1));
		Writer->WriteRawJSONValue(SimHarnessFixed(static_cast<double>(PuckRot.Roll), 1));
		Writer->WriteArrayEnd();
	}

	Writer->WriteValue(TEXT("carrier"), SimHarnessNameOf(Carrier));
	Writer->WriteValue(TEXT("motion"), Puck ? static_cast<int32>(Puck->GetMotionState()) : -1);

	Writer->WriteArrayStart(TEXT("score"));
	Writer->WriteValue(GM ? GM->ScoreWhite : 0);
	Writer->WriteValue(GM ? GM->ScoreBlack : 0);
	Writer->WriteArrayEnd();

	// Match phase (docs/referees.md): "Playing" / "GoalSignal" / "PuckReturn" / "Ready".
	Writer->WriteValue(TEXT("phase"), FString(GM ? UwhMatchPhaseName(GM->GetMatchPhase()) : TEXT("Playing")));

	// The belt camera rig, only while the CAMERA RIG setup runs ("human": "camera", docs/camera_rig.md):
	// where the carriage is, where the lens points, and the tracker's state, so a run can score how well
	// AUTO keeps the puck in frame.
	if (const ASnorkelerCameraRigPawn* Rig = GM ? GM->GetCameraRig() : nullptr)
	{
		const FSnorkelerRigStatus S = Rig->GetStatus();
		Writer->WriteObjectStart(TEXT("rig"));
		Writer->WriteRawJSONValue(TEXT("x"), SimHarnessFixed(static_cast<double>(S.BeltX), 1));
		Writer->WriteRawJSONValue(TEXT("vx"), SimHarnessFixed(static_cast<double>(S.BeltVelocity), 1));
		Writer->WriteRawJSONValue(TEXT("pan"), SimHarnessFixed(static_cast<double>(S.PanDegrees), 2));
		Writer->WriteRawJSONValue(TEXT("tilt"), SimHarnessFixed(static_cast<double>(S.TiltDegrees), 2));
		Writer->WriteRawJSONValue(TEXT("zoom"), SimHarnessFixed(static_cast<double>(S.Zoom), 3));
		Writer->WriteRawJSONValue(TEXT("fov"), SimHarnessFixed(static_cast<double>(S.FieldOfView), 2));
		Writer->WriteValue(TEXT("auto"), S.bAutoTracking);
		Writer->WriteValue(TEXT("tracked"), S.bPuckTracked);
		Writer->WriteArrayStart(TEXT("loc"));
		Writer->WriteRawJSONValue(SimHarnessFixed(S.Location.X, 1));
		Writer->WriteRawJSONValue(SimHarnessFixed(S.Location.Y, 1));
		Writer->WriteRawJSONValue(SimHarnessFixed(S.Location.Z, 1));
		Writer->WriteArrayEnd();
		Writer->WriteArrayStart(TEXT("aim"));
		Writer->WriteRawJSONValue(SimHarnessFixed(S.AimDirection.X, 4));
		Writer->WriteRawJSONValue(SimHarnessFixed(S.AimDirection.Y, 4));
		Writer->WriteRawJSONValue(SimHarnessFixed(S.AimDirection.Z, 4));
		Writer->WriteArrayEnd();
		Writer->WriteObjectEnd();
	}

	// Coach mode (docs/coach_mode.md): the play phase each side is in. Written only while a play is
	// loaded, so every row of every ordinary run is byte-for-byte what it always was.
	const UUwhPlaybookSubsystem* Playbook = UUwhPlaybookSubsystem::Get(World);
	const bool bHasPlay = Playbook && (Playbook->HasPlay(EUwhTeam::White) || Playbook->HasPlay(EUwhTeam::Black));
	if (bHasPlay)
	{
		Writer->WriteObjectStart(TEXT("play_phase"));
		Writer->WriteValue(TEXT("white"), Playbook->HasPlay(EUwhTeam::White) ? Playbook->GetPhaseId(EUwhTeam::White) : FString());
		Writer->WriteValue(TEXT("black"), Playbook->HasPlay(EUwhTeam::Black) ? Playbook->GetPhaseId(EUwhTeam::Black) : FString());
		Writer->WriteObjectEnd();
	}

	Writer->WriteArrayStart(TEXT("pawns"));
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		const ASnorkelerCharacter* Pawn = *It;
		if (!IsValid(Pawn)) { continue; }
		// Spectators are in the world but not in the match; a pawn with no breath component is not
		// a swimmer the Python sampler would have listed either.
		if (Pawn->bSpectator) { continue; }
		const UBreathComponent* Breath = Pawn->GetBreath();
		if (!Breath) { continue; }

		const ASnorkelerAIController* Brain = Cast<ASnorkelerAIController>(Pawn->GetController());
		// A water referee: "team" REF, "pos" its role, "state" / "detail" from its own controller.
		const ASnorkelerRefereeController* RefBrain = Pawn->bReferee
			? Cast<ASnorkelerRefereeController>(Pawn->GetController()) : nullptr;
		const FVector Loc = Pawn->GetActorLocation();

		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("n"), SimHarnessNameOf(Pawn));
		Writer->WriteValue(TEXT("team"), Pawn->bReferee ? FString(TEXT("REF")) : FString(UwhTeamName(Pawn->GetTeam())));
		Writer->WriteValue(TEXT("ai"), Pawn->bAiPawn || Pawn->bReferee);
		Writer->WriteValue(TEXT("x"), FMath::RoundToInt32(Loc.X));
		Writer->WriteValue(TEXT("y"), FMath::RoundToInt32(Loc.Y));
		Writer->WriteValue(TEXT("z"), FMath::RoundToInt32(Loc.Z));
		Writer->WriteValue(TEXT("swim"), static_cast<int32>(Pawn->GetSwimState()));
		Writer->WriteRawJSONValue(TEXT("breath"), SimHarnessFixed(static_cast<double>(Breath->GetBreathFraction()), 3));
		Writer->WriteValue(TEXT("speed"), FMath::RoundToInt32(Pawn->GetVelocity().Size()));
		Writer->WriteValue(TEXT("carry"), Pawn->CarriedPuck.IsValid() ? 1 : 0);
		FString StateName;
		FString Detail;
		if (RefBrain)
		{
			StateName = RefBrain->GetRefStateName();
			Detail = RefBrain->GetRefDetail();
			Writer->WriteValue(TEXT("state"), StateName);
			Writer->WriteValue(TEXT("detail"), Detail);
			Writer->WriteValue(TEXT("pos"), RefBrain->GetRoleName());
		}
		else
		{
			StateName = Brain ? Brain->GetAiStateName() : FString();
			Detail = Brain ? Brain->GetAiDetail() : FString();
			Writer->WriteValue(TEXT("state"), StateName);
			Writer->WriteValue(TEXT("detail"), Detail);
			Writer->WriteValue(TEXT("pos"), Brain ? Brain->GetPositionName() : FString());
		}
		// "<phase>/<rule>" while the playbook drives this bot, else "" (only with a play loaded, so
		// pre-coach-mode rows keep their exact field list).
		if (bHasPlay)
		{
			Writer->WriteValue(TEXT("rule"), SimHarnessRuleOf(StateName, Detail));
		}
		Writer->WriteRawJSONValue(TEXT("blade"), SimHarnessFixed(FVector::Dist(Pawn->GetStickPoint(), PuckLoc), 1));
		Writer->WriteRawJSONValue(TEXT("yaw"), SimHarnessFixed(static_cast<double>(FRotator::NormalizeAxis(Pawn->GetActorRotation().Yaw)), 1));
		Writer->WriteRawJSONValue(TEXT("tilt"), SimHarnessFixed(static_cast<double>(Pawn->GetCurrentTilt()), 1));
		const uint32 DiveFlags = Pawn->GetReplayDiveFlags();
		if (DiveFlags != 0u) { Writer->WriteValue(TEXT("dive"), static_cast<int32>(DiveFlags)); }
		const uint32 AnimFlags = Pawn->GetReplayAnimFlags();
		if (AnimFlags != 0u) { Writer->WriteValue(TEXT("anim"), static_cast<int32>(AnimFlags)); }
		const float ReachW = Pawn->GetReplayStickReachWeight();
		if (ReachW > 0.01f) { Writer->WriteRawJSONValue(TEXT("reach"), SimHarnessFixed(static_cast<double>(ReachW), 2)); }
		const int32 Sig = static_cast<int32>(Pawn->GetSignal());
		if (Sig != 0) { Writer->WriteValue(TEXT("sig"), Sig); }
		Writer->WriteObjectEnd();
	}
	Writer->WriteArrayEnd();

	Writer->WriteObjectEnd();
	Writer->Close();
	return Out;
}

FString USimScenarioLibrary::GetHarnessStatusJson()
{
	const FSimHarnessStatus& S = GSimHarnessStatus;
	FString Out;
	TSharedRef<FSimHarnessJsonWriter> Writer = FSimHarnessJsonWriterFactory::Create(&Out);
	Writer->WriteObjectStart();
	Writer->WriteValue(TEXT("active"), S.bActive);
	Writer->WriteValue(TEXT("phase"), S.Phase);
	Writer->WriteValue(TEXT("batch"), S.Batch);
	Writer->WriteValue(TEXT("total"), S.Total);
	Writer->WriteValue(TEXT("done"), S.Done);
	Writer->WriteValue(TEXT("current"), S.Current);
	Writer->WriteRawJSONValue(TEXT("run_t"), SimHarnessFixed(S.RunT, 3));
	Writer->WriteRawJSONValue(TEXT("wall_seconds"), SimHarnessFixed(S.WallSeconds, 3));
	Writer->WriteRawJSONValue(TEXT("sim_seconds"), SimHarnessFixed(S.SimSeconds, 3));
	Writer->WriteValue(TEXT("error"), S.Error);
	Writer->WriteObjectEnd();
	Writer->Close();
	return Out;
}

// ===========================================================================
// USimHarnessSubsystem
// ===========================================================================
void USimHarnessSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	// -SimServe=<dir> keeps the process alive after (or instead of) the command-line batch and runs
	// whatever specs are dropped into that directory; see the class comment.
	if (FParse::Value(FCommandLine::Get(), TEXT("SimServe="), ServeDir) && !ServeDir.IsEmpty())
	{
		ServeDir = ServeDir.TrimQuotes();
		FPaths::NormalizeDirectoryName(ServeDir);
		IFileManager::Get().MakeDirectory(*ServeDir, true);
	}
	else
	{
		ServeDir.Reset();
	}

	// No -SimSpec= on the command line (every editor session, every normal game): stay inert, unless
	// we are serving, in which case the process idles here waiting for work.
	const bool bHasSpec = FParse::Value(FCommandLine::Get(), TEXT("SimSpec="), SpecPath) && !SpecPath.IsEmpty();
	if (!bHasSpec && ServeDir.IsEmpty())
	{
		return;
	}

	BatchWallStart = FPlatformTime::Seconds();
	GSimHarnessStatus.bActive = true;

	// The converter's prompt is built from the engine's OWN verb / sensor tables (docs/coach_mode.md
	// "The prompt"), so every headless boot leaves a fresh dump where Scripts/coach_convert.py looks
	// for it. Cheap, world-independent (FUwhPlayLoader::DumpVocabulary is static) and never fatal.
	{
		const FString VocabularyDir = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Playbook"));
		const FString VocabularyPath = FPaths::Combine(VocabularyDir, TEXT("vocabulary.json"));
		IFileManager::Get().MakeDirectory(*VocabularyDir, true);
		if (FFileHelper::SaveStringToFile(FUwhPlayLoader::DumpVocabulary(), *VocabularyPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			UE_LOG(LogSnorkeler, Log, TEXT("[Sim] playbook vocabulary -> %s"), *VocabularyPath);
		}
		else
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Sim] could not write the playbook vocabulary to %s"), *VocabularyPath);
		}
	}

	// Every engine tick advances exactly 1/hz s of game time, whatever the wall clock does - and
	// with the fixed step on, the engine neither sleeps nor throttles between frames. (Hz is the
	// default until a batch spec says otherwise; LoadBatchSpec re-applies it per batch.)
	FApp::SetUseFixedTimeStep(true);
	FApp::SetFixedDeltaTime(1.0 / Hz);

	TickerHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &USimHarnessSubsystem::TickHarness));

	if (!bHasSpec)
	{
		Phase = ESimHarnessPhase::Serving;
		NextServePoll = 0.0;
		PublishStatus(TEXT("serving"));
		UE_LOG(LogSnorkeler, Log, TEXT("[Sim] serving %s: drop <name>.spec.json in it to run a batch, `stop` to exit"), *ServeDir);
		return;
	}

	SpecPath = SpecPath.TrimQuotes();
	FPaths::NormalizeFilename(SpecPath);
	// Until the spec says otherwise, output lands next to it, so an early failure still has
	// somewhere to leave its done.json.
	OutDir = FPaths::GetPath(SpecPath);
	BatchName = FPaths::GetBaseFilename(SpecPath);

	FString Error;
	if (!LoadBatchSpec(SpecPath, FPaths::GetPath(SpecPath), Error))
	{
		FinishBatch(false, Error);
		return;
	}

	Phase = ESimHarnessPhase::WaitingForWorld;
	PublishStatus(TEXT("waiting"));

	UE_LOG(LogSnorkeler, Log, TEXT("[Sim] batch '%s': %d run(s), %.0f Hz fixed step, sampling at %.1f Hz, warmup %.1f s, out %s"),
		*BatchName, Runs.Num(), Hz, SampleHz, WarmupSeconds, *OutDir);
}

bool USimHarnessSubsystem::LoadBatchSpec(const FString& Path, const FString& DefaultOutDir, FString& OutError)
{
	OutError.Reset();

	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Path))
	{
		OutError = FString::Printf(TEXT("cannot read the batch spec %s"), *Path);
		return false;
	}
	TSharedPtr<FJsonObject> Batch;
	TSharedRef<TJsonReader<TCHAR>> Reader = TJsonReaderFactory<TCHAR>::Create(Text);
	if (!FJsonSerializer::Deserialize(Reader, Batch) || !Batch.IsValid())
	{
		OutError = FString::Printf(TEXT("batch spec is not a JSON object: %s"), *Reader->GetErrorMessage());
		return false;
	}

	// A served spec is "<name>.spec.json", so the fallback batch name drops both extensions.
	FString Fallback = FPaths::GetBaseFilename(Path);
	if (Fallback.EndsWith(TEXT(".spec"))) { Fallback.LeftChopInline(5); }

	BatchName = SimHarnessString(Batch, TEXT("batch"), Fallback);
	// No "out": next to the spec for the command-line batch (as it always was), <dir>/<name> for a
	// served one, so several specs dropped in the same directory do not overwrite each other.
	OutDir = SimHarnessString(Batch, TEXT("out"),
		DefaultOutDir.IsEmpty() ? FPaths::Combine(FPaths::GetPath(Path), BatchName) : DefaultOutDir);
	FPaths::NormalizeDirectoryName(OutDir);
	Hz = FMath::Max(1.0, SimHarnessNumber(Batch, TEXT("hz"), 30.0));
	SampleHz = FMath::Max(0.01, SimHarnessNumber(Batch, TEXT("sample_hz"), 10.0));
	WarmupSeconds = FMath::Max(0.0, SimHarnessNumber(Batch, TEXT("warmup"), 1.0));
	StepJitter = FMath::Clamp(SimHarnessNumber(Batch, TEXT("step_jitter"), 0.0), 0.0, 0.9);
	StepJitterRng.Initialize(0x51A7);

	Runs.Reset();
	const TArray<TSharedPtr<FJsonValue>>* RunsArray = nullptr;
	if (Batch->TryGetArrayField(TEXT("runs"), RunsArray) && RunsArray)
	{
		Runs = *RunsArray;
	}
	if (Runs.Num() == 0)
	{
		OutError = TEXT("batch spec has no runs");
		return false;
	}
	if (!IFileManager::Get().MakeDirectory(*OutDir, true))
	{
		OutError = FString::Printf(TEXT("cannot create the output directory %s"), *OutDir);
		return false;
	}

	// Per-batch counters back to zero: a served process runs many batches in a row.
	RunIndex = 0;
	RunName.Reset();
	Rows.Reset();
	BotsEcho.Reset();
	Summaries.Reset();
	TotalWallSeconds = 0.0;
	TotalSimSeconds = 0.0;
	BatchWallStart = FPlatformTime::Seconds();
	FApp::SetFixedDeltaTime(1.0 / Hz);
	return true;
}

void USimHarnessSubsystem::Deinitialize()
{
	if (TickerHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(TickerHandle);
		TickerHandle.Reset();
	}
	Super::Deinitialize();
}

void USimHarnessSubsystem::PublishStatus(const TCHAR* InPhase, const FString& Error) const
{
	GSimHarnessStatus.bActive = (Phase != ESimHarnessPhase::Inactive);
	GSimHarnessStatus.Phase = InPhase;
	GSimHarnessStatus.Batch = BatchName;
	GSimHarnessStatus.Total = Runs.Num();
	GSimHarnessStatus.Done = RunIndex;
	GSimHarnessStatus.Current = RunName;
	GSimHarnessStatus.WallSeconds = TotalWallSeconds;
	GSimHarnessStatus.SimSeconds = TotalSimSeconds;
	GSimHarnessStatus.Error = Error;
}

bool USimHarnessSubsystem::TickHarness(float /*DeltaTime*/)
{
	if (Phase == ESimHarnessPhase::Finished || Phase == ESimHarnessPhase::Inactive)
	{
		return false;
	}

	// The world has to be playing, with our game mode in charge and the pool built (the swimmers
	// register their water bounds off it, and SpawnBot needs those).
	UGameInstance* GI = GetGameInstance();
	UWorld* World = GI ? GI->GetWorld() : nullptr;
	if (!World || !World->HasBegunPlay()) { return true; }
	if (!World->GetAuthGameMode<ASnorkelerGameMode>()) { return true; }
	if (!SimHarnessHasPool(World)) { return true; }

	if (Phase == ESimHarnessPhase::Serving)
	{
		TickServe();
		return Phase != ESimHarnessPhase::Finished;
	}

	const double Now = World->GetTimeSeconds();

	if (Phase == ESimHarnessPhase::WaitingForWorld)
	{
		Phase = ESimHarnessPhase::Warmup;
		WarmupEndT = Now + WarmupSeconds;
		PublishStatus(TEXT("warmup"));
		UE_LOG(LogSnorkeler, Log, TEXT("[Sim] world ready at t=%.2f; warming up for %.1f s"), Now, WarmupSeconds);
		return true;
	}
	if (Phase == ESimHarnessPhase::Warmup)
	{
		if (Now < WarmupEndT) { return true; }
		Phase = ESimHarnessPhase::BetweenRuns;
	}
	if (Phase == ESimHarnessPhase::BetweenRuns)
	{
		// One world tick passes between a run's last sample and the next run's setup.
		StartNextRun(World);
		return Phase != ESimHarnessPhase::Finished;
	}

	// A jittered step (batch "step_jitter") applies to the NEXT engine frame; the harness's own
	// clocks are world time, so sampling and run length are unaffected.
	if (StepJitter > 0.0)
	{
		FApp::SetFixedDeltaTime((1.0 / Hz) * (1.0 + StepJitter * (2.0 * StepJitterRng.FRand() - 1.0)));
	}

	// Running: sample on world time, exactly as the Python sampler does (one row per tick at most).
	const double T = Now - RunT0;
	GSimHarnessStatus.RunT = T;
	if (T >= NextSampleT)
	{
		NextSampleT += 1.0 / SampleHz;
		Rows.Add(USimScenarioLibrary::SampleRowJson(World, static_cast<float>(T)));
	}
	// A run ends at `seconds`, or as soon as a side reaches `stop_score` goals (a "game to 5"), in which
	// case `seconds` is only the safety cap.
	bool bScoreReached = false;
	if (RunStopScore > 0)
	{
		if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
		{
			bScoreReached = (GM->ScoreWhite >= RunStopScore) || (GM->ScoreBlack >= RunStopScore);
		}
	}
	if (T >= RunSeconds || bScoreReached)
	{
		// The last row carries the final score even when the sampler was not due this tick.
		if (bScoreReached && (Rows.Num() == 0 || T > NextSampleT - 1.0 / SampleHz + 1.0e-6))
		{
			Rows.Add(USimScenarioLibrary::SampleRowJson(World, static_cast<float>(T)));
		}
		FinishRun(World, T);
	}
	return Phase != ESimHarnessPhase::Finished;
}

void USimHarnessSubsystem::TickServe()
{
	// Wall time, not world time: the point of serve mode is that the process is IDLE between
	// batches, and an idle -nullrhi loop still ticks the world thousands of times a second.
	const double NowWall = FPlatformTime::Seconds();
	if (NowWall < NextServePoll) { return; }
	NextServePoll = NowWall + 0.5;

	IFileManager& Files = IFileManager::Get();
	const FString StopFile = FPaths::Combine(ServeDir, TEXT("stop"));
	if (Files.FileExists(*StopFile))
	{
		Files.Delete(*StopFile, false, true, true);
		UE_LOG(LogSnorkeler, Log, TEXT("[Sim] serve: stop requested, exiting"));
		Phase = ESimHarnessPhase::Finished;
		PublishStatus(TEXT("done"));
		FPlatformMisc::RequestExit(false);
		return;
	}

	// Only the wildcard's extension is portable across the file-manager implementations, so the
	// ".spec" half of "<name>.spec.json" is matched here rather than in the pattern.
	TArray<FString> Found;
	Files.FindFiles(Found, *(ServeDir / TEXT("*.json")), true, false);
	TArray<FString> Specs;
	for (const FString& Name : Found)
	{
		if (Name.EndsWith(TEXT(".spec.json"))) { Specs.Add(Name); }
	}
	if (Specs.Num() == 0) { return; }
	Specs.Sort();

	const FString Path = FPaths::Combine(ServeDir, Specs[0]);
	FString Error;
	if (!LoadBatchSpec(Path, FString(), Error))
	{
		// A spec we cannot even read is renamed anyway, or the directory would jam on it forever.
		UE_LOG(LogSnorkeler, Error, TEXT("[Sim] serve: %s: %s"), *Specs[0], *Error);
		Files.Move(*SimHarnessServeDonePath(Path), *Path, true, true);
		return;
	}
	ServePendingSpec = Path;
	Phase = ESimHarnessPhase::BetweenRuns;
	PublishStatus(TEXT("running"));
	UE_LOG(LogSnorkeler, Log, TEXT("[Sim] serve: batch '%s' from %s: %d run(s), out %s"),
		*BatchName, *Specs[0], Runs.Num(), *OutDir);
}

void USimHarnessSubsystem::StartNextRun(UWorld* World)
{
	if (RunIndex >= Runs.Num())
	{
		FinishBatch(true, FString());
		return;
	}

	const TSharedPtr<FJsonObject>* RunObjPtr = nullptr;
	if (!Runs[RunIndex].IsValid() || !Runs[RunIndex]->TryGetObject(RunObjPtr) || !RunObjPtr || !RunObjPtr->IsValid())
	{
		FinishBatch(false, FString::Printf(TEXT("runs[%d] is not an object"), RunIndex));
		return;
	}
	RunSpec = *RunObjPtr;
	RunName = SimHarnessString(RunSpec, TEXT("name"), FString::Printf(TEXT("run%d"), RunIndex + 1));
	RunSeconds = FMath::Max(0.0, SimHarnessNumber(RunSpec, TEXT("seconds"), 60.0));
	RunStopScore = static_cast<int32>(SimHarnessNumber(RunSpec, TEXT("stop_score"), 0.0));
	// Per run, so a run's frame clock does not depend on where it sits in the batch.
	StepJitterRng.Initialize(0x51A7 ^ static_cast<int32>(SimHarnessNumber(RunSpec, TEXT("seed"), 0.0)));
	Rows.Reset();
	BotsEcho.Reset();

	UE_LOG(LogSnorkeler, Log, TEXT("[Sim] run %d/%d %s"), RunIndex + 1, Runs.Num(), *RunName);
	PublishStatus(TEXT("running"));
	WriteProgress();

	FString Error;
	if (!USimScenarioLibrary::SetupScenarioFromObject(World, RunSpec.ToSharedRef(), Error, &BotsEcho))
	{
		// One run that cannot be staged used to end the whole batch, so every run after it silently
		// went missing and the caller read the batch as "nothing passed". Record it and carry on: the
		// summary in done.json names the run and the reason.
		UE_LOG(LogSnorkeler, Error, TEXT("[Sim] run %d/%d %s could not be staged: %s"),
			RunIndex + 1, Runs.Num(), *RunName, *Error);
		FSimHarnessRunSummary Summary;
		Summary.Name = RunName;
		Summary.Error = Error;
		Summaries.Add(Summary);
		++RunIndex;
		Phase = ESimHarnessPhase::BetweenRuns;
		WriteProgress();
		return;
	}

	RunWallStart = FPlatformTime::Seconds();
	RunT0 = World->GetTimeSeconds();
	NextSampleT = 0.0;
	GSimHarnessStatus.RunT = 0.0;
	Phase = ESimHarnessPhase::Running;
}

void USimHarnessSubsystem::FinishRun(UWorld* World, double SimSeconds)
{
	const double WallSeconds = FPlatformTime::Seconds() - RunWallStart;
	const ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;

	// Coach mode: score the play's expectations once, at the end of the run (docs/coach_mode.md
	// "expect"). Only written when a play was loaded, so ordinary run files are unchanged.
	UUwhPlaybookSubsystem* Playbook = World ? UUwhPlaybookSubsystem::Get(World) : nullptr;
	const bool bHasPlay = Playbook && (Playbook->HasPlay(EUwhTeam::White) || Playbook->HasPlay(EUwhTeam::Black));
	// The run is over, so the play is over: settle what is still pending (never -> pass, by -> fail)
	// the same way a play that runs out of its own time does, so no verdict in the run file is null.
	if (bHasPlay) { Playbook->EndAllPlays(); }
	int32 ExpectPass = 0;
	int32 ExpectTotal = 0;

	// Header: everything but the rows goes through the JSON writer; the spec and the bots echo are
	// serialised objects spliced in raw, and the rows - already JSON text - are appended after the
	// writer has closed, so the file is never held twice in memory.
	FString Header;
	{
		TSharedRef<FSimHarnessJsonWriter> Writer = FSimHarnessJsonWriterFactory::Create(&Header);
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("format_version"), UwhReplay::kFormatVersion);
		Writer->WriteValue(TEXT("mode"), FString(TEXT("sim")));
		Writer->WriteValue(TEXT("setup"), FString(TEXT("sim")));
		Writer->WriteValue(TEXT("venue"), FString(TEXT("outdoor")));
		Writer->WriteValue(TEXT("court"), FString(UwhCourtSizeToken(GM ? GM->GetCourtSize() : EUwhCourtSize::Standard)));
		Writer->WriteValue(TEXT("pool"), FString(UwhPoolSizeToken(GM ? GM->GetPoolSize() : EUwhPoolSize::Pool50m)));
		Writer->WriteValue(TEXT("name"), RunName);
		Writer->WriteRawJSONValue(TEXT("spec"), RunSpec.IsValid() ? SimHarnessToString(RunSpec.ToSharedRef()) : FString(TEXT("{}")));

		TSharedRef<FJsonObject> BotsWrap = MakeShared<FJsonObject>();
		BotsWrap->SetArrayField(TEXT("bots"), BotsEcho);
		FString BotsText = SimHarnessToString(BotsWrap);   // {"bots":[...]}
		// Strip the wrapper down to the bare array.
		BotsText.RemoveFromStart(TEXT("{\"bots\":"));
		BotsText.RemoveFromEnd(TEXT("}"));
		Writer->WriteRawJSONValue(TEXT("bots"), BotsText.IsEmpty() ? FString(TEXT("[]")) : BotsText);

		Writer->WriteObjectStart(TEXT("formations"));
		Writer->WriteValue(TEXT("White"), FString(GM ? UwhFormationName(GM->WhiteFormation) : TEXT("3-3")));
		Writer->WriteValue(TEXT("Black"), FString(GM ? UwhFormationName(GM->BlackFormation) : TEXT("3-3")));
		Writer->WriteObjectEnd();

		Writer->WriteRawJSONValue(TEXT("hz"), SimHarnessFixed(Hz, 3));
		Writer->WriteRawJSONValue(TEXT("sample_hz"), SimHarnessFixed(SampleHz, 3));
		Writer->WriteRawJSONValue(TEXT("sim_seconds"), SimHarnessFixed(SimSeconds, 3));
		Writer->WriteRawJSONValue(TEXT("wall_seconds"), SimHarnessFixed(WallSeconds, 3));

		if (bHasPlay)
		{
			Writer->WriteObjectStart(TEXT("expect"));
			const EUwhTeam Sides[] = { EUwhTeam::White, EUwhTeam::Black };
			const TCHAR* SideKeys[] = { TEXT("white"), TEXT("black") };
			for (int32 Side = 0; Side < 2; ++Side)
			{
				Writer->WriteArrayStart(SideKeys[Side]);
				if (Playbook->HasPlay(Sides[Side]))
				{
					for (const FUwhExpectResult& R : Playbook->GetExpectResults(Sides[Side]))
					{
						Writer->WriteObjectStart();
						Writer->WriteValue(TEXT("id"), R.Id);
						// null = still pending when the run ended, i.e. neither met nor broken.
						Writer->WriteRawJSONValue(TEXT("ok"),
							(R.State < 0) ? TEXT("null") : (R.State > 0 ? TEXT("true") : TEXT("false")));
						Writer->WriteRawJSONValue(TEXT("at"), SimHarnessFixed(static_cast<double>(R.At), 3));
						Writer->WriteValue(TEXT("text"), R.Text);
						Writer->WriteObjectEnd();
						++ExpectTotal;
						if (R.State > 0) { ++ExpectPass; }
					}
				}
				Writer->WriteArrayEnd();
			}
			Writer->WriteObjectEnd();
			Writer->WriteRawJSONValue(TEXT("play_status"), Playbook->GetStatusJson());
		}

		Writer->WriteObjectEnd();
		Writer->Close();
	}
	// Header ends in the object's closing brace; reopen it for the rows.
	Header.RemoveFromEnd(TEXT("}"));

	int32 RowBytes = 0;
	for (const FString& Row : Rows) { RowBytes += Row.Len() + 1; }
	FString File;
	File.Reserve(Header.Len() + RowBytes + 16);
	File += Header;
	File += TEXT(",\"rows\":[");
	for (int32 Index = 0; Index < Rows.Num(); ++Index)
	{
		if (Index > 0) { File += TEXT(","); }
		File += Rows[Index];
	}
	File += TEXT("]}");

	const FString FileName = FPaths::MakeValidFileName(RunName, TEXT('_')) + TEXT(".json");
	SimHarnessSaveFile(FPaths::Combine(OutDir, FileName), File);

	FSimHarnessRunSummary Summary;
	Summary.Name = RunName;
	Summary.SimSeconds = SimSeconds;
	Summary.WallSeconds = WallSeconds;
	Summary.RowCount = Rows.Num();
	Summary.ExpectPass = ExpectPass;
	Summary.ExpectTotal = ExpectTotal;
	Summaries.Add(Summary);
	TotalWallSeconds += WallSeconds;
	TotalSimSeconds += SimSeconds;

	UE_LOG(LogSnorkeler, Log, TEXT("[Sim] run %d/%d %s done: %d rows, %.1f sim s in %.1f wall s (x%.1f)"),
		RunIndex + 1, Runs.Num(), *RunName, Rows.Num(), SimSeconds, WallSeconds,
		(WallSeconds > 1.0e-6) ? SimSeconds / WallSeconds : 0.0);

	Rows.Reset();
	++RunIndex;
	PublishStatus(TEXT("running"));
	WriteProgress();
	Phase = ESimHarnessPhase::BetweenRuns;
}

void USimHarnessSubsystem::WriteProgress() const
{
	FString Out;
	TSharedRef<FSimHarnessJsonWriter> Writer = FSimHarnessJsonWriterFactory::Create(&Out);
	Writer->WriteObjectStart();
	Writer->WriteValue(TEXT("batch"), BatchName);
	Writer->WriteValue(TEXT("total"), Runs.Num());
	Writer->WriteValue(TEXT("done"), RunIndex);
	Writer->WriteValue(TEXT("current"), RunName);
	Writer->WriteRawJSONValue(TEXT("wall_seconds"), SimHarnessFixed(TotalWallSeconds, 3));
	Writer->WriteRawJSONValue(TEXT("sim_seconds"), SimHarnessFixed(TotalSimSeconds, 3));
	Writer->WriteObjectEnd();
	Writer->Close();
	SimHarnessSaveFile(FPaths::Combine(OutDir, TEXT("progress.json")), Out);
}

void USimHarnessSubsystem::FinishBatch(bool bOk, const FString& Error)
{
	if (Phase == ESimHarnessPhase::Finished) { return; }
	// In serve mode the process stays up for the next spec instead of exiting.
	const bool bServing = !ServeDir.IsEmpty();
	Phase = bServing ? ESimHarnessPhase::Serving : ESimHarnessPhase::Finished;

	if (bOk)
	{
		UE_LOG(LogSnorkeler, Log, TEXT("[Sim] batch '%s' done: %d run(s), %.1f sim s in %.1f wall s"),
			*BatchName, Summaries.Num(), TotalSimSeconds, TotalWallSeconds);
	}
	else
	{
		UE_LOG(LogSnorkeler, Error, TEXT("[Sim] batch '%s' FAILED: %s"), *BatchName, *Error);
	}

	FString Out;
	TSharedRef<FSimHarnessJsonWriter> Writer = FSimHarnessJsonWriterFactory::Create(&Out);
	Writer->WriteObjectStart();
	Writer->WriteValue(TEXT("batch"), BatchName);
	Writer->WriteValue(TEXT("total"), Runs.Num());
	Writer->WriteValue(TEXT("done"), Summaries.Num());
	Writer->WriteValue(TEXT("current"), bOk ? FString() : RunName);
	Writer->WriteRawJSONValue(TEXT("wall_seconds"), SimHarnessFixed(FPlatformTime::Seconds() - BatchWallStart, 3));
	Writer->WriteRawJSONValue(TEXT("sim_seconds"), SimHarnessFixed(TotalSimSeconds, 3));
	Writer->WriteValue(TEXT("ok"), bOk);
	if (!bOk)
	{
		Writer->WriteValue(TEXT("error"), Error);
	}
	Writer->WriteArrayStart(TEXT("runs"));
	for (const FSimHarnessRunSummary& S : Summaries)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("name"), S.Name);
		Writer->WriteRawJSONValue(TEXT("sim_seconds"), SimHarnessFixed(S.SimSeconds, 3));
		Writer->WriteRawJSONValue(TEXT("wall_seconds"), SimHarnessFixed(S.WallSeconds, 3));
		Writer->WriteValue(TEXT("rows"), S.RowCount);
		// Coach mode: 0 / 0 for a run with no play loaded.
		Writer->WriteValue(TEXT("expect_pass"), S.ExpectPass);
		Writer->WriteValue(TEXT("expect_total"), S.ExpectTotal);
		if (!S.Error.IsEmpty()) { Writer->WriteValue(TEXT("error"), S.Error); }
		Writer->WriteObjectEnd();
	}
	Writer->WriteArrayEnd();
	Writer->WriteObjectEnd();
	Writer->Close();

	if (!OutDir.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*OutDir, true);
		SimHarnessSaveFile(FPaths::Combine(OutDir, TEXT("done.json")), Out);
	}

	if (bServing)
	{
		// The spec is marked done only now, so a crash mid-batch leaves it to be picked up again.
		if (!ServePendingSpec.IsEmpty())
		{
			IFileManager::Get().Move(*SimHarnessServeDonePath(ServePendingSpec), *ServePendingSpec, true, true);
			ServePendingSpec.Reset();
		}
		NextServePoll = 0.0;
		PublishStatus(TEXT("serving"), Error);
		GSimHarnessStatus.bActive = true;
		return;
	}

	PublishStatus(bOk ? TEXT("done") : TEXT("error"), Error);
	GSimHarnessStatus.bActive = true;

	// The ticker is not removed here: this can run inside TickHarness, which returns false once
	// the phase is Finished and so drops itself; Deinitialize covers the rest.
	// A clean shutdown, not a hard kill: the log flushes and the process exit code is 0.
	FPlatformMisc::RequestExit(false);
}
