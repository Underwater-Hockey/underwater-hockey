// Underwater Hockey - the coach-mode play runtime. See UwhPlaybookSubsystem.h and docs/coach_mode.md
// "Part 1 runtime".
//
// Three things live in this file:
//   * UUwhPlaybookSubsystem - one loaded play per team, the phase state machine, the play clock,
//     the edge-triggered events, expectation scoring and the per-bot "what does the play want me to
//     do this tick" (GetActiveRule).
//   * The sensor adapter the condition language evaluates against (FUwhPlaybookSensors). It is the
//     ONLY place that knows how a sensor name maps onto the world, so the validator's vocabulary
//     table (UwhPlaySensors()) and this switch are the two halves of one contract.
//   * The Coach.* console commands and UUwhPlaybookLibrary, the reflected wrappers for Python.
//
// Everything is null-guarded: a play is data the coach (or an LLM) wrote, so a missing position, an
// unknown point or a sensor error is reported and treated as "false", never as a crash.

#include "UwhPlaybookSubsystem.h"

#include "PoolSnorkeler.h"
#include "BreathComponent.h"
#include "CoachCameraPawn.h"
#include "PuckActor.h"
#include "SimHarness.h"
#include "SnorkelerAIController.h"
#include "SnorkelerAiFormationTable.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerMovementComponent.h"
#include "SnorkelerPlayerController.h"
#include "SnorkelerPlayerProfile.h"
#include "UwhPlayExpr.h"
#include "UwhPlaybook.h"

#include "CoreGlobals.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/App.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Policies/CondensedJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "Stats/Stats.h"

#include <string>
#include <vector>

namespace
{
	// Everything in here carries a "UwhPlaybook" prefix: UBT unity-builds the module, which merges
	// every file's anonymous namespace into one (see the note in SnorkelerGameMode.cpp).

	using FUwhPlaybookJsonWriter = TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>;
	using FUwhPlaybookJsonWriterFactory = TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>;

	/** The CMAS court when there is no game mode to ask (CLAUDE.md "Conventions"). */
	const FBox UwhPlaybookDefaultCourt(FVector(1250.0, 500.0, -300.0), FVector(3750.0, 2000.0, -10.0));

	// ---- sensor constants ---------------------------------------------------
	/** "at(P)" radius: the AI's own SlotHoldDistance, so "LW is at the swing spot" means the same
	    thing to the play as it does to the bot holding that slot. */
	constexpr double UwhPlaybookAtRadius = 70.0;
	/** Below this a swimmer counts as not moving (stalled) and the puck as not moving (cm/s). */
	constexpr double UwhPlaybookStillSpeed = 30.0;
	/** lane_clear(A, B): samples along the lane and the blade clearance each one needs (cm). */
	constexpr int32 UwhPlaybookLaneSamples = 5;
	constexpr double UwhPlaybookLaneClear = 60.0;
	/** any_teammate_between(A, B): how close to the segment a teammate has to be to count (cm). */
	constexpr double UwhPlaybookBetweenRadius = 120.0;
	/** Stand-in for "no opponent at all" in a distance sensor, so `threat > 200` reads true. */
	constexpr double UwhPlaybookFarAway = 1.0e6;
	/** How far ahead the puck's measured velocity is extrapolated for "puck_rest" (s). */
	constexpr double UwhPlaybookRestLookahead = 0.5;

	int32 UwhPlaybookTeamIndex(EUwhTeam Team) { return (Team == EUwhTeam::White) ? 0 : 1; }

	/** Underwater is the only state that counts as "down"; Surface, None (on the deck) are not. */
	bool UwhPlaybookIsDown(const ASnorkelerCharacter* Who)
	{
		return Who && Who->GetSwimState() == ESwimState::Underwater;
	}

	double UwhPlaybookDist2D(const FVector& A, const FVector& B)
	{
		return FVector::Dist2D(A, B);
	}

	/** Distance from P to the segment A-B, in 2D (the Z of all three is ignored). */
	double UwhPlaybookDistToSegment2D(const FVector& P, const FVector& A, const FVector& B)
	{
		const FVector P2(P.X, P.Y, 0.0);
		const FVector A2(A.X, A.Y, 0.0);
		const FVector B2(B.X, B.Y, 0.0);
		const FVector AB = B2 - A2;
		const double LenSq = AB.SizeSquared();
		if (LenSq <= UE_KINDA_SMALL_NUMBER) { return FVector::Dist(P2, A2); }
		const double T = FMath::Clamp(FVector::DotProduct(P2 - A2, AB) / LenSq, 0.0, 1.0);
		return FVector::Dist(P2, A2 + AB * T);
	}

	// -----------------------------------------------------------------------
	// Per-tick world picture, built once per advance and shared by every sensor read of that frame.
	// -----------------------------------------------------------------------
	struct FUwhPlaybookTickEvents
	{
		bool bGoal = false;
		bool bGoalAgainst = false;
		bool bPassSent = false;
		bool bPassReceived = false;
		bool bSteal = false;
		bool bTurnover = false;
		bool bPuckLoose = false;
		/** Positions that sent / received a pass this advance, for the one-argument forms. */
		TArray<FString> PassSentBy;
		TArray<FString> PassReceivedBy;
	};

	struct FUwhPlaybookTick
	{
		APuckActor* Puck = nullptr;
		bool bHasPuck = false;
		FVector PuckLoc = FVector::ZeroVector;
		FVector PuckVel = FVector::ZeroVector;
		FVector PuckRest = FVector::ZeroVector;
		ASnorkelerCharacter* Holder = nullptr;
		/** -1 when nobody carries it, else the team index of the carrier. */
		int32 HolderTeam = INDEX_NONE;
		FString HolderPosition;

		/** [0] White, [1] Black. */
		TArray<ASnorkelerCharacter*> Roster[2];
		TMap<FString, ASnorkelerCharacter*> Positions[2];
		FUwhPlaybookTickEvents Events[2];
		FUwhPlayResolveContext Resolve[2];
		/** Positions carried by each side's formation override (the formation_override.positions
		    aggregate the Tier 1 scenarios score themselves on). */
		int32 OverridePositions[2] = { 0, 0 };
	};

	/** What the sensors need to know about WHOSE point of view they are answering from. */
	struct FUwhPlaybookScope
	{
		EUwhTeam Team = EUwhTeam::White;
		int32 TeamIndex = 0;
		/** Null in team scope (phase transitions and expectations): "me.*" is then an error. */
		const ASnorkelerCharacter* Bot = nullptr;
		FString PhaseId;
		float TInPhase = 0.f;
		float TInPlay = 0.f;
		bool bManual = false;
		const FUwhPlayFrame* Frame = nullptr;
		const TMap<FString, FUwhPlayPoint>* Points = nullptr;
		/** For the log line when a condition errors ("WHITE next", "WHITE RW"). */
		FString Where;
	};

	// -----------------------------------------------------------------------
	// Run-level state the header has no member for. UwhPlaybookSubsystem.h is a fixed contract for
	// M1, so the puck cache, the `expect` aggregates, the per-bot stall clocks and the puck's
	// measured velocity live in one file-static block keyed on the owning subsystem - the same trick
	// the AI's carry-heading hold uses (CLAUDE.md, "UWH|AI|Tactics"). Keying on the owner means a
	// second world (a PIE session opened beside the first) resets the counters instead of inheriting
	// them; there is only ever one coach-mode world at a time.
	// -----------------------------------------------------------------------
	struct FUwhPlaybookAggregates
	{
		int32 PassCount = 0;
		/** Advances counted since Start, and how many of them our team carried the puck for. */
		int32 Samples = 0;
		int32 CarrySamples = 0;
		/** Advances with the puck in the middle third across the pitch (0.2 < v < 0.8). */
		int32 MiddleSamples = 0;
		/** Puck u / v at the last pass_sent, for puck.u_delta_abs / puck.v_delta_abs. */
		double PassU = 0.0;
		double PassV = 0.0;
		bool bHasPassUV = false;

		void Reset() { *this = FUwhPlaybookAggregates(); }
	};

	struct FUwhPlaybookRuntime
	{
		TWeakObjectPtr<const UUwhPlaybookSubsystem> Owner;
		TWeakObjectPtr<APuckActor> Puck;
		TWeakObjectPtr<ASnorkelerGameMode> GameMode;

		FVector LastPuckLoc = FVector::ZeroVector;
		bool bHasLastPuckLoc = false;
		FVector PuckVelocity = FVector::ZeroVector;

		FUwhPlaybookAggregates Agg[2];
		/** Seconds each swimmer has been under UwhPlaybookStillSpeed, for me.stalled(s). */
		TMap<TWeakObjectPtr<const ASnorkelerCharacter>, float> StallSeconds;
		/** Messages already logged, so a broken condition reports once and not every frame. */
		TSet<FString> LoggedOnce;

		// ---- demo mode's restore state (M2, SetDemoMode) --------------------
		// Deliberately NOT cleared by ResetRun: demo mode spans Start / Restart / Coach.Run, and
		// only SetDemoMode(false) or Deinitialize hands the tuning back.
		/** True when WE turned the fixed time step on (and so have to turn it off again). The
		    headless harness owns it in its own process; there we leave it strictly alone. */
		bool bDemoOwnsTimeStep = false;
		bool bPrevUseFixedTimeStep = false;
		double PrevFixedDeltaTime = 1.0 / 60.0;
		/** Each AI controller's SteeringNoiseDegrees before demo mode zeroed it. */
		TMap<TWeakObjectPtr<ASnorkelerAIController>, float> PrevSteeringNoise;

		/** Everything a fresh Start() should forget. */
		void ResetRun()
		{
			bHasLastPuckLoc = false;
			PuckVelocity = FVector::ZeroVector;
			Agg[0].Reset();
			Agg[1].Reset();
			StallSeconds.Reset();
			LoggedOnce.Reset();
		}

		/** Adopt Sub, resetting if it is a different subsystem (a different world) than last time. */
		void Adopt(const UUwhPlaybookSubsystem* Sub)
		{
			if (Owner.Get() != Sub)
			{
				Owner = Sub;
				Puck = nullptr;
				GameMode = nullptr;
				// A different world means different AI controllers: the remembered noise values
				// point at actors that are gone. The time-step flags are global and are restored by
				// the previous subsystem's Deinitialize, so they are left alone here.
				PrevSteeringNoise.Reset();
				ResetRun();
			}
		}
	};
	FUwhPlaybookRuntime GUwhPlaybookRuntime;

	/** Log Message once per run (keyed on its own text). */
	void UwhPlaybookLogOnce(const FString& Message)
	{
		if (!GUwhPlaybookRuntime.LoggedOnce.Contains(Message))
		{
			GUwhPlaybookRuntime.LoggedOnce.Add(Message);
			UE_LOG(LogSnorkeler, Warning, TEXT("[Play] %s"), *Message);
		}
	}

	// ---- std::string <-> FString --------------------------------------------
	FString UwhPlaybookToFString(const std::string& S) { return FString(UTF8_TO_TCHAR(S.c_str())); }
	std::string UwhPlaybookToStd(const FString& S) { return std::string(TCHAR_TO_UTF8(*S)); }

	UwhExpr::Value UwhPlaybookStrValue(const FString& S) { return UwhExpr::Value::MakeString(UwhPlaybookToStd(S)); }
	UwhExpr::Value UwhPlaybookErrValue(const FString& S) { return UwhExpr::Value::MakeError(UwhPlaybookToStd(S)); }

	/** One raw call argument as text ("RW", "their_goal", "opponent(RF)"); a number comes back as
	    its own spelling so an accidental number in a point slot reports a readable error. */
	FString UwhPlaybookArgText(const std::vector<UwhExpr::Arg>& Args, int32 Index)
	{
		if (Index < 0 || Index >= static_cast<int32>(Args.size())) { return FString(); }
		const UwhExpr::Arg& A = Args[static_cast<size_t>(Index)];
		return A.bIsNumber ? FString::SanitizeFloat(A.Number) : UwhPlaybookToFString(A.Ref);
	}

	bool UwhPlaybookArgNumber(const std::vector<UwhExpr::Arg>& Args, int32 Index, double& Out)
	{
		if (Index < 0 || Index >= static_cast<int32>(Args.size())) { return false; }
		const UwhExpr::Arg& A = Args[static_cast<size_t>(Index)];
		if (A.bIsNumber) { Out = A.Number; return true; }
		// A bare number written through a ref (rare, but the parser allows "0") still reads.
		const FString Text = UwhPlaybookToFString(A.Ref);
		if (Text.IsNumeric()) { Out = FCString::Atod(*Text); return true; }
		return false;
	}

	// -----------------------------------------------------------------------
	// The sensor adapter
	// -----------------------------------------------------------------------
	class FUwhPlaybookSensors : public UwhExpr::ISensors
	{
	public:
		FUwhPlaybookSensors(const FUwhPlaybookTick& InTick, const FUwhPlaybookScope& InScope)
			: Tick(InTick), Scope(InScope) {}

		virtual UwhExpr::Value Get(const std::string& Path, const std::vector<UwhExpr::Arg>& Args) override;
		virtual bool IsA(const UwhExpr::Value& Value, const std::string& Cls) override;

		/** Resolve a raw reference argument ("RW", "their_goal", "wallLane", "opponent(RF)") to a
		    world point on the floor plane. Public so the action resolver can share it. */
		bool ResolvePoint(const FString& Raw, FVector& Out, FString& OutError) const;

	private:
		UwhExpr::Value SubjectSensor(const ASnorkelerCharacter* Subject, const FString& Suffix,
			const std::vector<UwhExpr::Arg>& Args, int32 ArgBase) const;

		const TArray<ASnorkelerCharacter*>& Ours() const { return Tick.Roster[Scope.TeamIndex]; }
		const TArray<ASnorkelerCharacter*>& Theirs() const { return Tick.Roster[1 - Scope.TeamIndex]; }
		const FUwhPlayResolveContext& Resolve() const { return Tick.Resolve[Scope.TeamIndex]; }
		const FUwhPlaybookTickEvents& Events() const { return Tick.Events[Scope.TeamIndex]; }
		const FUwhPlaybookAggregates& Agg() const { return GUwhPlaybookRuntime.Agg[Scope.TeamIndex]; }

		/** Count of swimmers in Who within Radius (2D) of P, skipping Skip. */
		int32 CountWithin(const TArray<ASnorkelerCharacter*>& Who, const FVector& P, double Radius,
			const ASnorkelerCharacter* Skip) const;

		const FUwhPlaybookTick& Tick;
		const FUwhPlaybookScope& Scope;
	};

	UwhExpr::Value FUwhPlaybookSensors::Get(const std::string& Path, const std::vector<UwhExpr::Arg>& Args)
	{
		const FString P = UwhPlaybookToFString(Path);
		const int32 Ti = Scope.TeamIndex;

		// ---- me.* / player(POS).* / opponent(POS).* -------------------------
		// One implementation, three spellings: "player" and "opponent" are the same sensors with a
		// position argument in front, exactly as the vocabulary table says (UwhPlaySensors()).
		if (P.StartsWith(TEXT("me."), ESearchCase::CaseSensitive))
		{
			const FString Suffix = P.RightChop(3);
			if (!Scope.Bot)
			{
				return UwhPlaybookErrValue(FString::Printf(
					TEXT("'me.%s' needs a player: it cannot be read in a phase transition or an expectation"), *Suffix));
			}
			return SubjectSensor(Scope.Bot, Suffix, Args, 0);
		}
		if (P.StartsWith(TEXT("player."), ESearchCase::CaseSensitive) || P.StartsWith(TEXT("opponent."), ESearchCase::CaseSensitive))
		{
			const bool bOurs = P.StartsWith(TEXT("player."), ESearchCase::CaseSensitive);
			const FString Suffix = bOurs ? P.RightChop(7) : P.RightChop(9);
			if (Args.empty())
			{
				return UwhPlaybookErrValue(FString::Printf(TEXT("'%s' needs a position, e.g. %s(RW).%s"),
					*P, bOurs ? TEXT("player") : TEXT("opponent"), *Suffix));
			}
			const FString PosName = UwhPlaybookArgText(Args, 0);
			const TMap<FString, ASnorkelerCharacter*>& Map = Tick.Positions[bOurs ? Ti : (1 - Ti)];
			ASnorkelerCharacter* const* Found = Map.Find(PosName);
			if (!Found || !IsValid(*Found))
			{
				return UwhPlaybookErrValue(FString::Printf(TEXT("nobody plays %s %s"),
					bOurs ? TEXT("our") : TEXT("their"), *PosName));
			}
			return SubjectSensor(*Found, Suffix, Args, 1);
		}

		// ---- the clock and the phase ---------------------------------------
		if (P == TEXT("phase")) { return UwhPlaybookStrValue(Scope.PhaseId); }
		if (P == TEXT("t_in_phase")) { return UwhExpr::Value::MakeNumber(Scope.TInPhase); }
		if (P == TEXT("t_in_play")) { return UwhExpr::Value::MakeNumber(Scope.TInPlay); }
		if (P == TEXT("manual")) { return UwhExpr::Value::MakeBool(Scope.bManual); }

		// ---- the puck -------------------------------------------------------
		if (P == TEXT("puck.loose"))
		{
			return UwhExpr::Value::MakeBool(Tick.bHasPuck && Tick.Holder == nullptr);
		}
		if (P == TEXT("puck.moving"))
		{
			// Sliding or flying, as the vocabulary says: a CARRIED puck moves too, and a receiver whose
			// rule said "when the puck moves, chase it" ran at its own carrier in the corner exit.
			return UwhExpr::Value::MakeBool(Tick.bHasPuck && Tick.Holder == nullptr
				&& Tick.PuckVel.Size2D() > UwhPlaybookStillSpeed);
		}
		if (P == TEXT("puck.carrier"))
		{
			// The string a play compares against. "me" only ever comes back in a bot's own rule
			// list; a teammate answers with the BARE position name, because the evaluator compares
			// `puck.carrier == RW` literally (UwhPlayExpr.cpp), and "teammate:RW" would never match.
			// `is teammate` still works: IsA below treats a bare position name as a teammate.
			if (!Tick.bHasPuck || Tick.Holder == nullptr) { return UwhPlaybookStrValue(TEXT("none")); }
			if (Scope.Bot && Tick.Holder == Scope.Bot) { return UwhPlaybookStrValue(TEXT("me")); }
			if (Tick.HolderTeam == Ti)
			{
				return UwhPlaybookStrValue(Tick.HolderPosition.IsEmpty()
					? FString(TEXT("teammate"))
					: Tick.HolderPosition);
			}
			return UwhPlaybookStrValue(Tick.HolderPosition.IsEmpty()
				? FString(TEXT("opponent"))
				: FString::Printf(TEXT("opponent:%s"), *Tick.HolderPosition));
		}
		if (P == TEXT("puck.at") || P == TEXT("puck.dist_to"))
		{
			if (Args.empty()) { return UwhPlaybookErrValue(FString::Printf(TEXT("'%s' needs a point"), *P)); }
			FVector W = FVector::ZeroVector;
			FString Err;
			if (!ResolvePoint(UwhPlaybookArgText(Args, 0), W, Err)) { return UwhPlaybookErrValue(Err); }
			const double D = UwhPlaybookDist2D(Tick.PuckLoc, W);
			return (P == TEXT("puck.at")) ? UwhExpr::Value::MakeBool(D <= UwhPlaybookAtRadius)
										  : UwhExpr::Value::MakeNumber(D);
		}
		if (P == TEXT("puck.u") || P == TEXT("puck.v"))
		{
			if (!Scope.Frame) { return UwhPlaybookErrValue(TEXT("no pitch frame")); }
			double U = 0.0;
			double V = 0.0;
			Scope.Frame->ToUV(Tick.PuckLoc, U, V);
			return UwhExpr::Value::MakeNumber(P == TEXT("puck.u") ? U : V);
		}
		if (P == TEXT("puck.u_delta_abs") || P == TEXT("puck.v_delta_abs"))
		{
			// "never a lateral pass": how far this pass carries the puck across / up the pitch,
			// measured from where it left the stick. While it is still travelling that is measured to
			// where it WILL stop, so the question can be asked on the `event.pass_sent` tick itself -
			// which is the only tick a condition like "pass_sent and v_delta_abs > u_delta_abs" gets to
			// look, and where both used to read 0 (the reference point is set on that same tick).
			if (!Scope.Frame || !Agg().bHasPassUV) { return UwhExpr::Value::MakeNumber(0.0); }
			double U = 0.0;
			double V = 0.0;
			Scope.Frame->ToUV((Tick.Puck && Tick.Puck->IsLoose()) ? Tick.PuckRest : Tick.PuckLoc, U, V);
			return UwhExpr::Value::MakeNumber(P == TEXT("puck.u_delta_abs")
				? FMath::Abs(U - Agg().PassU)
				: FMath::Abs(V - Agg().PassV));
		}
		if (P == TEXT("puck.middle_fraction"))
		{
			const FUwhPlaybookAggregates& A = Agg();
			return UwhExpr::Value::MakeNumber(A.Samples > 0
				? static_cast<double>(A.MiddleSamples) / static_cast<double>(A.Samples)
				: 0.0);
		}

		// ---- pressure -------------------------------------------------------
		if (P == TEXT("threat"))
		{
			double Best = UwhPlaybookFarAway;
			for (const ASnorkelerCharacter* O : Theirs())
			{
				if (!IsValid(O)) { continue; }
				Best = FMath::Min(Best, UwhPlaybookDist2D(O->GetStickPoint(), Tick.PuckLoc));
			}
			return UwhExpr::Value::MakeNumber(Best);
		}
		if (P == TEXT("opponents_within") || P == TEXT("teammates_within") || P == TEXT("backs_within"))
		{
			if (Args.size() < 2)
			{
				return UwhPlaybookErrValue(FString::Printf(TEXT("'%s' needs a point and a distance"), *P));
			}
			FVector W = FVector::ZeroVector;
			FString Err;
			if (!ResolvePoint(UwhPlaybookArgText(Args, 0), W, Err)) { return UwhPlaybookErrValue(Err); }
			double Radius = 0.0;
			if (!UwhPlaybookArgNumber(Args, 1, Radius))
			{
				return UwhPlaybookErrValue(FString::Printf(TEXT("'%s': '%s' is not a distance in cm"),
					*P, *UwhPlaybookArgText(Args, 1)));
			}
			if (P == TEXT("opponents_within"))
			{
				return UwhExpr::Value::MakeNumber(CountWithin(Theirs(), W, Radius, nullptr));
			}
			if (P == TEXT("teammates_within"))
			{
				return UwhExpr::Value::MakeNumber(CountWithin(Ours(), W, Radius, Scope.Bot));
			}
			// backs_within: only the defensive half of the roster (the backs' cycling rule).
			int32 Count = 0;
			for (const ASnorkelerCharacter* C : Ours())
			{
				if (!IsValid(C) || C == Scope.Bot) { continue; }
				const FString* Pos = Tick.Positions[Ti].FindKey(const_cast<ASnorkelerCharacter*>(C));
				if (!Pos) { continue; }
				if (*Pos != TEXT("LB") && *Pos != TEXT("CB") && *Pos != TEXT("RB") && *Pos != TEXT("FB")) { continue; }
				if (UwhPlaybookDist2D(C->GetActorLocation(), W) <= Radius) { ++Count; }
			}
			return UwhExpr::Value::MakeNumber(Count);
		}
		if (P == TEXT("teammates_down"))
		{
			int32 Count = 0;
			for (const ASnorkelerCharacter* C : Ours())
			{
				if (!IsValid(C) || C == Scope.Bot) { continue; }
				if (UwhPlaybookIsDown(C)) { ++Count; }
			}
			return UwhExpr::Value::MakeNumber(Count);
		}
		if (P == TEXT("lane_clear") || P == TEXT("any_teammate_between"))
		{
			if (Args.size() < 2)
			{
				return UwhPlaybookErrValue(FString::Printf(TEXT("'%s' needs two points"), *P));
			}
			FVector A = FVector::ZeroVector;
			FVector B = FVector::ZeroVector;
			FString Err;
			if (!ResolvePoint(UwhPlaybookArgText(Args, 0), A, Err)) { return UwhPlaybookErrValue(Err); }
			if (!ResolvePoint(UwhPlaybookArgText(Args, 1), B, Err)) { return UwhPlaybookErrValue(Err); }

			if (P == TEXT("any_teammate_between"))
			{
				for (const ASnorkelerCharacter* C : Ours())
				{
					if (!IsValid(C) || C == Scope.Bot) { continue; }
					if (UwhPlaybookDistToSegment2D(C->GetActorLocation(), A, B) <= UwhPlaybookBetweenRadius)
					{
						return UwhExpr::Value::MakeBool(true);
					}
				}
				return UwhExpr::Value::MakeBool(false);
			}

			// lane_clear: sample the lane and look for an opposing blade sitting in it. The AI's own
			// IsLaneSafe predicts where the blade will be; a play only asks about the picture now.
			for (int32 i = 0; i < UwhPlaybookLaneSamples; ++i)
			{
				const double F = static_cast<double>(i) / static_cast<double>(UwhPlaybookLaneSamples - 1);
				const FVector Sample = FMath::Lerp(A, B, F);
				for (const ASnorkelerCharacter* O : Theirs())
				{
					if (!IsValid(O)) { continue; }
					if (UwhPlaybookDist2D(O->GetStickPoint(), Sample) <= UwhPlaybookLaneClear)
					{
						return UwhExpr::Value::MakeBool(false);
					}
				}
			}
			return UwhExpr::Value::MakeBool(true);
		}

		// ---- events (true for exactly one advance) --------------------------
		if (P.StartsWith(TEXT("event."), ESearchCase::CaseSensitive))
		{
			const FString Which = P.RightChop(6);
			const FUwhPlaybookTickEvents& E = Events();
			if (Which == TEXT("goal")) { return UwhExpr::Value::MakeBool(E.bGoal); }
			if (Which == TEXT("goal_against")) { return UwhExpr::Value::MakeBool(E.bGoalAgainst); }
			if (Which == TEXT("steal")) { return UwhExpr::Value::MakeBool(E.bSteal); }
			if (Which == TEXT("turnover")) { return UwhExpr::Value::MakeBool(E.bTurnover); }
			if (Which == TEXT("puck_loose")) { return UwhExpr::Value::MakeBool(E.bPuckLoose); }
			if (Which == TEXT("pass_sent") || Which == TEXT("pass_received"))
			{
				const bool bSent = (Which == TEXT("pass_sent"));
				const TArray<FString>& Who = bSent ? E.PassSentBy : E.PassReceivedBy;
				if (Args.empty())
				{
					return UwhExpr::Value::MakeBool(bSent ? E.bPassSent : E.bPassReceived);
				}
				// event.pass_received(RF): only that position counts.
				return UwhExpr::Value::MakeBool(Who.Contains(UwhPlaybookArgText(Args, 0)));
			}
			return UwhPlaybookErrValue(FString::Printf(TEXT("unknown event '%s'"), *P));
		}

		// ---- run aggregates (expect only) -----------------------------------
		if (P == TEXT("pass_count")) { return UwhExpr::Value::MakeNumber(Agg().PassCount); }
		if (P == TEXT("possession_fraction"))
		{
			const FUwhPlaybookAggregates& A = Agg();
			return UwhExpr::Value::MakeNumber(A.Samples > 0
				? static_cast<double>(A.CarrySamples) / static_cast<double>(A.Samples)
				: 0.0);
		}
		if (P == TEXT("teammates_count")) { return UwhExpr::Value::MakeNumber(Ours().Num()); }
		if (P == TEXT("formation_override.positions"))
		{
			return UwhExpr::Value::MakeNumber(Tick.OverridePositions[Ti]);
		}

		return UwhPlaybookErrValue(FString::Printf(TEXT("unknown sensor '%s'"), *P));
	}

	UwhExpr::Value FUwhPlaybookSensors::SubjectSensor(const ASnorkelerCharacter* Subject, const FString& Suffix,
		const std::vector<UwhExpr::Arg>& Args, int32 ArgBase) const
	{
		if (!IsValid(Subject)) { return UwhPlaybookErrValue(TEXT("that player is not in the water")); }

		if (Suffix == TEXT("carrying"))
		{
			return UwhExpr::Value::MakeBool(Tick.Holder != nullptr && Tick.Holder == Subject);
		}
		if (Suffix == TEXT("down")) { return UwhExpr::Value::MakeBool(UwhPlaybookIsDown(Subject)); }
		// "surfaced" is the complement of "down" on purpose: a swimmer on the deck (swim state None)
		// is not underwater, and a play that says "LB stays up" means exactly that.
		if (Suffix == TEXT("surfaced")) { return UwhExpr::Value::MakeBool(!UwhPlaybookIsDown(Subject)); }
		if (Suffix == TEXT("breath"))
		{
			const UBreathComponent* B = Subject->GetBreath();
			return UwhExpr::Value::MakeNumber(B ? B->GetBreathFraction() : 1.0);
		}
		if (Suffix == TEXT("speed")) { return UwhExpr::Value::MakeNumber(Subject->GetVelocity().Size()); }
		if (Suffix == TEXT("u") || Suffix == TEXT("v"))
		{
			if (!Scope.Frame) { return UwhPlaybookErrValue(TEXT("no pitch frame")); }
			double U = 0.0;
			double V = 0.0;
			Scope.Frame->ToUV(Subject->GetActorLocation(), U, V);
			return UwhExpr::Value::MakeNumber(Suffix == TEXT("u") ? U : V);
		}
		if (Suffix == TEXT("at") || Suffix == TEXT("dist_to"))
		{
			if (static_cast<int32>(Args.size()) <= ArgBase)
			{
				return UwhPlaybookErrValue(FString::Printf(TEXT("'%s' needs a point"), *Suffix));
			}
			FVector W = FVector::ZeroVector;
			FString Err;
			if (!ResolvePoint(UwhPlaybookArgText(Args, ArgBase), W, Err)) { return UwhPlaybookErrValue(Err); }
			const double D = UwhPlaybookDist2D(Subject->GetActorLocation(), W);
			return (Suffix == TEXT("at")) ? UwhExpr::Value::MakeBool(D <= UwhPlaybookAtRadius)
										  : UwhExpr::Value::MakeNumber(D);
		}
		if (Suffix == TEXT("stalled"))
		{
			double Seconds = 0.0;
			if (!UwhPlaybookArgNumber(Args, ArgBase, Seconds))
			{
				return UwhPlaybookErrValue(TEXT("'stalled' needs a number of seconds, e.g. stalled(2.0)"));
			}
			const float* Held = GUwhPlaybookRuntime.StallSeconds.Find(TWeakObjectPtr<const ASnorkelerCharacter>(Subject));
			return UwhExpr::Value::MakeBool(Held != nullptr && static_cast<double>(*Held) >= Seconds);
		}
		return UwhPlaybookErrValue(FString::Printf(TEXT("unknown sensor '%s'"), *Suffix));
	}

	bool FUwhPlaybookSensors::IsA(const UwhExpr::Value& Value, const std::string& Cls)
	{
		if (Value.K != UwhExpr::Value::Kind::String) { return false; }
		const FString V = UwhPlaybookToFString(Value.S);
		const FString C = UwhPlaybookToFString(Cls);

		if (C == TEXT("me")) { return V == TEXT("me"); }
		if (C == TEXT("none")) { return V == TEXT("none"); }
		if (C == TEXT("opponent")) { return V.StartsWith(TEXT("opponent"), ESearchCase::CaseSensitive); }
		if (C == TEXT("teammate"))
		{
			// Anything that is not me, not theirs and not nobody: puck.carrier hands back the bare
			// position name for one of ours.
			return !V.IsEmpty() && V != TEXT("me") && V != TEXT("none")
				&& !V.StartsWith(TEXT("opponent"), ESearchCase::CaseSensitive);
		}
		return false;
	}

	int32 FUwhPlaybookSensors::CountWithin(const TArray<ASnorkelerCharacter*>& Who, const FVector& P,
		double Radius, const ASnorkelerCharacter* Skip) const
	{
		int32 Count = 0;
		for (const ASnorkelerCharacter* C : Who)
		{
			if (!IsValid(C) || C == Skip) { continue; }
			if (UwhPlaybookDist2D(C->GetActorLocation(), P) <= Radius) { ++Count; }
		}
		return Count;
	}

	bool FUwhPlaybookSensors::ResolvePoint(const FString& Raw, FVector& Out, FString& OutError) const
	{
		static const TMap<FString, FUwhPlayPoint> EmptyPoints;

		const FString Name = Raw.TrimStartAndEnd();
		if (Name.IsEmpty()) { OutError = TEXT("empty point reference"); return false; }
		if (!Scope.Frame) { OutError = TEXT("no pitch frame"); return false; }

		const TMap<FString, FUwhPlayPoint>& Points = Scope.Points ? *Scope.Points : EmptyPoints;

		// "me" is the asking bot's own spot (lane_clear(me, their_goal)); the validator lets it
		// through as a point argument, so it has to resolve here. Team scope has no bot.
		if (Name == TEXT("me"))
		{
			if (!Scope.Bot || !IsValid(Scope.Bot)) { OutError = TEXT("\"me\" has no bot in this scope"); return false; }
			Out = Scope.Bot->GetActorLocation();
			Out.Z = Scope.Frame->FloorZ;
			return true;
		}

		// Landmark first, then a key of the play's own "points" table, then a position - the order
		// the vocabulary documents, so a play can never shadow "puck" with a named point by accident.
		FUwhPlayPoint Point;
		if (UwhIsPlayLandmark(Name))
		{
			Point.Kind = EUwhPlayPointKind::Landmark;
			Point.Name = Name;
			return UwhResolvePlayPoint(Point, *Scope.Frame, Resolve(), Points, Out, &OutError);
		}
		if (Points.Contains(Name))
		{
			Point.Kind = EUwhPlayPointKind::Named;
			Point.Name = Name;
			return UwhResolvePlayPoint(Point, *Scope.Frame, Resolve(), Points, Out, &OutError);
		}

		// A bare position is a place: "hold 2 m behind RW" and "dist_to(CB)" both want where that
		// swimmer is standing right now. Ours first, then the explicit "opponent(RF)" form.
		if (ASnorkelerCharacter* const* Mine = Tick.Positions[Scope.TeamIndex].Find(Name))
		{
			if (IsValid(*Mine))
			{
				Out = (*Mine)->GetActorLocation();
				Out.Z = Scope.Frame->FloorZ;
				return true;
			}
		}

		std::string SubPath;
		std::vector<UwhExpr::Arg> SubArgs;
		if (UwhExpr::ParseRef(UwhPlaybookToStd(Name), SubPath, SubArgs) && !SubArgs.empty())
		{
			const FString Head = UwhPlaybookToFString(SubPath);
			const FString Pos = UwhPlaybookToFString(SubArgs[0].Ref);
			const bool bOurs = (Head == TEXT("player"));
			const bool bTheirs = (Head == TEXT("opponent"));
			if (bOurs || bTheirs)
			{
				const int32 Side = bOurs ? Scope.TeamIndex : (1 - Scope.TeamIndex);
				if (ASnorkelerCharacter* const* Found = Tick.Positions[Side].Find(Pos))
				{
					if (IsValid(*Found))
					{
						Out = (*Found)->GetActorLocation();
						Out.Z = Scope.Frame->FloorZ;
						return true;
					}
				}
				OutError = FString::Printf(TEXT("nobody plays %s %s"), bOurs ? TEXT("our") : TEXT("their"), *Pos);
				return false;
			}
		}

		OutError = FString::Printf(TEXT("'%s' is not a landmark, a named point or a position"), *Name);
		return false;
	}

	// -----------------------------------------------------------------------
	// Small helpers shared by the subsystem's own methods
	// -----------------------------------------------------------------------
	/** "White" / "Black" from any spelling starting with W or B; White when it is neither. */
	EUwhTeam UwhPlaybookTeamFromString(const FString& In, bool& bOutRecognised)
	{
		const FString S = In.TrimStartAndEnd();
		bOutRecognised = true;
		if (S.StartsWith(TEXT("W"), ESearchCase::IgnoreCase)) { return EUwhTeam::White; }
		if (S.StartsWith(TEXT("B"), ESearchCase::IgnoreCase)) { return EUwhTeam::Black; }
		bOutRecognised = false;
		return EUwhTeam::White;
	}

	const TCHAR* UwhPlaybookOpponentModeName(EUwhOpponentMode Mode)
	{
		switch (Mode)
		{
		case EUwhOpponentMode::Static:   return TEXT("static");
		case EUwhOpponentMode::Passive:  return TEXT("passive");
		case EUwhOpponentMode::Scripted: return TEXT("scripted");
		case EUwhOpponentMode::Default:
		default:                         return TEXT("default");
		}
	}

	const TCHAR* UwhPlaybookBreathModeName(EUwhBreathMode Mode)
	{
		switch (Mode)
		{
		case EUwhBreathMode::Generous: return TEXT("generous");
		case EUwhBreathMode::Off:      return TEXT("off");
		case EUwhBreathMode::Real:
		default:                       return TEXT("real");
		}
	}

	/** Does this play stage a starting picture, i.e. is Coach.Run a Restart rather than a Start? */
	bool UwhPlaybookHasSetup(const FUwhPlay& Play)
	{
		const FUwhPlaySetup& S = Play.Setup;
		return S.bKickoff || S.bHasPuck || S.bHasDefault || !S.Carrier.IsEmpty()
			|| S.Players.Num() > 0 || S.Roster.Num() > 0
			|| S.OpponentPlayers.Num() > 0 || !S.OpponentCarrier.IsEmpty() || S.OpponentCount >= 0;
	}

	/** The play's first position, which is the one a human on that side occupies (the human is index
	    0 of the position roster - ASnorkelerAIController::ComputePositionFor). */
	FString UwhPlaybookFirstPositionName(const FUwhPlay* Play, EUwhFormation Formation)
	{
		// An override's own dealing order wins, exactly as ASnorkelerAIController::ComputePositionFor
		// takes it (it appends Override->Order whenever there is one, custom base or not).
		if (Play && Play->bHasFormationOverride && Play->FormationOverride.Order.Num() > 0)
		{
			return UwhPositionName(Play->FormationOverride.Order[0]);
		}
		const FSnorkelerAiFormationDef& Def = SnorkelerAiGetFormation(Formation);
		return UwhPositionName(Def.Positions[0].Position);
	}

	// -----------------------------------------------------------------------
	// Ghost preview labels (M2). The coach reads the point the way it was WRITTEN - "wallLane",
	// "their_goal", "puck ahead 250" - not the centimetres it resolved to this frame, because the
	// label is there to tie the line on screen back to the line in the play.
	// -----------------------------------------------------------------------
	FString UwhPlaybookPointText(const FUwhPlayPoint& Point)
	{
		switch (Point.Kind)
		{
		case EUwhPlayPointKind::Landmark:
		case EUwhPlayPointKind::Named:
			return Point.Name;
		case EUwhPlayPointKind::Relative:
		{
			FString Out = Point.Name.IsEmpty() ? FString(TEXT("puck")) : Point.Name;
			if (!FMath::IsNearlyZero(Point.Ahead))
			{
				Out += FString::Printf(TEXT(" %s %.0f"), (Point.Ahead >= 0.0) ? TEXT("ahead") : TEXT("behind"),
					FMath::Abs(Point.Ahead));
			}
			if (!FMath::IsNearlyZero(Point.Side))
			{
				Out += FString::Printf(TEXT(" side %.0f"), Point.Side);
			}
			return Out;
		}
		default:
			return FString::Printf(TEXT("u%.2f v%.2f"), Point.U, Point.V);
		}
	}

	/** "<POS>: <verb> [<point text>] [(<modifier>)]", e.g. "RW: carry_to wallLane (wall)". */
	FString UwhPlaybookGhostLabel(const FString& PosName, const FUwhPlayAction& Action)
	{
		FString Label = FString::Printf(TEXT("%s: %s"), *PosName, UwhPlayVerbName(Action.Verb));

		// What the verb points AT: a receiver / an opponent reads better than the geometry behind it.
		FString Where;
		if (Action.Verb == EUwhPlayVerb::PassTo && !Action.Receiver.IsEmpty())
		{
			Where = Action.Receiver;
		}
		else if (Action.Verb == EUwhPlayVerb::Screen && !Action.ScreenOpponent.IsEmpty())
		{
			Where = Action.ScreenOpponent;
		}
		else if (Action.bHasTarget)
		{
			Where = UwhPlaybookPointText(Action.Target);
		}
		else if (Action.Verb == EUwhPlayVerb::Dump && Action.bDumpAwayFromThreat)
		{
			Where = TEXT("away_from_threat");
		}
		if (!Where.IsEmpty()) { Label += TEXT(" ") + Where; }

		// The one modifier that changes what the coach should SEE, per verb. Defaults are silent.
		const TCHAR* Modifier = nullptr;
		switch (Action.Verb)
		{
		case EUwhPlayVerb::CarryTo:
			if (Action.Style == EUwhCarryStyle::Wall)        { Modifier = TEXT("wall"); }
			else if (Action.Style == EUwhCarryStyle::Shield) { Modifier = TEXT("shield"); }
			break;
		case EUwhPlayVerb::PassTo:
			if (Action.Kind == EUwhPassKind::Bump)       { Modifier = TEXT("bump"); }
			else if (Action.Kind == EUwhPassKind::Flick) { Modifier = TEXT("flick"); }
			break;
		case EUwhPlayVerb::Press:
		case EUwhPlayVerb::Steal:
			if (Action.Contain == EUwhContainSide::Open)      { Modifier = TEXT("contain open"); }
			else if (Action.Contain == EUwhContainSide::Wall) { Modifier = TEXT("contain wall"); }
			break;
		case EUwhPlayVerb::GoTo:
			if (Action.Speed == EUwhPlaySpeed::Sprint)        { Modifier = TEXT("sprint"); }
			else if (Action.Depth == EUwhPlayDepth::Bottom)   { Modifier = TEXT("bottom"); }
			else if (Action.Depth == EUwhPlayDepth::Surface)  { Modifier = TEXT("surface"); }
			break;
		default:
			break;
		}
		if (Modifier) { Label += FString::Printf(TEXT(" (%s)"), Modifier); }
		return Label;
	}

	// -----------------------------------------------------------------------
	// The working parts of an advance are file-scope helpers rather than methods:
	// UwhPlaybookSubsystem.h is the M1 contract and declares only AdvanceIfNeeded / Advance /
	// BindWorldDelegates / RefreshTeamPositions, and the per-tick context they pass around
	// (FUwhPlaybookTick) is a type this file owns and the header cannot name. Each helper takes the
	// pieces of FTeamState it works on by reference; Advance is the only thing that knows where
	// those pieces live. Definitions are further down, after the subsystem's own methods.
	// -----------------------------------------------------------------------
	void UwhPlaybookBuildTick(UWorld* World, ASnorkelerGameMode* GM, float DeltaSeconds,
		const FUwhPlay* WhitePlay, const FUwhPlay* BlackPlay, FUwhPlaybookTick& Out);

	void UwhPlaybookConsumeEvents(UWorld* World, FUwhPlaybookTick& Tick,
		const TArray<TPair<TWeakObjectPtr<ASnorkelerCharacter>, EUwhPuckRelease>>& Released,
		const TArray<TWeakObjectPtr<ASnorkelerCharacter>>& PickedUp,
		const TArray<TPair<TWeakObjectPtr<ASnorkelerCharacter>, TWeakObjectPtr<ASnorkelerCharacter>>>& Transferred,
		const TArray<EUwhTeam>& Goals, float PassWindowSeconds,
		TWeakObjectPtr<ASnorkelerCharacter>& InOutLastReleaser, float& InOutLastReleaseTime,
		bool& bInOutLastWasFlick);

	void UwhPlaybookUpdateAggregates(int32 Side, const FUwhPlayFrame& Frame, const FUwhPlaybookTick& Tick);

	bool UwhPlaybookEval(const UwhExpr::Expr& Condition, UwhExpr::ISensors& Sensors, const FUwhPlaybookScope& Scope);

	void UwhPlaybookEnterPhase(const FUwhPlay& Play, EUwhTeam Team, const FString& To, const FString& From,
		float PlayTime, bool bVerbose, int32& InOutPhaseIndex, float& OutPhaseTime,
		bool& bInOutPaused, bool& bOutPauseRequested);

	void UwhPlaybookLogExpect(EUwhTeam Team, const FUwhExpectResult& Result, const TCHAR* Verdict, bool bVerbose);

	void UwhPlaybookScoreExpectations(const FUwhPlay& Play, TArray<FUwhExpectResult>& Results, TArray<bool>& Armed,
		float PlayTime, EUwhTeam Team, bool bVerbose, const FUwhPlaybookTick& Tick, const FUwhPlaybookScope& Scope);

	void UwhPlaybookFinishPlay(const FUwhPlay& Play, TArray<FUwhExpectResult>& Results, float PlayTime,
		EUwhTeam Team, const FString& PhaseId, bool bVerbose,
		TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FUwhResolvedAction>& Actions,
		TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FString>& LastRuleId);

	bool UwhPlaybookResolveAction(const FUwhPlayRule& Rule, const FUwhPlaybookScope& Scope,
		const FUwhPlaybookTick& Tick, const ASnorkelerCharacter* Bot, const FString& PhaseId,
		FUwhResolvedAction& Out);

	/** OutRule (optional) receives the rule that matched, so the ghost preview can read the point
	    the way the play WROTE it and not just the world location it resolved to. */
	bool UwhPlaybookPickRule(const TArray<FUwhPlayRule>& Rules, UwhExpr::ISensors& Sensors,
		const FUwhPlaybookScope& Scope, const FUwhPlaybookTick& Tick, const ASnorkelerCharacter* Bot,
		const FString& PhaseId, FUwhResolvedAction& Out, const FUwhPlayRule** OutRule = nullptr);

	void UwhPlaybookRebuildActions(const FUwhPlayPhase& Phase, EUwhTeam Team, const FUwhPlaybookTick& Tick,
		const FUwhPlaybookScope& TeamScope, bool bVerbose, float PlayTime, float PassWindowSeconds,
		TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FUwhResolvedAction>& OutActions,
		TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FString>& InOutLastRuleId,
		TWeakObjectPtr<ASnorkelerCharacter>& InOutPendingReceiver, float& InOutPendingReceiverUntil,
		TWeakObjectPtr<ASnorkelerCharacter>& InOutPendingPasser);

	FBox UwhPlaybookCourtBox(const UWorld* World);
	void UwhPlaybookApplyBreathMode(UWorld* World, EUwhBreathMode Mode);
	/** The per-bot half of the demo profile: SteeringNoiseDegrees 0 on every AI controller (the old
	    value remembered once, so a re-apply after a respawn does not overwrite it with the zero it
	    just wrote) and the play's seed pushed into FMath's generators. Called by SetDemoMode and
	    again from Start(), because staging a play respawns every bot. */
	void UwhPlaybookApplyDemoTuning(UWorld* World, int32 Seed, bool bHasSeed);
	void UwhPlaybookApplyFormations(UWorld* World, const FUwhPlay* WhitePlay, const FUwhPlay* BlackPlay,
		bool& bOutRedealWhite, bool& bOutRedealBlack);
}

// ===========================================================================
// Lifecycle
// ===========================================================================
bool UUwhPlaybookSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	if (!Super::ShouldCreateSubsystem(Outer)) { return false; }

	// Gameplay only: an editor / preview world has no match, no bots and no puck, and a play loaded
	// there would tick against nothing. (DoesSupportWorldType is not overridden - the header is the
	// M1 contract - so the world-type test lives here.)
	const UWorld* World = Cast<UWorld>(Outer);
	return World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE);
}

void UUwhPlaybookSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);
	GUwhPlaybookRuntime.Adopt(this);
	UE_LOG(LogSnorkeler, Verbose, TEXT("[Play] Playbook runtime ready (no play loaded)."));
}

void UUwhPlaybookSubsystem::Deinitialize()
{
	// Hand the engine back first: a fixed time step, a zeroed steering noise or a 0.25x dilation
	// that outlived the world would be inherited by the next PIE session as a mystery.
	SetDemoMode(false);
	if (!FMath::IsNearlyEqual(PlaySpeed, 1.f)) { SetPlaySpeed(1.f); }

	// Let go of the puck / game-mode delegates before the world tears down: a stale AddUObject would
	// otherwise fire into a half-destroyed subsystem on the next PIE session.
	if (APuckActor* Puck = GUwhPlaybookRuntime.Puck.Get())
	{
		Puck->OnPuckReleased.RemoveAll(this);
		Puck->OnPuckPickedUp.RemoveAll(this);
		Puck->OnPuckTransferred.RemoveAll(this);
	}
	if (ASnorkelerGameMode* GM = GUwhPlaybookRuntime.GameMode.Get())
	{
		GM->OnGoal.RemoveAll(this);
	}
	bDelegatesBound = false;

	if (GUwhPlaybookRuntime.Owner.Get() == this)
	{
		GUwhPlaybookRuntime.Owner = nullptr;
		GUwhPlaybookRuntime.Puck = nullptr;
		GUwhPlaybookRuntime.GameMode = nullptr;
		GUwhPlaybookRuntime.ResetRun();
	}

	White = FTeamState();
	Black = FTeamState();
	Pending.Reset();
	bStarted = false;
	bPaused = false;

	Super::Deinitialize();
}

void UUwhPlaybookSubsystem::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

	// Retried until it takes, and again if the puck or the game mode has been replaced under us (a
	// level reload): a stale cache would otherwise leave the play deaf to every event.
	if (!bDelegatesBound || !GUwhPlaybookRuntime.Puck.IsValid() || !GUwhPlaybookRuntime.GameMode.IsValid())
	{
		BindWorldDelegates();
	}
	// The fallback advance: in a frame where every position is `default` no bot calls GetActiveRule,
	// and the clock, the transitions and the expectations still have to run.
	AdvanceIfNeeded();
}

TStatId UUwhPlaybookSubsystem::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UUwhPlaybookSubsystem, STATGROUP_Tickables);
}

bool UUwhPlaybookSubsystem::IsTickable() const
{
	// Free when nothing is loaded: no play, no tick at all.
	return White.bLoaded || Black.bLoaded || bStarted;
}

UUwhPlaybookSubsystem* UUwhPlaybookSubsystem::Get(const UWorld* World)
{
	return World ? World->GetSubsystem<UUwhPlaybookSubsystem>() : nullptr;
}

// ===========================================================================
// Loading
// ===========================================================================
bool UUwhPlaybookSubsystem::LoadPlay(EUwhTeam Team, const FString& Json, FString& OutError)
{
	OutError.Reset();

	FUwhPlay Play;
	TArray<FString> Errors;
	if (!FUwhPlayLoader::Load(Json, Play, Errors))
	{
		OutError = Errors.Num() > 0 ? FString::Join(Errors, TEXT("; ")) : FString(TEXT("the play could not be parsed"));
		UE_LOG(LogSnorkeler, Warning, TEXT("[Play] %s: load failed - %s"), UwhTeamName(Team), *OutError);
		return false;
	}

	TArray<FString> ValidateErrors;
	TArray<FString> Warnings;
	if (!FUwhPlayLoader::Validate(Play, ValidateErrors, &Warnings))
	{
		OutError = ValidateErrors.Num() > 0 ? FString::Join(ValidateErrors, TEXT("; ")) : FString(TEXT("the play is not valid"));
		UE_LOG(LogSnorkeler, Warning, TEXT("[Play] %s: '%s' is not valid - %s"), UwhTeamName(Team), *Play.Name, *OutError);
		return false;
	}
	for (const FString& W : Warnings)
	{
		UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s: warning - %s"), UwhTeamName(Team), *W);
	}

	// "team": "White" on a play loaded for Black is worth saying out loud (the left / right of a
	// play is written for one side), but it is not fatal: the frame mirrors either way.
	if (!Play.TeamSpec.IsEmpty()
		&& !Play.TeamSpec.Equals(TEXT("any"), ESearchCase::IgnoreCase)
		&& !Play.TeamSpec.StartsWith(UwhTeamName(Team), ESearchCase::IgnoreCase)
		&& !FString(UwhTeamName(Team)).StartsWith(Play.TeamSpec, ESearchCase::IgnoreCase))
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[Play] '%s' is written for %s but is being loaded for %s."),
			*Play.Name, *Play.TeamSpec, UwhTeamName(Team));
	}

	FTeamState& S = TeamState(Team);
	S.Play = MoveTemp(Play);
	S.bLoaded = true;
	S.Frame = FUwhPlayFrame::For(Team, UwhPlaybookCourtBox(GetWorld()));
	S.PhaseIndex = INDEX_NONE;
	S.PlayTime = 0.f;
	S.PhaseTime = 0.f;
	S.bEnded = false;
	S.bPauseRequested = false;
	S.Expect.Reset();
	S.ExpectArmed.Reset();
	S.Actions.Reset();
	S.LastRuleId.Reset();

	UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s loaded '%s' (%d phase%s, %d expectation%s)."),
		UwhTeamName(Team), *S.Play.Name,
		S.Play.Phases.Num(), (S.Play.Phases.Num() == 1) ? TEXT("") : TEXT("s"),
		S.Play.Expect.Num(), (S.Play.Expect.Num() == 1) ? TEXT("") : TEXT("s"));

	BindWorldDelegates();
	// A loaded play owns the world's dilation from here on (USnorkelerPlayerProfile::ApplyGameSpeed holds off
	// while one is loaded), so hand it over now: the world runs at the play speed the coach row shows, on
	// every load path, not only the menu's.
	SetPlaySpeed(PlaySpeed);
	return true;
}

bool UUwhPlaybookSubsystem::LoadPlayFromFile(EUwhTeam Team, const FString& Path, FString& OutError)
{
	OutError.Reset();

	FString Full = Path.TrimStartAndEnd();
	if (Full.IsEmpty())
	{
		OutError = TEXT("no file given");
		return false;
	}
	if (FPaths::GetExtension(Full).IsEmpty())
	{
		Full += TEXT(".json");
	}
	if (FPaths::IsRelative(Full))
	{
		// Plays live in Content/Playbook, so "wall-swing" is enough to name one.
		Full = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Playbook"), Full);
	}

	FString Json;
	if (!FFileHelper::LoadFileToString(Json, *Full))
	{
		OutError = FString::Printf(TEXT("could not read '%s'"), *Full);
		UE_LOG(LogSnorkeler, Warning, TEXT("[Play] %s"), *OutError);
		return false;
	}
	return LoadPlay(Team, Json, OutError);
}

void UUwhPlaybookSubsystem::UnloadPlay(EUwhTeam Team)
{
	FTeamState& S = TeamState(Team);
	if (!S.bLoaded) { return; }

	const FString Name = S.Play.Name;
	S = FTeamState();
	UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s unloaded '%s'."), UwhTeamName(Team), *Name);

	if (!White.bLoaded && !Black.bLoaded)
	{
		bStarted = false;
		bPaused = false;
		bStepRequested = false;
		// Hand the breath rules back to the match: a demo's "generous" must not outlive the play.
		if (BreathMode != EUwhBreathMode::Real)
		{
			BreathMode = EUwhBreathMode::Real;
			UwhPlaybookApplyBreathMode(GetWorld(), BreathMode);
		}
		// Same for the presentation tuning (M2): with nothing loaded there is nothing to demonstrate,
		// and a match left in slow motion with no steering noise is not the game.
		SetDemoMode(false);
		if (!FMath::IsNearlyEqual(PlaySpeed, 1.f)) { SetPlaySpeed(1.f); }
	}
}

void UUwhPlaybookSubsystem::UnloadAll()
{
	UnloadPlay(EUwhTeam::White);
	UnloadPlay(EUwhTeam::Black);
}

bool UUwhPlaybookSubsystem::HasPlay(EUwhTeam Team) const
{
	return TeamState(Team).bLoaded;
}

const FUwhPlay* UUwhPlaybookSubsystem::GetPlay(EUwhTeam Team) const
{
	const FTeamState& S = TeamState(Team);
	return S.bLoaded ? &S.Play : nullptr;
}

// ===========================================================================
// Running
// ===========================================================================
void UUwhPlaybookSubsystem::Start()
{
	GUwhPlaybookRuntime.Adopt(this);
	GUwhPlaybookRuntime.ResetRun();

	bStarted = false;   // set at the end, once every side is staged
	bPaused = false;
	bStepRequested = false;
	Pending.Reset();
	LastReleaser = nullptr;
	LastReleaseTime = -1000.f;
	bLastReleaseWasFlick = false;
	LastAdvanceFrame = 0;

	// Team modes: our own side always plays its script; the other side takes the mode the loaded
	// play asked for, unless it has a play of its own ("scripted" means exactly that).
	White.Mode = EUwhOpponentMode::Default;
	Black.Mode = EUwhOpponentMode::Default;
	bool bAnyLoaded = false;

	for (int32 Side = 0; Side < 2; ++Side)
	{
		const EUwhTeam Team = (Side == 0) ? EUwhTeam::White : EUwhTeam::Black;
		FTeamState& S = TeamState(Team);
		if (!S.bLoaded) { continue; }
		bAnyLoaded = true;

		S.Frame = FUwhPlayFrame::For(Team, UwhPlaybookCourtBox(GetWorld()));
		S.PhaseIndex = (S.Play.Phases.Num() > 0) ? 0 : INDEX_NONE;
		S.PlayTime = 0.f;
		S.PhaseTime = 0.f;
		// A formation-only play (Tier 1) has no phases and no rules, but it still runs: its clock
		// and its expectations (possession, formation_override.positions) are the whole point of it.
		S.bEnded = false;
		S.bPauseRequested = false;
		S.Actions.Reset();
		S.LastRuleId.Reset();

		S.Expect.Reset();
		S.ExpectArmed.Reset();
		S.Expect.Reserve(S.Play.Expect.Num());
		S.ExpectArmed.Reserve(S.Play.Expect.Num());
		for (const FUwhPlayExpect& E : S.Play.Expect)
		{
			FUwhExpectResult R;
			R.Id = E.Id;
			R.Text = E.Text;
			R.State = -1;
			R.At = -1.f;
			S.Expect.Add(MoveTemp(R));
			// An "after" gate starts unarmed; without one the check is live from the first advance.
			S.ExpectArmed.Add(!E.After.IsValid());
		}

		const EUwhTeam Opponent = UwhOtherTeam(Team);
		if (!TeamState(Opponent).bLoaded)
		{
			const EUwhOpponentMode Asked = S.Play.Setup.Opponents;
			TeamState(Opponent).Mode = (Asked == EUwhOpponentMode::Scripted) ? EUwhOpponentMode::Default : Asked;
		}
	}

	if (!bAnyLoaded)
	{
		UE_LOG(LogSnorkeler, Warning, TEXT("[Play] Start: no play is loaded."));
		return;
	}

	// Breath rule: White's wins when both sides carry one, because the White setup wins every other
	// contested field too (docs/coach_mode.md "Risks").
	if (White.bLoaded)      { BreathMode = White.Play.Setup.Breath; }
	else if (Black.bLoaded) { BreathMode = Black.Play.Setup.Breath; }
	UwhPlaybookApplyBreathMode(GetWorld(), BreathMode);

	bool bRedealWhite = false;
	bool bRedealBlack = false;
	UwhPlaybookApplyFormations(GetWorld(), GetPlay(EUwhTeam::White), GetPlay(EUwhTeam::Black), bRedealWhite, bRedealBlack);
	if (bRedealWhite) { RefreshTeamPositions(EUwhTeam::White); }
	if (bRedealBlack) { RefreshTeamPositions(EUwhTeam::Black); }

	// Demo mode is re-applied here, not only when it is switched on: Restart() stages the play with
	// USimScenarioLibrary, which respawns every bot, so the controllers demo mode de-noised a moment
	// ago are gone and the fresh ones have the match's 6 degrees. Re-seeding here is also what makes
	// "Coach.Restart is the replay" true - the run starts from the same RNG state every time.
	if (bDemoMode)
	{
		const FUwhPlay* SeedPlay = GetPlay(EUwhTeam::White);
		if (!SeedPlay) { SeedPlay = GetPlay(EUwhTeam::Black); }
		UwhPlaybookApplyDemoTuning(GetWorld(), SeedPlay ? SeedPlay->Setup.Seed : 0, SeedPlay != nullptr);
	}

	bStarted = true;
	BindWorldDelegates();

	for (int32 Side = 0; Side < 2; ++Side)
	{
		const EUwhTeam Team = (Side == 0) ? EUwhTeam::White : EUwhTeam::Black;
		const FTeamState& S = TeamState(Team);
		if (!S.bLoaded) { continue; }
		UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s start '%s' phase %s - %s (breath %s, they play %s)"),
			UwhTeamName(Team), *S.Play.Name, *GetPhaseId(Team), *GetCaption(Team),
			UwhPlaybookBreathModeName(BreathMode),
			UwhPlaybookOpponentModeName(TeamState(UwhOtherTeam(Team)).Mode));
	}
}

void UUwhPlaybookSubsystem::Pause()
{
	if (bPaused) { return; }
	bPaused = true;
	UE_LOG(LogSnorkeler, Log, TEXT("[Play] paused at t %.1f."), GetPlayTime(EUwhTeam::White));
}

void UUwhPlaybookSubsystem::Resume()
{
	if (!bPaused) { return; }
	bPaused = false;
	White.bPauseRequested = false;
	Black.bPauseRequested = false;
	UE_LOG(LogSnorkeler, Log, TEXT("[Play] resumed."));
}

void UUwhPlaybookSubsystem::Step()
{
	bStepRequested = true;
	if (!bStarted) { return; }

	// A step has to work while the play is paused (that is what stepping is for), so run exactly one
	// advance here with no clock movement and claim this frame so AdvanceIfNeeded does not run a
	// second one. The pause itself stays on.
	if (bPaused)
	{
		LastAdvanceFrame = GFrameCounter;
		Advance(0.f);
	}
}

bool UUwhPlaybookSubsystem::Restart(FString& OutError)
{
	OutError.Reset();

	UWorld* World = GetWorld();
	if (!World)
	{
		OutError = TEXT("no world");
		return false;
	}

	// Whichever side has a play is "us"; with two, White stages the picture.
	EUwhTeam OurTeam = EUwhTeam::White;
	if (!White.bLoaded && Black.bLoaded) { OurTeam = EUwhTeam::Black; }
	const FUwhPlay* Ours = GetPlay(OurTeam);
	if (!Ours)
	{
		OutError = TEXT("no play is loaded");
		return false;
	}
	const FUwhPlay* Theirs = GetPlay(UwhOtherTeam(OurTeam));

	TSharedPtr<FJsonObject> Spec = FUwhPlayLoader::BuildRunSpec(*Ours, OurTeam, UwhPlaybookCourtBox(World), Theirs, TEXT("coach"));
	if (Spec.IsValid())
	{
		if (const ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr)
		{
			Spec->SetStringField(TEXT("pool"), UwhPoolSizeToken(GM->GetPoolSize()));
		}
	}
	if (!Spec.IsValid())
	{
		OutError = TEXT("the play's setup could not be turned into a run spec");
		return false;
	}
	// The plays are already loaded here; leaving "plays" in would have the scenario builder load
	// them a second time (and start their clocks at the buzzer). Start() below does that once.
	Spec->RemoveField(TEXT("plays"));

	// ...but SetupScenario also WIPES coach mode on the way in (SimHarness.cpp "11b": UnloadAll,
	// both team modes back to Default, every breath mode back to Real), so that one run of a batch
	// cannot bleed into the next. With "plays" stripped there is nothing to put the plays back, so
	// this call carries them - and the presentation state it owns - across the staging itself.
	const FString WhiteJson = White.bLoaded ? White.Play.SourceJson : FString();
	const FString BlackJson = Black.bLoaded ? Black.Play.SourceJson : FString();
	const bool bWasDemo = bDemoMode;
	const float WasSpeed = PlaySpeed;

	FString SetupError;
	if (!USimScenarioLibrary::SetupScenarioFromObject(World, Spec.ToSharedRef(), SetupError, nullptr))
	{
		OutError = SetupError.IsEmpty() ? FString(TEXT("the scenario could not be staged")) : SetupError;
		UE_LOG(LogSnorkeler, Warning, TEXT("[Play] Restart failed: %s"), *OutError);
		return false;
	}

	// Re-parsed rather than copied: FUwhPlayLoader is the one thing that knows how to build an
	// FUwhPlay, and a play that parsed a moment ago parses again.
	FString ReloadError;
	if (!WhiteJson.IsEmpty() && !White.bLoaded && !LoadPlay(EUwhTeam::White, WhiteJson, ReloadError))
	{
		OutError = FString::Printf(TEXT("the White play could not be re-loaded after staging: %s"), *ReloadError);
		return false;
	}
	if (!BlackJson.IsEmpty() && !Black.bLoaded && !LoadPlay(EUwhTeam::Black, BlackJson, ReloadError))
	{
		OutError = FString::Printf(TEXT("the Black play could not be re-loaded after staging: %s"), *ReloadError);
		return false;
	}
	Ours = GetPlay(OurTeam);
	if (!Ours)
	{
		OutError = TEXT("the play did not survive the staging");
		return false;
	}
	if (bWasDemo) { SetDemoMode(true); }
	if (!FMath::IsNearlyEqual(WasSpeed, 1.f)) { SetPlaySpeed(WasSpeed); }

	// SetupScenarioFromObject respawns every bot, so nothing cached survives it: Start() re-resolves
	// the modes, the breath rule, the formations and the per-bot actions from scratch.
	Start();
	UE_LOG(LogSnorkeler, Log, TEXT("[Play] Restart: '%s' staged for %s."), *Ours->Name, UwhTeamName(OurTeam));
	return true;
}

bool UUwhPlaybookSubsystem::IsActive(EUwhTeam Team) const
{
	const FTeamState& S = TeamState(Team);
	return bStarted && S.bLoaded && !S.bEnded;
}

FString UUwhPlaybookSubsystem::GetPhaseId(EUwhTeam Team) const
{
	const FTeamState& S = TeamState(Team);
	if (!S.bLoaded || !S.Play.Phases.IsValidIndex(S.PhaseIndex)) { return FString(); }
	return S.Play.Phases[S.PhaseIndex].Id;
}

FString UUwhPlaybookSubsystem::GetCaption(EUwhTeam Team) const
{
	const FTeamState& S = TeamState(Team);
	if (!S.bLoaded || !S.Play.Phases.IsValidIndex(S.PhaseIndex)) { return FString(); }
	return S.Play.Phases[S.PhaseIndex].Caption;
}

float UUwhPlaybookSubsystem::GetPlayTime(EUwhTeam Team) const
{
	return TeamState(Team).PlayTime;
}

TArray<FUwhExpectResult> UUwhPlaybookSubsystem::GetExpectResults(EUwhTeam Team) const
{
	return TeamState(Team).Expect;
}

FString UUwhPlaybookSubsystem::GetStatusJson() const
{
	TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();

	TSharedRef<FJsonObject> Loaded = MakeShared<FJsonObject>();
	Loaded->SetBoolField(TEXT("white"), White.bLoaded);
	Loaded->SetBoolField(TEXT("black"), Black.bLoaded);
	Root->SetObjectField(TEXT("loaded"), Loaded);
	Root->SetBoolField(TEXT("started"), bStarted);
	Root->SetBoolField(TEXT("paused"), bPaused);
	Root->SetStringField(TEXT("breath"), UwhPlaybookBreathModeName(BreathMode));

	for (int32 Side = 0; Side < 2; ++Side)
	{
		const EUwhTeam Team = (Side == 0) ? EUwhTeam::White : EUwhTeam::Black;
		const FTeamState& S = TeamState(Team);

		TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetBoolField(TEXT("loaded"), S.bLoaded);
		Obj->SetStringField(TEXT("name"), S.bLoaded ? S.Play.Name : FString());
		Obj->SetStringField(TEXT("phase"), GetPhaseId(Team));
		Obj->SetStringField(TEXT("caption"), GetCaption(Team));
		Obj->SetNumberField(TEXT("t"), S.PlayTime);
		Obj->SetNumberField(TEXT("t_phase"), S.PhaseTime);
		Obj->SetBoolField(TEXT("ended"), S.bEnded);
		Obj->SetStringField(TEXT("mode"), UwhPlaybookOpponentModeName(S.Mode));

		TArray<TSharedPtr<FJsonValue>> Expect;
		Expect.Reserve(S.Expect.Num());
		for (const FUwhExpectResult& E : S.Expect)
		{
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("id"), E.Id);
			Entry->SetStringField(TEXT("text"), E.Text);
			Entry->SetStringField(TEXT("state"),
				(E.State < 0) ? TEXT("pending") : ((E.State > 0) ? TEXT("pass") : TEXT("fail")));
			Entry->SetBoolField(TEXT("ok"), E.State > 0);
			Entry->SetNumberField(TEXT("at"), E.At);
			Expect.Add(MakeShared<FJsonValueObject>(Entry));
		}
		Obj->SetArrayField(TEXT("expect"), Expect);

		Root->SetObjectField((Side == 0) ? TEXT("white") : TEXT("black"), Obj);
	}

	FString Out;
	TSharedRef<FUwhPlaybookJsonWriter> Writer = FUwhPlaybookJsonWriterFactory::Create(&Out);
	FJsonSerializer::Serialize(Root, Writer);
	return Out;
}

// ===========================================================================
// M2: presentation (docs/coach_mode.md "Part 2 of the runtime: showing it to a group")
// ===========================================================================
bool UUwhPlaybookSubsystem::GetGhostPreview(EUwhTeam Team, TArray<FUwhGhostLine>& Out) const
{
	Out.Reset();

	const FUwhPlay* Play = GetPlay(Team);
	if (!Play) { return false; }
	if (Play->Phases.Num() == 0) { return true; }   // Tier 1: a formation has no intent lines

	UWorld* World = GetWorld();
	if (!World) { return false; }

	// The picture is built from the world AS IT IS NOW, with the same builder Advance uses, so a
	// ghost drawn after Restart's staging shows the staged line-up. BuildTick writes into the file
	// static runtime block; a preview must not disturb a run in progress, so the four fields it
	// touches (the puck's measured motion and the stall clocks me.stalled(s) reads) are put back.
	const bool bSavedHasPuckLoc = GUwhPlaybookRuntime.bHasLastPuckLoc;
	const FVector SavedPuckLoc = GUwhPlaybookRuntime.LastPuckLoc;
	const FVector SavedPuckVel = GUwhPlaybookRuntime.PuckVelocity;
	const TMap<TWeakObjectPtr<const ASnorkelerCharacter>, float> SavedStall = GUwhPlaybookRuntime.StallSeconds;

	ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>();
	FUwhPlaybookTick Tick;
	UwhPlaybookBuildTick(World, GM, 0.f, GetPlay(EUwhTeam::White), GetPlay(EUwhTeam::Black), Tick);

	GUwhPlaybookRuntime.bHasLastPuckLoc = bSavedHasPuckLoc;
	GUwhPlaybookRuntime.LastPuckLoc = SavedPuckLoc;
	GUwhPlaybookRuntime.PuckVelocity = SavedPuckVel;
	GUwhPlaybookRuntime.StallSeconds = SavedStall;

	const int32 Side = UwhPlaybookTeamIndex(Team);
	const FUwhPlayPhase& First = Play->Phases[0];

	// The frame is rebuilt rather than read off FTeamState: a ghost is normally asked for BEFORE
	// Start(), which is what fills that in.
	const FUwhPlayFrame Frame = FUwhPlayFrame::For(Team, UwhPlaybookCourtBox(World));

	FUwhPlaybookScope Scope;
	Scope.Team = Team;
	Scope.TeamIndex = Side;
	Scope.PhaseId = First.Id;
	Scope.TInPhase = 0.f;
	Scope.TInPlay = 0.f;
	Scope.bManual = false;
	Scope.Frame = &Frame;
	Scope.Points = &Play->Points;

	// Formation order, so the coach reads the lines the way the line-up is written.
	for (const FString& PosName : UwhPlayPositionNames())
	{
		ASnorkelerCharacter* const* Found = Tick.Positions[Side].Find(PosName);
		if (!Found || !IsValid(*Found)) { continue; }
		const ASnorkelerCharacter* Swimmer = *Found;

		const TArray<FUwhPlayRule>* Rules = First.Rules.Find(PosName);
		if (!Rules) { Rules = First.Rules.Find(TEXT("*")); }
		if (!Rules || Rules->Num() == 0) { continue; }

		FUwhPlaybookScope BotScope = Scope;
		BotScope.Bot = Swimmer;
		BotScope.Where = FString::Printf(TEXT("%s %s ghost"), UwhTeamName(Team), *PosName);
		FUwhPlaybookSensors Sensors(Tick, BotScope);

		FUwhResolvedAction Action;
		const FUwhPlayRule* Matched = nullptr;
		if (!UwhPlaybookPickRule(*Rules, Sensors, BotScope, Tick, Swimmer, First.Id, Action, &Matched)) { continue; }
		if (!Matched) { continue; }
		Action.Position = PosName;
		// "default" is "play normally": there is nothing to draw, and a line saying so would clutter
		// the very picture the ghost exists to simplify.
		if (Action.Verb == EUwhPlayVerb::Default) { continue; }

		FUwhGhostLine Line;
		Line.Position = PosName;
		Line.Verb = Action.Verb;
		Line.From = Swimmer->GetActorLocation();
		Line.From.Z = Frame.FloorZ;            // the ghost is a whiteboard: everything on the floor plane
		Line.bHasTo = Action.bHasTarget;
		if (Line.bHasTo)
		{
			Line.To = Action.Target;
			Line.To.Z = Frame.FloorZ;
		}
		else if (Action.Receiver.IsValid())
		{
			// pass_to has no point of its own; the receiver IS the point a coach draws to.
			Line.To = Action.Receiver->GetActorLocation();
			Line.To.Z = Frame.FloorZ;
			Line.bHasTo = true;
		}
		Line.Label = UwhPlaybookGhostLabel(PosName, Matched->Action);
		Out.Add(MoveTemp(Line));
	}

	return true;
}

void UUwhPlaybookSubsystem::SetDemoMode(bool bOn)
{
	if (bDemoMode == bOn) { return; }
	bDemoMode = bOn;

	UWorld* World = GetWorld();

	if (bOn)
	{
		// ---- a fixed engine step, so a replay is a replay -------------------
		// Only in a game / PIE world, and never when something else already owns the step: the
		// headless harness runs its whole batch under FApp::SetUseFixedTimeStep(true), and taking
		// that away from it (or "restoring" it afterwards) would change every run in the batch.
		const bool bGameWorld = World && (World->WorldType == EWorldType::Game || World->WorldType == EWorldType::PIE);
		if (bGameWorld && bDemoUsesFixedStep && !FApp::UseFixedTimeStep())
		{
			GUwhPlaybookRuntime.bPrevUseFixedTimeStep = FApp::UseFixedTimeStep();
			GUwhPlaybookRuntime.PrevFixedDeltaTime = FApp::GetFixedDeltaTime();
			GUwhPlaybookRuntime.bDemoOwnsTimeStep = true;
			FApp::SetUseFixedTimeStep(true);
			FApp::SetFixedDeltaTime(1.0 / 60.0);
		}

		// ---- no steering noise, and the play's seed ---------------------------
		GUwhPlaybookRuntime.PrevSteeringNoise.Reset();
		int32 Seed = 0;
		bool bHasSeed = false;
		if (const FUwhPlay* Play = GetPlay(EUwhTeam::White)) { Seed = Play->Setup.Seed; bHasSeed = true; }
		else if (const FUwhPlay* Other = GetPlay(EUwhTeam::Black)) { Seed = Other->Setup.Seed; bHasSeed = true; }
		UwhPlaybookApplyDemoTuning(World, Seed, bHasSeed);

		UE_LOG(LogSnorkeler, Log, TEXT("[Coach] demo mode ON (fixed step %s, %d bot(s) de-noised, seed %d)"),
			GUwhPlaybookRuntime.bDemoOwnsTimeStep ? TEXT("1/60") : TEXT("left alone"),
			GUwhPlaybookRuntime.PrevSteeringNoise.Num(), bHasSeed ? Seed : 0);
		return;
	}

	// ---- off: put the match tuning back -------------------------------------
	if (GUwhPlaybookRuntime.bDemoOwnsTimeStep)
	{
		FApp::SetUseFixedTimeStep(GUwhPlaybookRuntime.bPrevUseFixedTimeStep);
		FApp::SetFixedDeltaTime(GUwhPlaybookRuntime.PrevFixedDeltaTime);
		GUwhPlaybookRuntime.bDemoOwnsTimeStep = false;
	}
	for (const TPair<TWeakObjectPtr<ASnorkelerAIController>, float>& Pair : GUwhPlaybookRuntime.PrevSteeringNoise)
	{
		if (ASnorkelerAIController* AI = Pair.Key.Get()) { AI->SteeringNoiseDegrees = Pair.Value; }
	}
	GUwhPlaybookRuntime.PrevSteeringNoise.Reset();
	UE_LOG(LogSnorkeler, Log, TEXT("[Coach] demo mode OFF (match tuning restored)."));
}

void UUwhPlaybookSubsystem::SetPlaySpeed(float Speed)
{
	// 0.05 is about as slow as the animation still reads; 2 is as fast as a coach can narrate.
	const float Clamped = FMath::Clamp(Speed, 0.05f, 2.f);
	PlaySpeed = Clamped;

	if (UWorld* World = GetWorld())
	{
		// Global dilation rather than the play clock: the point is to slow the PICTURE down, so the
		// swimmers, the puck and the play clock all stretch together and the demo stays honest.
		UGameplayStatics::SetGlobalTimeDilation(World, Clamped);
	}
	UE_LOG(LogSnorkeler, Log, TEXT("[Coach] play speed %.2fx"), Clamped);
}

// ===========================================================================
// What the bots ask
// ===========================================================================
const FUwhResolvedAction* UUwhPlaybookSubsystem::GetActiveRule(const ASnorkelerCharacter* Bot)
{
	if (!bStarted || !IsValid(Bot)) { return nullptr; }

	// First reader of the frame advances the play, so every bot of this frame sees the same phase
	// whatever order the controllers tick in.
	AdvanceIfNeeded();

	const FTeamState& S = TeamState(Bot->GetTeam());
	if (!S.bLoaded || S.bEnded) { return nullptr; }
	return S.Actions.Find(TWeakObjectPtr<const ASnorkelerCharacter>(Bot));
}

EUwhOpponentMode UUwhPlaybookSubsystem::GetTeamMode(EUwhTeam Team) const
{
	return TeamState(Team).Mode;
}

void UUwhPlaybookSubsystem::SetTeamMode(EUwhTeam Team, EUwhOpponentMode Mode)
{
	FTeamState& S = TeamState(Team);
	if (S.Mode == Mode) { return; }
	S.Mode = Mode;
	UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s now plays '%s'."), UwhTeamName(Team), UwhPlaybookOpponentModeName(Mode));
}

const FUwhFormationOverride* UUwhPlaybookSubsystem::GetFormationOverride(EUwhTeam Team) const
{
	const FTeamState& S = TeamState(Team);
	return (S.bLoaded && S.Play.bHasFormationOverride) ? &S.Play.FormationOverride : nullptr;
}

bool UUwhPlaybookSubsystem::GetPositionSlots(EUwhTeam Team, EUwhFormation Formation, EUwhPosition Position,
	FUwhSlotXY& OutLoose, FUwhSlotXY& OutTeamCarries, FUwhSlotXY& OutOpponentCarries,
	bool& bOutCycles, bool& bOutDeepSwingStarter, bool& bOutSwingReceiver, EUwhPositionClass& OutClass) const
{
	const FUwhFormationOverride* Override = GetFormationOverride(Team);
	const FUwhPositionOverride* Row = Override ? Override->Positions.Find(Position) : nullptr;

	if (Override && Override->bCustom)
	{
		// No base table to sit on: everything comes from the play, and a position it does not list
		// simply is not fielded.
		if (!Row) { return false; }
		OutLoose = Row->bHasLoose ? Row->Loose : FUwhSlotXY();
		OutTeamCarries = Row->bHasTeamCarries ? Row->TeamCarries : OutLoose;
		OutOpponentCarries = Row->bHasOpponentCarries ? Row->OpponentCarries : OutLoose;
		bOutCycles = Row->bCycles.Get(false);
		bOutDeepSwingStarter = Row->bDeepSwingStarter.Get(false);
		bOutSwingReceiver = Row->bSwingReceiver.Get(false);
		OutClass = Row->Class.Get(EUwhPositionClass::Forward);
		return true;
	}

	// An override names the table it is written against; without one we answer for the formation the
	// controller is playing.
	const EUwhFormation Base = Override ? Override->Base : Formation;
	const FSnorkelerAiPositionDef* Def = SnorkelerAiFindPosition(Base, Position);
	if (!Def) { return false; }

	OutLoose.Ahead = Def->Loose.Ahead;
	OutLoose.Side = Def->Loose.Side;
	OutTeamCarries.Ahead = Def->TeamCarries.Ahead;
	OutTeamCarries.Side = Def->TeamCarries.Side;
	OutOpponentCarries.Ahead = Def->OpponentCarries.Ahead;
	OutOpponentCarries.Side = Def->OpponentCarries.Side;
	bOutCycles = Def->bStrongSideCycles;
	bOutDeepSwingStarter = Def->bDeepSwingStarter;
	bOutSwingReceiver = Def->bSwingReceiver;
	OutClass = Def->Class;

	if (Row)
	{
		if (Row->bHasLoose) { OutLoose = Row->Loose; }
		if (Row->bHasTeamCarries) { OutTeamCarries = Row->TeamCarries; }
		if (Row->bHasOpponentCarries) { OutOpponentCarries = Row->OpponentCarries; }
		if (Row->bCycles.IsSet()) { bOutCycles = Row->bCycles.GetValue(); }
		if (Row->bDeepSwingStarter.IsSet()) { bOutDeepSwingStarter = Row->bDeepSwingStarter.GetValue(); }
		if (Row->bSwingReceiver.IsSet()) { bOutSwingReceiver = Row->bSwingReceiver.GetValue(); }
		if (Row->Class.IsSet()) { OutClass = Row->Class.GetValue(); }
	}
	return true;
}

// ===========================================================================
// Events
// ===========================================================================
bool UUwhPlaybookSubsystem::IsPendingPasser(const ASnorkelerCharacter* Who) const
{
	if (!Who || !bStarted) { return false; }
	for (const FTeamState* S : { &White, &Black })
	{
		if (S->bLoaded && !S->bEnded && S->PendingPasser.IsValid() && S->PendingPasser.Get() == Who
			&& S->PendingReceiver.IsValid() && S->PlayTime <= S->PendingReceiverUntil)
		{
			return true;
		}
	}
	return false;
}

bool UUwhPlaybookSubsystem::IsPassReservedAgainst(const ASnorkelerCharacter* Who) const
{
	if (!Who || !bStarted) { return false; }
	for (const FTeamState* S : { &White, &Black })
	{
		if (!S->bLoaded || S->bEnded) { continue; }
		if (!S->PendingPasser.IsValid() || !S->PendingReceiver.IsValid()) { continue; }
		if (S->PlayTime > S->PendingReceiverUntil) { continue; }
		const ASnorkelerCharacter* Receiver = S->PendingReceiver.Get();
		if (!IsValid(Receiver) || Receiver == Who) { continue; }

		// Our own side: refused outright, passer included, so a teammate on the normal tree running
		// through the lane cannot take a pass the coach gave to somebody else.
		if (Receiver->GetTeam() == Who->GetTeam()) { return true; }

		// Their side: a pass in the air is a fair contest and stays one. It is only once the puck has
		// STOPPED, with the man it was aimed at standing over it, that the pick-up became a coin toss
		// over a few centimetres - and losing that is not a defence reading the pass, it is the pass
		// not arriving. So the defence is refused in exactly that case and in no other.
		if (PassArrivalRadius <= 0.f) { continue; }
		const APuckActor* Puck = GUwhPlaybookRuntime.Puck.Get();
		if (!Puck || Puck->GetMotionState() != EPuckMotion::Resting) { continue; }
		if (FVector::Dist2D(Receiver->GetActorLocation(), Puck->GetActorLocation())
			<= static_cast<double>(PassArrivalRadius))
		{
			return true;
		}
	}
	return false;
}

void UUwhPlaybookSubsystem::NotifyPuckReleased(ASnorkelerCharacter* By, EUwhPuckRelease Kind)
{
	if (!bStarted) { return; }
	if (By && (By->bReferee || By->bSpectator)) { return; }
	Pending.Released.Emplace(TWeakObjectPtr<ASnorkelerCharacter>(By), Kind);
}

void UUwhPlaybookSubsystem::NotifyPuckPickedUp(ASnorkelerCharacter* By)
{
	if (!bStarted) { return; }
	// A referee lifting the puck out of the trough during a restart is not a pass being received.
	if (By && (By->bReferee || By->bSpectator)) { return; }
	Pending.PickedUp.Emplace(TWeakObjectPtr<ASnorkelerCharacter>(By));
}

void UUwhPlaybookSubsystem::NotifyPuckTransferred(ASnorkelerCharacter* From, ASnorkelerCharacter* To)
{
	if (!bStarted) { return; }
	if (To && (To->bReferee || To->bSpectator)) { return; }
	Pending.Transferred.Emplace(TWeakObjectPtr<ASnorkelerCharacter>(From), TWeakObjectPtr<ASnorkelerCharacter>(To));
}

void UUwhPlaybookSubsystem::NotifyGoal(EUwhTeam ScoringTeam)
{
	if (!bStarted) { return; }
	Pending.Goals.Add(ScoringTeam);
}

void UUwhPlaybookSubsystem::BindWorldDelegates()
{
	UWorld* World = GetWorld();
	if (!World) { return; }
	GUwhPlaybookRuntime.Adopt(this);

	// The puck and the game mode both exist by BeginPlay, but a play may be loaded before the level
	// is up (the sim harness stages one from a spec), so this is retried from Tick until it takes.
	APuckActor* Puck = GUwhPlaybookRuntime.Puck.Get();
	if (!Puck)
	{
		for (TActorIterator<APuckActor> It(World); It; ++It)
		{
			if (IsValid(*It)) { Puck = *It; break; }
		}
		if (Puck)
		{
			GUwhPlaybookRuntime.Puck = Puck;
			Puck->OnPuckReleased.AddUObject(this, &UUwhPlaybookSubsystem::NotifyPuckReleased);
			Puck->OnPuckPickedUp.AddUObject(this, &UUwhPlaybookSubsystem::NotifyPuckPickedUp);
			Puck->OnPuckTransferred.AddUObject(this, &UUwhPlaybookSubsystem::NotifyPuckTransferred);
		}
	}

	ASnorkelerGameMode* GM = GUwhPlaybookRuntime.GameMode.Get();
	if (!GM)
	{
		GM = World->GetAuthGameMode<ASnorkelerGameMode>();
		if (GM)
		{
			GUwhPlaybookRuntime.GameMode = GM;
			GM->OnGoal.AddUObject(this, &UUwhPlaybookSubsystem::NotifyGoal);
		}
	}

	bDelegatesBound = (Puck != nullptr) && (GM != nullptr);
}

void UUwhPlaybookSubsystem::RefreshTeamPositions(EUwhTeam Team)
{
	UWorld* World = GetWorld();
	if (!World) { return; }
	ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>();
	if (!GM) { return; }

	int32 Redealt = 0;
	for (ASnorkelerCharacter* Swimmer : GM->GetTeamPlayers(Team))
	{
		if (!IsValid(Swimmer)) { continue; }
		if (ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(Swimmer->GetController()))
		{
			AI->RefreshAssignedPosition();
			++Redealt;
		}
	}
	UE_LOG(LogSnorkeler, Verbose, TEXT("[Play] %s: %d position%s re-dealt."),
		UwhTeamName(Team), Redealt, (Redealt == 1) ? TEXT("") : TEXT("s"));
}

// ===========================================================================
// Validation / vocabulary
// ===========================================================================
FString UUwhPlaybookSubsystem::ValidateJson(const FString& Json)
{
	FUwhPlay Play;
	TArray<FString> Errors;
	if (!FUwhPlayLoader::Load(Json, Play, Errors))
	{
		return Errors.Num() > 0 ? FString::Join(Errors, TEXT("; ")) : FString(TEXT("the play could not be parsed"));
	}
	TArray<FString> ValidateErrors;
	if (!FUwhPlayLoader::Validate(Play, ValidateErrors, nullptr))
	{
		return ValidateErrors.Num() > 0 ? FString::Join(ValidateErrors, TEXT("; ")) : FString(TEXT("the play is not valid"));
	}
	return FString();
}

// ===========================================================================
// The advance
// ===========================================================================
void UUwhPlaybookSubsystem::AdvanceIfNeeded()
{
	if (!bStarted || bPaused) { return; }

	const uint64 Frame = GFrameCounter;
	if (Frame == LastAdvanceFrame) { return; }
	LastAdvanceFrame = Frame;

	const UWorld* World = GetWorld();
	Advance(World ? World->GetDeltaSeconds() : 0.f);
}

void UUwhPlaybookSubsystem::EndAllPlays()
{
	for (EUwhTeam Team : { EUwhTeam::White, EUwhTeam::Black })
	{
		FTeamState& S = TeamState(Team);
		if (!S.bLoaded || !bStarted || S.bEnded) { continue; }
		S.bEnded = true;
		const FString PhaseId = S.Play.Phases.IsValidIndex(S.PhaseIndex) ? S.Play.Phases[S.PhaseIndex].Id : FString();
		UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s '%s' ended by the run at %.1f s."), UwhTeamName(Team), *S.Play.Name, S.PlayTime);
		UwhPlaybookFinishPlay(S.Play, S.Expect, S.PlayTime, Team, PhaseId, bVerboseLog, S.Actions, S.LastRuleId);
	}
}

void UUwhPlaybookSubsystem::Advance(float DeltaSeconds)
{
	UWorld* World = GetWorld();
	if (!World || !bStarted) { return; }
	GUwhPlaybookRuntime.Adopt(this);

	ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>();

	// Dead ball: the play clock does not run between a goal and the buzzer (docs/coach_mode.md
	// "What still wins over a script"). The events raised in there are the restart's own - the
	// referee lifting the puck out of the trough, players dropping it on the way to the wall - and
	// mean nothing to the play, so they are dropped. A GOAL is the exception: the play that was
	// waiting for it has to see it, and at the play time it happened, so it runs with dt 0.
	const bool bLive = (GM == nullptr) || GM->IsPlayLive();
	if (!bLive)
	{
		Pending.Released.Reset();
		Pending.PickedUp.Reset();
		Pending.Transferred.Reset();
		if (Pending.Goals.Num() == 0) { return; }
		DeltaSeconds = 0.f;
	}

	// ---- the world picture, once for both sides ---------------------------
	FUwhPlaybookTick Tick;
	UwhPlaybookBuildTick(World, GM, DeltaSeconds, GetPlay(EUwhTeam::White), GetPlay(EUwhTeam::Black), Tick);
	UwhPlaybookConsumeEvents(World, Tick, Pending.Released, Pending.PickedUp, Pending.Transferred, Pending.Goals,
		PassWindowSeconds, LastReleaser, LastReleaseTime, bLastReleaseWasFlick);

	const bool bManualThisAdvance = bStepRequested;

	for (int32 Side = 0; Side < 2; ++Side)
	{
		const EUwhTeam Team = (Side == 0) ? EUwhTeam::White : EUwhTeam::Black;
		FTeamState& S = TeamState(Team);
		if (!S.bLoaded || S.bEnded) { continue; }

		S.PlayTime += DeltaSeconds;
		S.PhaseTime += DeltaSeconds;

		UwhPlaybookUpdateAggregates(Side, S.Frame, Tick);

		FUwhPlaybookScope Scope;
		Scope.Team = Team;
		Scope.TeamIndex = Side;
		Scope.Bot = nullptr;
		Scope.PhaseId = GetPhaseId(Team);
		Scope.TInPhase = S.PhaseTime;
		Scope.TInPlay = S.PlayTime;
		Scope.bManual = bManualThisAdvance;
		Scope.Frame = &S.Frame;
		Scope.Points = &S.Play.Points;
		Scope.Where = FString::Printf(TEXT("%s next"), UwhTeamName(Team));

		bool bEndedNow = false;

		// ---- phase transitions: first true `next` wins --------------------
		if (S.Play.Phases.IsValidIndex(S.PhaseIndex))
		{
			const FUwhPlayPhase& Phase = S.Play.Phases[S.PhaseIndex];
			if (Phase.bTerminal)
			{
				// Entered last advance; a terminal phase is where a play stops.
				bEndedNow = true;
			}
			else
			{
				FUwhPlaybookSensors Sensors(Tick, Scope);
				for (const FUwhPlayTransition& Next : Phase.Next)
				{
					bool bFire = false;
					if (Next.bManual)
					{
						bFire = bManualThisAdvance;
					}
					else if (Next.When.IsValid())
					{
						bFire = UwhPlaybookEval(*Next.When, Sensors, Scope);
					}
					if (!bFire) { continue; }

					UwhPlaybookEnterPhase(S.Play, Team, Next.To, Scope.PhaseId, S.PlayTime, bVerboseLog,
						S.PhaseIndex, S.PhaseTime, bPaused, S.bPauseRequested);
					// Re-read: the new phase may be terminal, which ends the play after entering it.
					Scope.PhaseId = GetPhaseId(Team);
					Scope.TInPhase = S.PhaseTime;
					if (S.PhaseIndex == INDEX_NONE || (S.Play.Phases.IsValidIndex(S.PhaseIndex)
						&& S.Play.Phases[S.PhaseIndex].bTerminal))
					{
						bEndedNow = true;
					}
					break;
				}
			}
		}
		else if (S.Play.Phases.Num() > 0)
		{
			// A transition pointed at "end", or at a phase that is not there: the play is over.
			bEndedNow = true;
		}
		// A play with no phases at all is a Tier 1 formation: nothing to transition, it simply runs
		// its clock out while the expectations watch the shape.

		// ---- the play clock ----------------------------------------------
		if (!bEndedNow && S.Play.Setup.Seconds > 0.f && S.PlayTime >= S.Play.Setup.Seconds)
		{
			UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s '%s' ends: %.1f s of %.0f s used."),
				UwhTeamName(Team), *S.Play.Name, S.PlayTime, S.Play.Setup.Seconds);
			bEndedNow = true;
		}

		// ---- expectations --------------------------------------------------
		UwhPlaybookScoreExpectations(S.Play, S.Expect, S.ExpectArmed, S.PlayTime, Team, bVerboseLog, Tick, Scope);

		if (bEndedNow)
		{
			if (!S.bEnded)
			{
				S.bEnded = true;
				UwhPlaybookFinishPlay(S.Play, S.Expect, S.PlayTime, Team, Scope.PhaseId, bVerboseLog,
					S.Actions, S.LastRuleId);
			}
			continue;
		}

		// ---- what every bot does this tick ---------------------------------
		if (S.Play.Phases.IsValidIndex(S.PhaseIndex))
		{
			UwhPlaybookRebuildActions(S.Play.Phases[S.PhaseIndex], Team, Tick, Scope, bVerboseLog,
				S.PlayTime, PassWindowSeconds, S.Actions, S.LastRuleId, S.PendingReceiver, S.PendingReceiverUntil, S.PendingPasser);
		}
	}

	// "manual" is true for exactly one advance.
	bStepRequested = false;
	Pending.Reset();
}

namespace
{

/** The world picture for one advance: the puck and its measured velocity, both rosters, who plays
    where, the per-team point-resolution context and the stall clocks. Built once, read by every
    sensor of that frame. */
void UwhPlaybookBuildTick(UWorld* World, ASnorkelerGameMode* GM, float DeltaSeconds,
	const FUwhPlay* WhitePlay, const FUwhPlay* BlackPlay, FUwhPlaybookTick& Out)
{
	const FUwhPlay* Plays[2] = { WhitePlay, BlackPlay };

	// ---- the puck ----------------------------------------------------------
	APuckActor* Puck = GUwhPlaybookRuntime.Puck.Get();
	if (!Puck)
	{
		for (TActorIterator<APuckActor> It(World); It; ++It)
		{
			if (IsValid(*It)) { Puck = *It; break; }
		}
		GUwhPlaybookRuntime.Puck = Puck;
	}
	if (Puck)
	{
		Out.Puck = Puck;
		Out.bHasPuck = true;
		Out.PuckLoc = Puck->GetActorLocation();
		Out.Holder = Puck->GetCarrier();

		// The puck is kinematic (no physics velocity to read), so its speed is measured by
		// differencing its location across advances - the same trick the AI's PredictPuckRest uses.
		if (GUwhPlaybookRuntime.bHasLastPuckLoc && DeltaSeconds > UE_KINDA_SMALL_NUMBER)
		{
			GUwhPlaybookRuntime.PuckVelocity = (Out.PuckLoc - GUwhPlaybookRuntime.LastPuckLoc) / DeltaSeconds;
		}
		GUwhPlaybookRuntime.LastPuckLoc = Out.PuckLoc;
		GUwhPlaybookRuntime.bHasLastPuckLoc = true;

		Out.PuckVel = GUwhPlaybookRuntime.PuckVelocity;
		// Where it will actually stop while it is travelling (the puck knows its own bump / flick
		// maths); the velocity lookahead is only the fallback for a puck nobody has released.
		Out.PuckRest = Puck->IsLoose() ? Puck->GetPredictedRestLocation()
			: Out.PuckLoc + Out.PuckVel * UwhPlaybookRestLookahead;
		Out.PuckRest.Z = Out.PuckLoc.Z;
	}

	// ---- rosters and who plays where --------------------------------------
	for (int32 Side = 0; Side < 2; ++Side)
	{
		const EUwhTeam Team = (Side == 0) ? EUwhTeam::White : EUwhTeam::Black;
		TArray<ASnorkelerCharacter*>& Roster = Out.Roster[Side];

		if (GM)
		{
			Roster = GM->GetTeamPlayers(Team);
		}
		else
		{
			// No game mode (an unlikely world, but the play must not crash in it).
			for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
			{
				ASnorkelerCharacter* C = *It;
				if (!IsValid(C) || C->bSpectator || C->bReferee) { continue; }
				if (C->GetTeam() == Team) { Roster.Add(C); }
			}
		}

		const FUwhPlay* Play = Plays[Side];
		const EUwhFormation Formation = GM ? GM->GetFormation(Team)
			: ((Play && Play->bHasFormation) ? Play->Formation : EUwhFormation::F_3_3);
		const FString HumanPosition = UwhPlaybookFirstPositionName(Play, Formation);

		for (ASnorkelerCharacter* C : Roster)
		{
			if (!IsValid(C)) { continue; }
			FString PosName;
			if (const ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(C->GetController()))
			{
				PosName = UwhPositionName(AI->GetAssignedPosition());
			}
			else
			{
				// The human is index 0 of the position roster, so it holds the formation's first
				// position (ASnorkelerAIController::ComputePositionFor deals them in that order).
				PosName = HumanPosition;
			}
			// First one in wins: two swimmers on one position would otherwise make the map's answer
			// depend on iteration order.
			if (!PosName.IsEmpty() && !Out.Positions[Side].Contains(PosName))
			{
				Out.Positions[Side].Add(PosName, C);
			}
		}

		Out.OverridePositions[Side] = (Play && Play->bHasFormationOverride)
			? Play->FormationOverride.Positions.Num() : 0;
	}

	// Who is carrying it, and what they are called.
	if (Out.Holder)
	{
		const int32 Side = UwhPlaybookTeamIndex(Out.Holder->GetTeam());
		Out.HolderTeam = Side;
		if (const FString* Found = Out.Positions[Side].FindKey(Out.Holder))
		{
			Out.HolderPosition = *Found;
		}
	}

	// ---- the per-team resolve context the point forms read ----------------
	for (int32 Side = 0; Side < 2; ++Side)
	{
		FUwhPlayResolveContext& Ctx = Out.Resolve[Side];
		Ctx.bHasPuck = Out.bHasPuck;
		Ctx.PuckLoc = Out.PuckLoc;
		Ctx.PuckRest = Out.PuckRest;
		Ctx.bHasCarrier = (Out.Holder != nullptr && Out.HolderTeam == Side);
		Ctx.CarrierLoc = Ctx.bHasCarrier ? Out.Holder->GetActorLocation() : Out.PuckLoc;

		for (const TPair<FString, ASnorkelerCharacter*>& Pair : Out.Positions[Side])
		{
			if (IsValid(Pair.Value)) { Ctx.Ours.Add(Pair.Key, Pair.Value->GetActorLocation()); }
		}
		for (const TPair<FString, ASnorkelerCharacter*>& Pair : Out.Positions[1 - Side])
		{
			if (IsValid(Pair.Value)) { Ctx.Theirs.Add(Pair.Key, Pair.Value->GetActorLocation()); }
		}
	}

	// ---- the stall clocks me.stalled(s) reads ------------------------------
	for (TMap<TWeakObjectPtr<const ASnorkelerCharacter>, float>::TIterator It(GUwhPlaybookRuntime.StallSeconds); It; ++It)
	{
		if (!It.Key().IsValid()) { It.RemoveCurrent(); }
	}
	for (int32 Side = 0; Side < 2; ++Side)
	{
		for (const ASnorkelerCharacter* C : Out.Roster[Side])
		{
			if (!IsValid(C)) { continue; }
			float& Held = GUwhPlaybookRuntime.StallSeconds.FindOrAdd(TWeakObjectPtr<const ASnorkelerCharacter>(C));
			Held = (C->GetVelocity().Size() < UwhPlaybookStillSpeed) ? (Held + DeltaSeconds) : 0.f;
		}
	}
}

/** Turn the events raised since the last advance into this advance's per-team edge flags. */
void UwhPlaybookConsumeEvents(UWorld* World, FUwhPlaybookTick& Tick,
	const TArray<TPair<TWeakObjectPtr<ASnorkelerCharacter>, EUwhPuckRelease>>& Released,
	const TArray<TWeakObjectPtr<ASnorkelerCharacter>>& PickedUp,
	const TArray<TPair<TWeakObjectPtr<ASnorkelerCharacter>, TWeakObjectPtr<ASnorkelerCharacter>>>& Transferred,
	const TArray<EUwhTeam>& Goals, float PassWindowSeconds,
	TWeakObjectPtr<ASnorkelerCharacter>& InOutLastReleaser, float& InOutLastReleaseTime,
	bool& bInOutLastWasFlick)
{
	const float Now = World ? static_cast<float>(World->GetTimeSeconds()) : 0.f;

	auto PositionOf = [&Tick](const ASnorkelerCharacter* C) -> FString
	{
		if (!C) { return FString(); }
		const int32 Side = UwhPlaybookTeamIndex(C->GetTeam());
		if (const FString* Found = Tick.Positions[Side].FindKey(const_cast<ASnorkelerCharacter*>(C)))
		{
			return *Found;
		}
		return FString();
	};

	// ---- releases: a pass has left a stick, and the puck is loose ----------
	for (const TPair<TWeakObjectPtr<ASnorkelerCharacter>, EUwhPuckRelease>& Event : Released)
	{
		ASnorkelerCharacter* By = Event.Key.Get();
		// The puck being loose is a fact about the world, so both sides see it.
		Tick.Events[0].bPuckLoose = true;
		Tick.Events[1].bPuckLoose = true;
		if (!IsValid(By)) { continue; }
		// A drop (the carrier surfaced, left the bottom or was reset) is not a pass: nobody meant it
		// to go anywhere, so it neither counts as pass_sent nor opens a pass window. It still ends
		// any window a real pass had open, since the puck is now loose for a different reason.
		if (Event.Value == EUwhPuckRelease::Drop)
		{
			InOutLastReleaser = nullptr;
			continue;
		}

		const int32 Side = UwhPlaybookTeamIndex(By->GetTeam());
		Tick.Events[Side].bPassSent = true;
		const FString Pos = PositionOf(By);
		if (!Pos.IsEmpty()) { Tick.Events[Side].PassSentBy.AddUnique(Pos); }

		// The pass window: whoever picks it up within PassWindowSeconds took this pass.
		InOutLastReleaser = By;
		InOutLastReleaseTime = Now;
		bInOutLastWasFlick = (Event.Value == EUwhPuckRelease::Flick);
	}

	// ---- pick-ups: a received pass, or a turnover -------------------------
	for (const TWeakObjectPtr<ASnorkelerCharacter>& Picked : PickedUp)
	{
		ASnorkelerCharacter* By = Picked.Get();
		if (!IsValid(By)) { continue; }

		ASnorkelerCharacter* Releaser = InOutLastReleaser.Get();
		if (!IsValid(Releaser) || (Now - InOutLastReleaseTime) > PassWindowSeconds) { continue; }

		const int32 Side = UwhPlaybookTeamIndex(By->GetTeam());
		const int32 FromSide = UwhPlaybookTeamIndex(Releaser->GetTeam());
		if (Side == FromSide)
		{
			// A player re-taking their own bump has not received a pass.
			if (By == Releaser) { continue; }
			Tick.Events[Side].bPassReceived = true;
			const FString Pos = PositionOf(By);
			if (!Pos.IsEmpty()) { Tick.Events[Side].PassReceivedBy.AddUnique(Pos); }
		}
		else
		{
			// Their side picked up what we put down: that is a turnover for us.
			Tick.Events[FromSide].bTurnover = true;
		}
		InOutLastReleaser = nullptr;
	}

	// ---- steals -----------------------------------------------------------
	for (const TPair<TWeakObjectPtr<ASnorkelerCharacter>, TWeakObjectPtr<ASnorkelerCharacter>>& Move : Transferred)
	{
		ASnorkelerCharacter* From = Move.Key.Get();
		ASnorkelerCharacter* To = Move.Value.Get();
		if (!IsValid(To) || !IsValid(From)) { continue; }

		const int32 ToSide = UwhPlaybookTeamIndex(To->GetTeam());
		const int32 FromSide = UwhPlaybookTeamIndex(From->GetTeam());
		if (ToSide == FromSide) { continue; }   // a hand-over inside a side is not a steal

		Tick.Events[ToSide].bSteal = true;
		Tick.Events[FromSide].bTurnover = true;
	}

	// ---- goals ------------------------------------------------------------
	for (const EUwhTeam Scoring : Goals)
	{
		const int32 Side = UwhPlaybookTeamIndex(Scoring);
		Tick.Events[Side].bGoal = true;
		Tick.Events[1 - Side].bGoalAgainst = true;
	}
}

/** The run-level counters the ExpectOnly sensors read (possession, passes, puck.middle_fraction). */
void UwhPlaybookUpdateAggregates(int32 Side, const FUwhPlayFrame& Frame, const FUwhPlaybookTick& Tick)
{
	FUwhPlaybookAggregates& A = GUwhPlaybookRuntime.Agg[Side];

	++A.Samples;
	if (Tick.Holder != nullptr && Tick.HolderTeam == Side) { ++A.CarrySamples; }

	if (Tick.bHasPuck)
	{
		double U = 0.0;
		double V = 0.0;
		Frame.ToUV(Tick.PuckLoc, U, V);
		if (V > 0.2 && V < 0.8) { ++A.MiddleSamples; }

		if (Tick.Events[Side].bPassSent)
		{
			// The reference point puck.u_delta_abs / puck.v_delta_abs measure from.
			A.PassU = U;
			A.PassV = V;
			A.bHasPassUV = true;
		}
	}
	if (Tick.Events[Side].bPassReceived) { ++A.PassCount; }   // completed passes, as the vocabulary says
}

/** Evaluate one condition. An error is false and is logged once, never thrown. */
bool UwhPlaybookEval(const UwhExpr::Expr& Condition, UwhExpr::ISensors& Sensors, const FUwhPlaybookScope& Scope)
{
	const UwhExpr::Value V = Condition.Eval(Sensors);
	if (V.IsError())
	{
		// A broken condition is false, and says so once: a play is authored data, and a demo must
		// not turn into a wall of log.
		UwhPlaybookLogOnce(FString::Printf(TEXT("%s: '%s' - %s"),
			*Scope.Where, *FString(UTF8_TO_TCHAR(Condition.Source().c_str())),
			*FString(UTF8_TO_TCHAR(V.S.c_str()))));
		return false;
	}
	return V.Truthy();
}

/** Move a team's play to phase `To`: the index, the phase clock, the caption and a pause_on_enter. */
void UwhPlaybookEnterPhase(const FUwhPlay& Play, EUwhTeam Team, const FString& To, const FString& From,
	float PlayTime, bool bVerbose, int32& InOutPhaseIndex, float& OutPhaseTime,
	bool& bInOutPaused, bool& bOutPauseRequested)
{
	const int32 Index = Play.FindPhase(To);
	InOutPhaseIndex = Index;
	OutPhaseTime = 0.f;

	if (bVerbose)
	{
		UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s phase %s -> %s (t %.1f)"),
			UwhTeamName(Team), From.IsEmpty() ? TEXT("-") : *From, *To, PlayTime);
	}

	if (!Play.Phases.IsValidIndex(Index))
	{
		// "end" with no phase of that name: the play is finished, and Advance ends it this tick.
		return;
	}

	const FUwhPlayPhase& Phase = Play.Phases[Index];
	if (!Phase.Caption.IsEmpty())
	{
		UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s: %s"), UwhTeamName(Team), *Phase.Caption);
	}
	if (Phase.bPauseOnEnter && !bInOutPaused)
	{
		bInOutPaused = true;
		bOutPauseRequested = true;
		UE_LOG(LogSnorkeler, Log, TEXT("[Play] paused on entering '%s' - Coach.Resume to carry on."), *Phase.Id);
	}
}

/** Score the expectations that are still pending, this advance. */
void UwhPlaybookScoreExpectations(const FUwhPlay& Play, TArray<FUwhExpectResult>& Results, TArray<bool>& Armed,
	float PlayTime, EUwhTeam Team, bool bVerbose, const FUwhPlaybookTick& Tick, const FUwhPlaybookScope& Scope)
{
	if (Results.Num() != Play.Expect.Num()) { return; }

	FUwhPlaybookScope Local = Scope;
	Local.Where = FString::Printf(TEXT("%s expect"), UwhTeamName(Team));
	FUwhPlaybookSensors Sensors(Tick, Local);

	for (int32 i = 0; i < Play.Expect.Num(); ++i)
	{
		FUwhExpectResult& R = Results[i];
		if (R.State != -1) { continue; }
		const FUwhPlayExpect& E = Play.Expect[i];

		// The optional "after" gate: a corridor check only starts looking once its opener is true.
		if (!Armed.IsValidIndex(i)) { continue; }
		if (!Armed[i])
		{
			if (!E.After.IsValid() || !UwhPlaybookEval(*E.After, Sensors, Local)) { continue; }
			Armed[i] = true;
		}

		if (!E.bNever)
		{
			// "by": it has to become true before the deadline.
			if (E.When.IsValid() && UwhPlaybookEval(*E.When, Sensors, Local))
			{
				R.State = 1;
				R.At = PlayTime;
				UwhPlaybookLogExpect(Team, R, TEXT("passed"), bVerbose);
			}
			else if (E.By >= 0.f && PlayTime > E.By)
			{
				R.State = 0;
				R.At = E.By;
				UwhPlaybookLogExpect(Team, R, TEXT("FAILED"), bVerbose);
			}
		}
		else
		{
			// "never": true until the "until" clause lets it off the hook.
			if (E.Until.IsValid() && UwhPlaybookEval(*E.Until, Sensors, Local))
			{
				R.State = 1;
				R.At = PlayTime;
				UwhPlaybookLogExpect(Team, R, TEXT("passed"), bVerbose);
			}
			else if (E.When.IsValid() && UwhPlaybookEval(*E.When, Sensors, Local))
			{
				R.State = 0;
				R.At = PlayTime;
				UwhPlaybookLogExpect(Team, R, TEXT("FAILED"), bVerbose);
			}
		}
	}
}

void UwhPlaybookLogExpect(EUwhTeam Team, const FUwhExpectResult& Result, const TCHAR* Verdict, bool bVerbose)
{
	if (!bVerbose) { return; }
	UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s expect '%s' %s at %.1f s%s%s"),
		UwhTeamName(Team), *Result.Id, Verdict, Result.At,
		Result.Text.IsEmpty() ? TEXT("") : TEXT(" - "), *Result.Text);
}

/** The whistle: decide whatever is still pending and stop scripting the bots. */
void UwhPlaybookFinishPlay(const FUwhPlay& Play, TArray<FUwhExpectResult>& Results, float PlayTime,
	EUwhTeam Team, const FString& PhaseId, bool bVerbose,
	TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FUwhResolvedAction>& Actions,
	TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FString>& LastRuleId)
{
	// A "never" that never happened passed; a "by" that never came true failed.
	for (int32 i = 0; i < Results.Num(); ++i)
	{
		FUwhExpectResult& R = Results[i];
		if (R.State != -1) { continue; }
		const bool bNever = Play.Expect.IsValidIndex(i) && Play.Expect[i].bNever;
		R.State = bNever ? 1 : 0;
		R.At = PlayTime;
		UwhPlaybookLogExpect(Team, R, bNever ? TEXT("passed") : TEXT("FAILED"), bVerbose);
	}

	// Nothing scripted from here: every bot falls back to its normal tree.
	Actions.Reset();
	LastRuleId.Reset();

	int32 Passed = 0;
	for (const FUwhExpectResult& R : Results) { if (R.State > 0) { ++Passed; } }
	UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s '%s' finished at %.1f s in phase %s: %d of %d expectation%s met."),
		UwhTeamName(Team), *Play.Name, PlayTime, *PhaseId,
		Passed, Results.Num(), (Results.Num() == 1) ? TEXT("") : TEXT("s"));
}

// ===========================================================================
// Per-bot actions
// ===========================================================================
/** Resolve every scripted bot's action for this tick, from the current phase's rule lists. */
void UwhPlaybookRebuildActions(const FUwhPlayPhase& Phase, EUwhTeam Team, const FUwhPlaybookTick& Tick,
	const FUwhPlaybookScope& TeamScope, bool bVerbose, float PlayTime, float PassWindowSeconds,
	TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FUwhResolvedAction>& OutActions,
	TMap<TWeakObjectPtr<const ASnorkelerCharacter>, FString>& InOutLastRuleId,
	TWeakObjectPtr<ASnorkelerCharacter>& InOutPendingReceiver, float& InOutPendingReceiverUntil,
	TWeakObjectPtr<ASnorkelerCharacter>& InOutPendingPasser)
{
	// A pass has a receiver by name, so the receiver goes and gets it: last frame's pass_to whose
	// passer no longer holds the puck arms an implicit chase_puck for the named receiver while the
	// puck is loose, for one pass window. Without this a receiver whose rule said "hold" watched the
	// puck slide past (the first headless wall swing), and every play would have to spell out
	// "when the puck moves, chase it" on every receiver.
	if (Tick.Holder == nullptr)
	{
		for (const TPair<TWeakObjectPtr<const ASnorkelerCharacter>, FUwhResolvedAction>& Prev : OutActions)
		{
			// Only a BOT's pass_to is a release; the human's is a HUD cue, which must not arm anybody.
			const ASnorkelerCharacter* PrevBot = Prev.Key.Get();
			if (!PrevBot || !Cast<ASnorkelerAIController>(PrevBot->GetController())) { continue; }
			if (Prev.Value.Verb == EUwhPlayVerb::PassTo && Prev.Value.Receiver.IsValid())
			{
				InOutPendingReceiver = Prev.Value.Receiver;
				InOutPendingReceiverUntil = PlayTime + PassWindowSeconds;
				// The passer is the bot that held that action (the map key).
				InOutPendingPasser = const_cast<ASnorkelerCharacter*>(Prev.Key.Get());
			}
		}
	}
	else
	{
		// Somebody has it again: the pass is over, received or not.
		InOutPendingReceiver = nullptr;
		InOutPendingReceiverUntil = -1.f;
		InOutPendingPasser = nullptr;
	}
	const bool bReceiverArmed = Tick.Holder == nullptr && InOutPendingReceiver.IsValid()
		&& PlayTime <= InOutPendingReceiverUntil;
	if (!bReceiverArmed) { InOutPendingPasser = nullptr; }

	OutActions.Reset();
	const int32 Side = UwhPlaybookTeamIndex(Team);

	for (ASnorkelerCharacter* Bot : Tick.Roster[Side])
	{
		if (!IsValid(Bot) || Bot->bSpectator || Bot->bReferee) { continue; }

		// The HUMAN is resolved too (M2, docs/coach_mode.md "The coach as a player"): its position's
		// rules become the on-screen cue the HUD draws, never control. Nothing executes them - the
		// script hook lives in ASnorkelerAIController::Tick, which a human pawn has no controller
		// for. Its position is the formation's first slot, exactly as UwhPlaybookBuildTick dealt it
		// (ASnorkelerAIController::ComputePositionFor walks the roster in the same order).
		const ASnorkelerAIController* AI = Cast<ASnorkelerAIController>(Bot->GetController());
		FString PosName;
		if (AI)
		{
			PosName = UwhPositionName(AI->GetAssignedPosition());
		}
		else if (const FString* Found = Tick.Positions[Side].FindKey(Bot))
		{
			PosName = *Found;
		}
		if (PosName.IsEmpty()) { continue; }

		// The implicit "the pass is for me, go and get it" chase is a CONTROL decision, so it is for
		// bots only: a human is never steered by the play, and telling them to chase a puck they can
		// see perfectly well would be a cue that says nothing.
		// The passer must not chase its own pass: left on the normal tree it re-took the puck 20 cm
		// from the receiver and shot (the strike play's CB), because the tree's loose-puck claim
		// knows nothing about who the pass was for. It is only the CHASE that is wrong, though - a
		// passer whose own rule says "follow him and swim alongside" is doing what the coach asked,
		// and freezing it instead broke exactly that instruction (strike-231-flick-left's forwards
		// drifted past 3 m apart while RF stood still for the whole flight). So the rules still run,
		// and only a chase - explicit or fallen through to the normal tree - becomes a wait.
		const bool bIsPendingPasser = (AI && bReceiverArmed && Bot == InOutPendingPasser.Get());
		if (AI && bReceiverArmed && Bot == InOutPendingReceiver.Get())
		{
			FUwhResolvedAction Receive;
			Receive.Verb = EUwhPlayVerb::ChasePuck;
			Receive.PhaseId = Phase.Id;
			Receive.RuleId = Phase.Id + TEXT("/receive");
			Receive.Position = PosName;
			const TWeakObjectPtr<const ASnorkelerCharacter> Key(Bot);
			if (bVerbose)
			{
				const FString* Last = InOutLastRuleId.Find(Key);
				if (!Last || *Last != Receive.RuleId)
				{
					UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s %s -> %s (the pass is for me)"),
						UwhTeamName(Team), *PosName, *Receive.RuleId);
				}
			}
			InOutLastRuleId.Add(Key, Receive.RuleId);
			OutActions.Add(Key, MoveTemp(Receive));
			continue;
		}
		const TArray<FUwhPlayRule>* Rules = Phase.Rules.Find(PosName);
		if (!Rules) { Rules = Phase.Rules.Find(TEXT("*")); }
		if (!Rules || Rules->Num() == 0)
		{
			// No rule for this position in this phase: normally the bot just runs its own tree. A
			// passer may not, for the reason above, so it is held instead.
			if (bIsPendingPasser)
			{
				FUwhResolvedAction Passed;
				Passed.Verb = EUwhPlayVerb::Wait;
				Passed.PhaseId = Phase.Id;
				Passed.RuleId = Phase.Id + TEXT("/passed");
				Passed.Position = PosName;
				const TWeakObjectPtr<const ASnorkelerCharacter> PasserKey(Bot);
				InOutLastRuleId.Add(PasserKey, Passed.RuleId);
				OutActions.Add(PasserKey, MoveTemp(Passed));
			}
			continue;
		}

		FUwhPlaybookScope BotScope = TeamScope;
		BotScope.Bot = Bot;
		BotScope.Where = FString::Printf(TEXT("%s %s"), UwhTeamName(Team), *PosName);
		FUwhPlaybookSensors Sensors(Tick, BotScope);

		FUwhResolvedAction Action;
		const bool bPicked = UwhPlaybookPickRule(*Rules, Sensors, BotScope, Tick, Bot, Phase.Id, Action);
		if (!bPicked && !bIsPendingPasser) { continue; }
		// Nothing matched, or what matched was a chase: hold instead of falling through to the tree,
		// which would send the passer after the puck it has just played.
		if (bIsPendingPasser
			&& (!bPicked || Action.Verb == EUwhPlayVerb::ChasePuck || Action.Verb == EUwhPlayVerb::Default))
		{
			Action = FUwhResolvedAction();
			Action.Verb = EUwhPlayVerb::Wait;
			Action.PhaseId = Phase.Id;
			Action.RuleId = Phase.Id + TEXT("/passed");
		}
		// Whose rule list it came from - which may be the "*" list, so it is stamped here where the
		// asking position is known rather than inside the resolver. The HUD labels the human's cue
		// with it ("LW: hold off the far wall").
		Action.Position = PosName;

		const TWeakObjectPtr<const ASnorkelerCharacter> Key(Bot);
		if (bVerbose)
		{
			const FString* Last = InOutLastRuleId.Find(Key);
			if (!Last || *Last != Action.RuleId)
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s %s -> %s (%s)"),
					UwhTeamName(Team), *PosName, *Action.RuleId, UwhPlayVerbName(Action.Verb));
			}
		}
		InOutLastRuleId.Add(Key, Action.RuleId);
		OutActions.Add(Key, MoveTemp(Action));
	}
}

bool UwhPlaybookPickRule(const TArray<FUwhPlayRule>& Rules, UwhExpr::ISensors& Sensors,
	const FUwhPlaybookScope& Scope, const FUwhPlaybookTick& Tick, const ASnorkelerCharacter* Bot,
	const FString& PhaseId, FUwhResolvedAction& Out, const FUwhPlayRule** OutRule)
{
	// Top-down, first match wins: a flattened decision tree with an optional sub-tree per rule.
	for (const FUwhPlayRule& Rule : Rules)
	{
		if (Rule.When.IsValid() && !UwhPlaybookEval(*Rule.When, Sensors, Scope)) { continue; }

		if (Rule.bNested)
		{
			// The sub-tree form. Nothing inside it matching falls through to the next sibling, which
			// is what a coach means by "if I am carrying: ... ; otherwise ...".
			if (UwhPlaybookPickRule(Rule.Nested, Sensors, Scope, Tick, Bot, PhaseId, Out, OutRule)) { return true; }
			continue;
		}

		if (UwhPlaybookResolveAction(Rule, Scope, Tick, Bot, PhaseId, Out))
		{
			if (OutRule) { *OutRule = &Rule; }
			return true;
		}
		// An unresolvable point (a named position nobody plays, say) is not fatal: it is logged once
		// and the next rule gets its turn.
	}
	return false;
}

/** One rule's action with every point resolved to world space for this bot, this tick. */
bool UwhPlaybookResolveAction(const FUwhPlayRule& Rule, const FUwhPlaybookScope& Scope,
	const FUwhPlaybookTick& Tick, const ASnorkelerCharacter* Bot, const FString& PhaseId,
	FUwhResolvedAction& Out)
{
	const FUwhPlayAction& A = Rule.Action;
	const int32 Side = Scope.TeamIndex;

	Out = FUwhResolvedAction();
	Out.Verb = A.Verb;
	Out.PhaseId = PhaseId;
	Out.RuleId = Rule.Id;
	Out.Speed = A.Speed;
	Out.Depth = A.Depth;
	Out.Style = A.Style;
	Out.Kind = A.Kind;
	Out.Contain = A.Contain;
	Out.Lead = A.Lead;
	Out.bRequireClearLane = A.bRequireClearLane;
	Out.bDumpAwayFromThreat = A.bDumpAwayFromThreat;

	const FUwhPlayResolveContext& Ctx = Tick.Resolve[Side];

	if (A.bHasTarget)
	{
		FString Error;
		if (!UwhResolvePlayPoint(A.Target, *Scope.Frame, Ctx, Scope.Points ? *Scope.Points : TMap<FString, FUwhPlayPoint>(),
			Out.Target, &Error))
		{
			UwhPlaybookLogOnce(FString::Printf(TEXT("%s rule %s: %s"), *Scope.Where, *Rule.Id, *Error));
			return false;
		}
		Out.bHasTarget = true;
	}
	if (A.bHasFace)
	{
		FString Error;
		if (UwhResolvePlayPoint(A.Face, *Scope.Frame, Ctx, Scope.Points ? *Scope.Points : TMap<FString, FUwhPlayPoint>(),
			Out.Face, &Error))
		{
			Out.bHasFace = true;
		}
		else
		{
			// A face point is a nicety: losing it costs an aim, not the rule.
			UwhPlaybookLogOnce(FString::Printf(TEXT("%s rule %s (face): %s"), *Scope.Where, *Rule.Id, *Error));
		}
	}

	// pass_to: the teammate at that position, right now.
	if (!A.Receiver.IsEmpty())
	{
		ASnorkelerCharacter* const* Found = Tick.Positions[Side].Find(A.Receiver);
		if (!Found || !IsValid(*Found))
		{
			UwhPlaybookLogOnce(FString::Printf(TEXT("%s rule %s: nobody plays %s, so the pass has no receiver"),
				*Scope.Where, *Rule.Id, *A.Receiver));
			return false;
		}
		Out.Receiver = *Found;
	}

	// screen: "nearest" is the opponent closest to me, otherwise a named opposing position. The
	// point to screen FROM rides in Target (FUwhResolvedAction has one point slot), so the
	// controller reads `Target` as "the thing I am keeping them away from".
	if (!A.ScreenOpponent.IsEmpty())
	{
		ASnorkelerCharacter* Chosen = nullptr;
		if (A.ScreenOpponent.Equals(TEXT("nearest"), ESearchCase::IgnoreCase))
		{
			double Best = TNumericLimits<double>::Max();
			const FVector Me = IsValid(Bot) ? Bot->GetActorLocation() : Tick.PuckLoc;
			for (ASnorkelerCharacter* O : Tick.Roster[1 - Side])
			{
				if (!IsValid(O)) { continue; }
				const double D = UwhPlaybookDist2D(O->GetActorLocation(), Me);
				if (D < Best) { Best = D; Chosen = O; }
			}
		}
		else if (ASnorkelerCharacter* const* Found = Tick.Positions[1 - Side].Find(A.ScreenOpponent))
		{
			Chosen = IsValid(*Found) ? *Found : nullptr;
		}

		if (!Chosen)
		{
			UwhPlaybookLogOnce(FString::Printf(TEXT("%s rule %s: nobody to screen ('%s')"),
				*Scope.Where, *Rule.Id, *A.ScreenOpponent));
			return false;
		}
		Out.ScreenOpponent = Chosen;

		if (!Out.bHasTarget)
		{
			FString Error;
			if (UwhResolvePlayPoint(A.ScreenFrom, *Scope.Frame, Ctx,
				Scope.Points ? *Scope.Points : TMap<FString, FUwhPlayPoint>(), Out.Target, &Error))
			{
				Out.bHasTarget = true;
			}
			else
			{
				UwhPlaybookLogOnce(FString::Printf(TEXT("%s rule %s (screen from): %s"), *Scope.Where, *Rule.Id, *Error));
			}
		}
	}

	return true;
}

// ---------------------------------------------------------------------------
// Setup applied on Start / Restart
// ---------------------------------------------------------------------------
/** The box the pitch frame is built over: the arena kerb when the match uses one, else the CMAS court. */
FBox UwhPlaybookCourtBox(const UWorld* World)
{
	// The COURT, not the arena: u 0 and 1 are the goal lines (X 1250 / 3750 on Standard,
	// 1450 / 3550 on Club), which is what the loader, Python mirror, and docs use.
	if (World)
	{
		if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
		{
			return GM->GetCourtBox();
		}
	}
	return UwhPlaybookDefaultCourt;
}

/** Push the play's breath rule onto every swimmer's UBreathComponent. */
void UwhPlaybookApplyBreathMode(UWorld* World, EUwhBreathMode Mode)
{
	if (!World) { return; }

	int32 Count = 0;
	for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
	{
		ASnorkelerCharacter* C = *It;
		if (!IsValid(C)) { continue; }
		if (UBreathComponent* B = C->GetBreath())
		{
			// 0 Real, 1 Generous, 2 Off - the component multiplies its own capacity / recovery.
			B->SetBreathMode(static_cast<uint8>(Mode));
			++Count;
		}
	}
	UE_LOG(LogSnorkeler, Verbose, TEXT("[Play] breath '%s' pushed to %d swimmer%s."),
		UwhPlaybookBreathModeName(Mode), Count, (Count == 1) ? TEXT("") : TEXT("s"));
}

void UwhPlaybookApplyDemoTuning(UWorld* World, int32 Seed, bool bHasSeed)
{
	if (World)
	{
		for (TActorIterator<ASnorkelerAIController> It(World); It; ++It)
		{
			ASnorkelerAIController* AI = *It;
			if (!IsValid(AI)) { continue; }
			const TWeakObjectPtr<ASnorkelerAIController> Key(AI);
			// Remembered ONCE. A second pass (Start() after a restage) would otherwise record the
			// zero this function wrote and "restore" the match to no steering noise at all.
			if (!GUwhPlaybookRuntime.PrevSteeringNoise.Contains(Key))
			{
				GUwhPlaybookRuntime.PrevSteeringNoise.Add(Key, AI->SteeringNoiseDegrees);
			}
			AI->SteeringNoiseDegrees = 0.f;
		}
	}

	if (bHasSeed)
	{
		// Both generators: the AI's own FRandomStream profiles are seeded off the play name, but
		// anything in the engine that reaches for FMath::Rand / FMath::FRand has to be pinned too.
		FMath::RandInit(Seed);
		FMath::SRandInit(Seed);
		// And the bots' own streams, which otherwise mix in a draw from the global generator and so
		// depend on everything that ran before them in this process. Controllers that already exist
		// were seeded the old way, so they are re-seeded here under the new rule.
		ASnorkelerAIController::SetDeterministicSeed(Seed, World);
	}
}

/** Set each side's formation from its play. The caller re-deals the positions of the sides flagged
    here (RefreshTeamPositions is the subsystem's own). */
void UwhPlaybookApplyFormations(UWorld* World, const FUwhPlay* WhitePlay, const FUwhPlay* BlackPlay,
	bool& bOutRedealWhite, bool& bOutRedealBlack)
{
	bOutRedealWhite = false;
	bOutRedealBlack = false;
	ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
	const FUwhPlay* Plays[2] = { WhitePlay, BlackPlay };

	for (int32 Side = 0; Side < 2; ++Side)
	{
		const EUwhTeam Team = (Side == 0) ? EUwhTeam::White : EUwhTeam::Black;
		const FUwhPlay* Play = Plays[Side];
		if (!Play) { continue; }

		bool bNeedsRedeal = false;
		if (Play->bHasFormation && GM)
		{
			// The same two lines ASnorkelerGameMode::SetFormation runs, without going through its
			// string Exec: the play already parsed the name.
			if (Team == EUwhTeam::White) { GM->WhiteFormation = Play->Formation; }
			else                         { GM->BlackFormation = Play->Formation; }
			UE_LOG(LogSnorkeler, Log, TEXT("[Play] %s plays %s."), UwhTeamName(Team), UwhFormationName(Play->Formation));
			bNeedsRedeal = true;
		}
		// An override changes where the positions sit, so the bots have to re-read their slots.
		if (Play->bHasFormationOverride) { bNeedsRedeal = true; }

		if (Side == 0) { bOutRedealWhite = bNeedsRedeal; }
		else           { bOutRedealBlack = bNeedsRedeal; }
	}
}

}   // namespace (the advance helpers)

// ===========================================================================
// Coach.* console commands
// ===========================================================================
namespace
{
	UUwhPlaybookSubsystem* UwhPlaybookFor(UWorld* World)
	{
		UUwhPlaybookSubsystem* Sub = UUwhPlaybookSubsystem::Get(World);
		if (!Sub)
		{
			UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] no playbook runtime in this world (start the game first)."));
		}
		return Sub;
	}

	EUwhTeam UwhPlaybookTeamArg(const TArray<FString>& Args, int32 Index)
	{
		if (Args.IsValidIndex(Index))
		{
			bool bOk = false;
			const EUwhTeam Team = UwhPlaybookTeamFromString(Args[Index], bOk);
			if (bOk) { return Team; }
			UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] '%s' is not a team - using White."), *Args[Index]);
		}
		return EUwhTeam::White;
	}

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachLoad(
		TEXT("Coach.Load"),
		TEXT("Coach.Load <file-or-name> [White|Black] - load a play from Content/Playbook (or an absolute path)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World);
			if (!Sub) { return; }
			if (Args.Num() < 1)
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] Coach.Load <file-or-name> [White|Black]"));
				return;
			}
			const EUwhTeam Team = UwhPlaybookTeamArg(Args, 1);
			FString Error;
			if (Sub->LoadPlayFromFile(Team, Args[0], Error))
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[Coach] loaded '%s' for %s. Coach.Run to play it."),
					*Args[0], UwhTeamName(Team));
			}
			else
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] load failed: %s"), *Error);
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachUnload(
		TEXT("Coach.Unload"),
		TEXT("Coach.Unload [White|Black] - drop the loaded play (both sides when no team is given)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World);
			if (!Sub) { return; }
			if (Args.Num() < 1) { Sub->UnloadAll(); }
			else { Sub->UnloadPlay(UwhPlaybookTeamArg(Args, 0)); }
			// With nothing loaded the player's own GAME SPEED owns the dilation again (it was held off while a
			// play ran). Not inside UnloadPlay itself: scenario staging unloads and reloads mid-Restart.
			if (!Sub->HasPlay(EUwhTeam::White) && !Sub->HasPlay(EUwhTeam::Black)) { USnorkelerPlayerProfile::ApplyGameSpeed(World); }
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachRun(
		TEXT("Coach.Run"),
		TEXT("Coach.Run - stage the play's setup (if it has one) and start the clock."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World);
			if (!Sub) { return; }
			if (!Sub->HasPlay(EUwhTeam::White) && !Sub->HasPlay(EUwhTeam::Black))
			{
				// Nothing to run: and demo mode must not be armed here, or a mistyped Coach.Run
				// would leave the match on a fixed step with every bot de-noised, with nothing to
				// ever turn it back off.
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] Run: no play is loaded (Coach.Load first)."));
				return;
			}

			// A run is a demonstration, and a demonstration has to be reproducible (docs/coach_mode.md
			// "Demo profile"), so Coach.Run turns demo mode on unless the coach already did.
			Sub->SetDemoMode(true);

			// A play that stages a picture is re-staged first, so Coach.Run twice gives the same run
			// twice - which is what "Coach.Restart is the replay" means.
			bool bWantsStaging = false;
			for (int32 Side = 0; Side < 2 && !bWantsStaging; ++Side)
			{
				const EUwhTeam Team = (Side == 0) ? EUwhTeam::White : EUwhTeam::Black;
				if (const FUwhPlay* Play = Sub->GetPlay(Team)) { bWantsStaging = UwhPlaybookHasSetup(*Play); }
			}

			if (bWantsStaging && !Sub->IsStarted())
			{
				FString Error;
				if (!Sub->Restart(Error))
				{
					UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] Run: %s"), *Error);
				}
				return;
			}
			if (Sub->IsPaused()) { Sub->Resume(); return; }
			Sub->Start();
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachPause(
		TEXT("Coach.Pause"),
		TEXT("Coach.Pause - stop the play clock (the match keeps running)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World)) { Sub->Pause(); }
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachResume(
		TEXT("Coach.Resume"),
		TEXT("Coach.Resume - carry on after Coach.Pause or a pause_on_enter phase."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World)) { Sub->Resume(); }
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachNext(
		TEXT("Coach.Next"),
		TEXT("Coach.Next - fire a \"manual\" transition (one step, even while paused)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World)) { Sub->Step(); }
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachRestart(
		TEXT("Coach.Restart"),
		TEXT("Coach.Restart - re-stage the play's setup and start it again (the replay)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World);
			if (!Sub) { return; }
			FString Error;
			if (!Sub->Restart(Error))
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] Restart: %s"), *Error);
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachValidate(
		TEXT("Coach.Validate"),
		TEXT("Coach.Validate <file-or-name> - parse and check a play without loading it."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] Coach.Validate <file-or-name>"));
				return;
			}
			FString Full = Args[0].TrimStartAndEnd();
			if (FPaths::GetExtension(Full).IsEmpty()) { Full += TEXT(".json"); }
			if (FPaths::IsRelative(Full))
			{
				Full = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Playbook"), Full);
			}
			FString Json;
			if (!FFileHelper::LoadFileToString(Json, *Full))
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] could not read '%s'"), *Full);
				return;
			}
			const FString Errors = UUwhPlaybookSubsystem::ValidateJson(Json);
			if (Errors.IsEmpty())
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[Coach] '%s' is valid."), *Full);
			}
			else
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] '%s': %s"), *Full, *Errors);
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachDumpVocabulary(
		TEXT("Coach.DumpVocabulary"),
		TEXT("Coach.DumpVocabulary - write Saved/Playbook/vocabulary.json (the converter's prompt is built from it)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			const FString Json = FUwhPlayLoader::DumpVocabulary();
			const FString Path = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Playbook"), TEXT("vocabulary.json"));
			if (FFileHelper::SaveStringToFile(Json, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[Coach] vocabulary written to %s"), *Path);
			}
			else
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] could not write %s"), *Path);
			}
		}));

	// ---- M2: presentation ---------------------------------------------------
	/** The player controller that owns the coach camera: the first ASnorkelerPlayerController. */
	ASnorkelerPlayerController* UwhPlaybookCoachPC(UWorld* World)
	{
		if (!World) { return nullptr; }
		if (ASnorkelerPlayerController* First = Cast<ASnorkelerPlayerController>(World->GetFirstPlayerController()))
		{
			return First;
		}
		// -game with an unusual controller order, or a second local player: take the first one there is.
		for (TActorIterator<ASnorkelerPlayerController> It(World); It; ++It)
		{
			if (IsValid(*It)) { return *It; }
		}
		UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] no ASnorkelerPlayerController in this world."));
		return nullptr;
	}

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachCam(
		TEXT("Coach.Cam"),
		TEXT("Coach.Cam overhead|follow|eye [POS]|free|off - the demonstration camera (docs/coach_mode.md)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (Args.Num() < 1)
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] Coach.Cam overhead|follow|eye [POS]|free|off"));
				return;
			}
			ECoachCameraMode Mode = ECoachCameraMode::Overhead;
			if (!ACoachCameraPawn::ModeFromString(Args[0], Mode))
			{
				// "Coach.Cam RW" is what the docs' original spelling (Coach.Cam <POS>) looked like,
				// and it is what a coach types: a bare position means the eye view of that position.
				EUwhPosition AsPosition = EUwhPosition::C;
				if (!UwhPositionFromName(Args[0].TrimStartAndEnd(), AsPosition))
				{
					UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] '%s' is not a camera mode or a position."), *Args[0]);
					return;
				}
				Mode = ECoachCameraMode::Eye;
			}

			ASnorkelerPlayerController* PC = UwhPlaybookCoachPC(World);
			if (!PC) { return; }
			PC->SetCoachCamera(Mode);

			// The eye target: "Coach.Cam eye RW", or the bare "Coach.Cam RW" spelling above.
			if (Mode == ECoachCameraMode::Eye)
			{
				const FString PosArg = Args.IsValidIndex(1) ? Args[1] : Args[0];
				if (ACoachCameraPawn* Cam = PC->GetCoachCamera())
				{
					if (!Cam->SetEyePositionByName(PosArg))
					{
						UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] '%s' is not a position - keeping %s."),
							*PosArg, *Cam->GetEyePositionName());
					}
				}
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachSpeed(
		TEXT("Coach.Speed"),
		TEXT("Coach.Speed <x> - play speed (global time dilation), 0.05 .. 2. 1 is real time."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World);
			if (!Sub) { return; }
			if (Args.Num() < 1)
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[Coach] play speed is %.2fx (Coach.Speed <x>)"), Sub->GetPlaySpeed());
				return;
			}
			Sub->SetPlaySpeed(FCString::Atof(*Args[0]));
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachDemo(
		TEXT("Coach.Demo"),
		TEXT("Coach.Demo 0|1 - the deterministic demo profile (fixed 1/60 step, no steering noise, seeded)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World);
			if (!Sub) { return; }
			if (Args.Num() < 1)
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[Coach] demo mode is %s (Coach.Demo 0|1)"),
					Sub->IsDemoMode() ? TEXT("ON") : TEXT("OFF"));
				return;
			}
			Sub->SetDemoMode(Args[0].ToBool());
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachFollow(
		TEXT("Coach.Follow"),
		TEXT("Coach.Follow 0|1 - pin the coach camera to the puck (F does the same in game)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			ASnorkelerPlayerController* PC = UwhPlaybookCoachPC(World);
			ACoachCameraPawn* Cam = PC ? PC->GetCoachCamera() : nullptr;
			if (!Cam)
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] there is no coach camera yet (Coach.Cam overhead)."));
				return;
			}
			const bool bOn = (Args.Num() < 1) ? !Cam->IsFollowPuck() : Args[0].ToBool();
			Cam->SetFollowPuck(bOn);
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachZoom(
		TEXT("Coach.Zoom"),
		TEXT("Coach.Zoom <cm> - overhead height above the water plane (300 .. 2500)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			ASnorkelerPlayerController* PC = UwhPlaybookCoachPC(World);
			ACoachCameraPawn* Cam = PC ? PC->GetCoachCamera() : nullptr;
			if (!Cam)
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] there is no coach camera yet (Coach.Cam overhead)."));
				return;
			}
			if (Args.Num() < 1)
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[Coach] overhead height is %.0f cm (Coach.Zoom <cm>)"),
					Cam->GetOverheadHeight());
				return;
			}
			Cam->SetOverheadHeight(FCString::Atof(*Args[0]));
			UE_LOG(LogSnorkeler, Log, TEXT("[Coach] overhead height %.0f cm"), Cam->GetOverheadHeight());
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachGhost(
		TEXT("Coach.Ghost"),
		TEXT("Coach.Ghost [White|Black] - log the first phase's intent per position (the whiteboard picture)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			const UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World);
			if (!Sub) { return; }
			const EUwhTeam Team = UwhPlaybookTeamArg(Args, 0);
			TArray<FUwhGhostLine> Lines;
			if (!Sub->GetGhostPreview(Team, Lines))
			{
				UE_LOG(LogSnorkeler, Warning, TEXT("[Coach] no play is loaded for %s."), UwhTeamName(Team));
				return;
			}
			if (Lines.Num() == 0)
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[Coach] %s: nothing to draw (a formation-only play, or every rule is 'default')."),
					UwhTeamName(Team));
				return;
			}
			for (const FUwhGhostLine& Line : Lines)
			{
				if (Line.bHasTo)
				{
					UE_LOG(LogSnorkeler, Log, TEXT("[Coach] %s  (%.0f, %.0f) -> (%.0f, %.0f)"),
						*Line.Label, Line.From.X, Line.From.Y, Line.To.X, Line.To.Y);
				}
				else
				{
					UE_LOG(LogSnorkeler, Log, TEXT("[Coach] %s  (%.0f, %.0f)"), *Line.Label, Line.From.X, Line.From.Y);
				}
			}
		}));

	FAutoConsoleCommandWithWorldAndArgs GUwhCoachStatus(
		TEXT("Coach.Status"),
		TEXT("Coach.Status - log the runtime's status JSON (phases, clocks, expectations)."),
		FConsoleCommandWithWorldAndArgsDelegate::CreateLambda([](const TArray<FString>& Args, UWorld* World)
		{
			if (const UUwhPlaybookSubsystem* Sub = UwhPlaybookFor(World))
			{
				UE_LOG(LogSnorkeler, Log, TEXT("[Coach] %s"), *Sub->GetStatusJson());
			}
		}));
}

// ===========================================================================
// UUwhPlaybookLibrary - the reflected wrappers (claude_playbook.py)
// ===========================================================================
namespace
{
	UWorld* UwhPlaybookWorldOf(UObject* WorldContextObject)
	{
		return GEngine ? GEngine->GetWorldFromContextObject(WorldContextObject, EGetWorldErrorMode::LogAndReturnNull) : nullptr;
	}

	UUwhPlaybookSubsystem* UwhPlaybookSubsystemOf(UObject* WorldContextObject)
	{
		return UUwhPlaybookSubsystem::Get(UwhPlaybookWorldOf(WorldContextObject));
	}
}

FString UUwhPlaybookLibrary::LoadPlay(UObject* WorldContextObject, const FString& Team, const FString& Json)
{
	UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject);
	if (!Sub) { return TEXT("no playbook runtime in this world"); }

	bool bOk = false;
	const EUwhTeam Side = UwhPlaybookTeamFromString(Team, bOk);
	FString Error;
	Sub->LoadPlay(Side, Json, Error);
	return Error;
}

FString UUwhPlaybookLibrary::LoadPlayFile(UObject* WorldContextObject, const FString& Team, const FString& Path)
{
	UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject);
	if (!Sub) { return TEXT("no playbook runtime in this world"); }

	bool bOk = false;
	const EUwhTeam Side = UwhPlaybookTeamFromString(Team, bOk);
	FString Error;
	Sub->LoadPlayFromFile(Side, Path, Error);
	return Error;
}

void UUwhPlaybookLibrary::UnloadPlays(UObject* WorldContextObject)
{
	if (UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject))
	{
		Sub->UnloadAll();
		// Same as Coach.Unload: the player's GAME SPEED applies again once no play is loaded.
		USnorkelerPlayerProfile::ApplyGameSpeed(WorldContextObject);
	}
}

void UUwhPlaybookLibrary::StartPlays(UObject* WorldContextObject)
{
	if (UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject)) { Sub->Start(); }
}

void UUwhPlaybookLibrary::PausePlays(UObject* WorldContextObject, bool bPause)
{
	UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject);
	if (!Sub) { return; }
	if (bPause) { Sub->Pause(); }
	else        { Sub->Resume(); }
}

void UUwhPlaybookLibrary::StepPlays(UObject* WorldContextObject)
{
	if (UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject)) { Sub->Step(); }
}

FString UUwhPlaybookLibrary::RestartPlays(UObject* WorldContextObject)
{
	UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject);
	if (!Sub) { return TEXT("no playbook runtime in this world"); }
	FString Error;
	Sub->Restart(Error);
	return Error;
}

FString UUwhPlaybookLibrary::GetPlaybookStatusJson(UObject* WorldContextObject)
{
	const UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject);
	return Sub ? Sub->GetStatusJson() : FString(TEXT("{\"loaded\":{\"white\":false,\"black\":false},\"started\":false,\"paused\":false}"));
}

FString UUwhPlaybookLibrary::ValidatePlay(const FString& Json)
{
	return UUwhPlaybookSubsystem::ValidateJson(Json);
}

FString UUwhPlaybookLibrary::DumpVocabulary()
{
	return FUwhPlayLoader::DumpVocabulary();
}

FString UUwhPlaybookLibrary::PlayToRunSpec(const FString& Json, const FString& Team, const FString& RunName, const FString& Court)
{
	FUwhPlay Play;
	TArray<FString> Errors;
	if (!FUwhPlayLoader::Load(Json, Play, Errors))
	{
		const FString Joined = FString::Join(Errors, TEXT("; ")).ReplaceCharWithEscapedChar();
		return FString::Printf(TEXT("{\"error\":\"%s\"}"), *Joined);
	}

	bool bOk = false;
	const EUwhTeam Side = UwhPlaybookTeamFromString(Team, bOk);
	const UwhCourt::ECourtSize CourtSize = Court.TrimStartAndEnd().Equals(TEXT("club"), ESearchCase::IgnoreCase)
		? UwhCourt::ECourtSize::Club : UwhCourt::ECourtSize::Standard;
	const UwhCourt::CourtGeometry Geom = UwhCourt::MakeCourtGeometry(CourtSize);
	const FBox CourtBox(
		FVector(Geom.court.min.x, Geom.court.min.y, Geom.court.min.z),
		FVector(Geom.court.max.x, Geom.court.max.y, Geom.court.max.z));
	const FString Name = RunName.IsEmpty() ? FString(TEXT("coach")) : RunName;
	TSharedPtr<FJsonObject> Spec = FUwhPlayLoader::BuildRunSpec(Play, Side, CourtBox, nullptr, Name);
	if (!Spec.IsValid()) { return TEXT("{\"error\":\"the play's setup could not be turned into a run spec\"}"); }

	FString Out;
	TSharedRef<FUwhPlaybookJsonWriter> Writer = FUwhPlaybookJsonWriterFactory::Create(&Out);
	FJsonSerializer::Serialize(Spec.ToSharedRef(), Writer);
	return Out;
}

// ---- M2: presentation (docs/coach_mode.md "Part 2") ------------------------
FString UUwhPlaybookLibrary::SetCoachCamera(UObject* WorldContextObject, const FString& Mode, const FString& Position)
{
	UWorld* World = UwhPlaybookWorldOf(WorldContextObject);
	if (!World) { return TEXT("no world"); }

	ECoachCameraMode Wanted = ECoachCameraMode::Overhead;
	if (!ACoachCameraPawn::ModeFromString(Mode, Wanted))
	{
		return FString::Printf(TEXT("'%s' is not a camera mode (overhead / follow / eye / free / off)"), *Mode);
	}

	ASnorkelerPlayerController* PC = UwhPlaybookCoachPC(World);
	if (!PC) { return TEXT("no ASnorkelerPlayerController in this world"); }

	PC->SetCoachCamera(Wanted);

	if (!Position.TrimStartAndEnd().IsEmpty())
	{
		ACoachCameraPawn* Cam = PC->GetCoachCamera();
		if (!Cam || !Cam->SetEyePositionByName(Position))
		{
			return FString::Printf(TEXT("'%s' is not a position"), *Position);
		}
	}
	return FString();
}

void UUwhPlaybookLibrary::SetPlaySpeed(UObject* WorldContextObject, float Speed)
{
	if (UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject)) { Sub->SetPlaySpeed(Speed); }
}

void UUwhPlaybookLibrary::SetDemoMode(UObject* WorldContextObject, bool bOn)
{
	if (UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject)) { Sub->SetDemoMode(bOn); }
}

FString UUwhPlaybookLibrary::GetGhostPreviewJson(UObject* WorldContextObject, const FString& Team)
{
	bool bOk = false;
	const EUwhTeam Side = UwhPlaybookTeamFromString(Team, bOk);

	FString Out;
	TSharedRef<FUwhPlaybookJsonWriter> Writer = FUwhPlaybookJsonWriterFactory::Create(&Out);
	Writer->WriteObjectStart();
	Writer->WriteValue(TEXT("team"), UwhTeamName(Side));

	TArray<FUwhGhostLine> Lines;
	const UUwhPlaybookSubsystem* Sub = UwhPlaybookSubsystemOf(WorldContextObject);
	const bool bHasPlay = Sub && Sub->GetGhostPreview(Side, Lines);
	Writer->WriteValue(TEXT("loaded"), bHasPlay);

	Writer->WriteArrayStart(TEXT("lines"));
	for (const FUwhGhostLine& Line : Lines)
	{
		Writer->WriteObjectStart();
		Writer->WriteValue(TEXT("position"), Line.Position);
		Writer->WriteValue(TEXT("verb"), UwhPlayVerbName(Line.Verb));
		Writer->WriteValue(TEXT("label"), Line.Label);
		Writer->WriteArrayStart(TEXT("from"));
		Writer->WriteValue(Line.From.X);
		Writer->WriteValue(Line.From.Y);
		Writer->WriteValue(Line.From.Z);
		Writer->WriteArrayEnd();
		if (Line.bHasTo)
		{
			Writer->WriteArrayStart(TEXT("to"));
			Writer->WriteValue(Line.To.X);
			Writer->WriteValue(Line.To.Y);
			Writer->WriteValue(Line.To.Z);
			Writer->WriteArrayEnd();
		}
		else
		{
			Writer->WriteNull(TEXT("to"));
		}
		Writer->WriteObjectEnd();
	}
	Writer->WriteArrayEnd();
	Writer->WriteObjectEnd();
	Writer->Close();
	return Out;
}
