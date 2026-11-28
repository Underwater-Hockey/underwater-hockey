// Underwater Hockey - headless simulation harness: scenario setup, the sample-row writer and the batch
// runner that drives a `-game -nullrhi` process from a batch spec. Design contract (spec / row /
// output formats, shared with the Python side): docs/sim_harness.md.
#pragma once

#include "CoreMinimal.h"
#include "Containers/Ticker.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "SimHarness.generated.h"

class UWorld;

/**
 * Scenario setup + sampler, static so editor Python can call them in PIE
 * (`unreal.SimScenarioLibrary.setup_scenario(world_context_actor, json)`) and the headless
 * subsystem below can call the same code - one scenario builder and one sampler, so rendered and
 * headless runs measure exactly the same thing.
 */
UCLASS()
class POOLSNORKELER_API USimScenarioLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/** Build one scenario in the world of WorldContextObject from a run spec (docs/sim_harness.md
	    "Run spec"). Setup order: bSpawnOpponent off, RemoveAllBots, formations, seed, human, referees
	    ("referees", default 3; respawned only when the count changes), SpawnBot per entry, ResetMatch
	    (phase Ready), every breath to 1, puck, place, carrier, every AI ResetAiState, the coach-mode
	    play block ("plays" / "opponents" / "breath" / "opponent_start", docs/coach_mode.md), then -
	    unless the spec is a plain line-up ("kickoff" defaults to false when place / carrier / puck are
	    given) - the buzzer, so a staged scenario is live at once; the play clock is started at the
	    buzzer. False (with OutError filled in) on a malformed spec, a missing game mode or a failed
	    spawn; the world may then be half set up. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Sim", meta = (WorldContext = "WorldContextObject"))
	static bool SetupScenario(UObject* WorldContextObject, const FString& SpecJson, FString& OutError);

	/** One sample row (docs/sim_harness.md "Sample row") as condensed JSON: the puck, its carrier,
	    the score and every non-spectator swimmer that has a breath component, at run time T. Same
	    fields and rounding as claude_experiments._row. */
	UFUNCTION(BlueprintCallable, Category = "UWH|Sim", meta = (WorldContext = "WorldContextObject"))
	static FString SampleRowJson(UObject* WorldContextObject, float T);

	/** Batch progress of the headless process as JSON: {"active", "phase" (idle / waiting / warmup /
	    running / done / error), "batch", "total", "done", "current", "run_t", "wall_seconds",
	    "sim_seconds", "error"}. "active" is false in an ordinary editor session. */
	UFUNCTION(BlueprintPure, Category = "UWH|Sim")
	static FString GetHarnessStatusJson();

	// ---- C++ entry points (not reflected) -----------------------------------
	/** SetupScenario on an already-parsed spec. OutBotsEcho (optional) receives one
	    {"team", "y", "skills"} object per bot in spawn order, with the skills actually used
	    (random ones included), for the run file's "bots" field. */
	static bool SetupScenarioFromObject(UWorld* World, const TSharedRef<FJsonObject>& Spec, FString& OutError,
		TArray<TSharedPtr<FJsonValue>>* OutBotsEcho);
};

/** Where the batch runner is. Plain C++ (not a UENUM): it is never reflected. */
enum class ESimHarnessPhase : uint8
{
	Inactive,
	WaitingForWorld,
	Warmup,
	BetweenRuns,
	Running,
	Finished,
	/** -SimServe: the batch is done but the process stays up, polling a directory for more work. */
	Serving
};

/** One finished run, for done.json. Plain C++, not reflected. */
struct FSimHarnessRunSummary
{
	FString Name;
	double SimSeconds = 0.0;
	double WallSeconds = 0.0;
	int32 RowCount = 0;
	/** Coach-mode expectations scored in that run (0 / 0 when no play was loaded). */
	int32 ExpectPass = 0;
	int32 ExpectTotal = 0;
	/** Why this run produced no rows, when it could not even be staged (empty = it ran). */
	FString Error;
};

/**
 * The batch runner. Inert unless the command line carries `-SimSpec=<path to batch json>`; then it
 * pins the engine to a fixed time step of 1/hz s per tick (no sleeping, no throttling - with
 * `-nullrhi` nothing is drawn, so the sim runs as fast as the CPU allows), waits for the game world,
 * the game mode and the pool, and works through the batch's runs from a core-ticker delegate:
 * SetupScenario, sample every 1/sample_hz s of WORLD time for `seconds` s, write
 * `<out>/<run name>.json` + `<out>/progress.json`, next run; after the last one `<out>/done.json`
 * and FPlatformMisc::RequestExit. A spec error writes done.json with "ok": false and exits.
 *
 * `-SimServe=<dir>` keeps the process alive instead of exiting (and works with no `-SimSpec=` at
 * all): every 0.5 s of WALL time the directory is polled for `*.spec.json` batch specs, each is run
 * exactly like the command-line batch and then renamed `*.spec.done`; a file called `stop` ends the
 * process. One warm process then verifies a coach play in a couple of seconds instead of the ~55 s
 * a fresh boot costs (docs/coach_mode.md "The sim harness").
 */
UCLASS()
class POOLSNORKELER_API USimHarnessSubsystem : public UGameInstanceSubsystem
{
	GENERATED_BODY()

public:
	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

private:
	/** Core-ticker callback (FTSTicker): runs once per engine frame, between world ticks. */
	bool TickHarness(float DeltaTime);
	/** Read a batch spec file into BatchName / OutDir / Hz / SampleHz / WarmupSeconds / Runs and reset
	    the per-batch counters. `DefaultOutDir` is where the runs land when the spec has no "out"
	    (empty = `<spec dir>/<batch name>`). False with a message when it cannot be read or has no runs. */
	bool LoadBatchSpec(const FString& Path, const FString& DefaultOutDir, FString& OutError);
	/** Serve mode: poll ServeDir for `stop` and `*.spec.json` (see the class comment). */
	void TickServe();
	/** Set up run RunIndex; on the last one finishes the batch instead. */
	void StartNextRun(UWorld* World);
	/** Write the current run's file and progress.json; advance RunIndex. */
	void FinishRun(UWorld* World, double SimSeconds);
	/** Write done.json (ok / error), then exit the process - or, in serve mode, mark the spec done
	    and go back to polling for the next one. */
	void FinishBatch(bool bOk, const FString& Error);
	/** progress.json: {"batch", "total", "done", "current", "wall_seconds", "sim_seconds"}. */
	void WriteProgress() const;
	/** Mirror the state into the status GetHarnessStatusJson reports. */
	void PublishStatus(const TCHAR* InPhase, const FString& Error = FString()) const;

	FTSTicker::FDelegateHandle TickerHandle;
	ESimHarnessPhase Phase = ESimHarnessPhase::Inactive;

	// ---- serve mode (-SimServe=<dir>) -------------------------------------
	/** Directory polled for work; empty = the process exits after its batch, as it always did. */
	FString ServeDir;
	/** The `*.spec.json` currently being run, renamed to `*.spec.done` when its batch finishes. */
	FString ServePendingSpec;
	/** Next wall-clock time (FPlatformTime::Seconds) the directory is looked at. */
	double NextServePoll = 0.0;

	// ---- batch ------------------------------------------------------------
	FString SpecPath;
	FString BatchName;
	FString OutDir;
	double Hz = 30.0;
	double SampleHz = 10.0;
	double WarmupSeconds = 1.0;
	/** "step_jitter": each tick's step is 1/Hz x (1 +/- this, uniform), so a batch can stand in for a
	    phone's uneven frame clock (coach mode in the app runs on real frame time, not a fixed step).
	    0 = the exact fixed step. Drawn from its own stream, so the game's random numbers are untouched. */
	double StepJitter = 0.0;
	FRandomStream StepJitterRng;
	TArray<TSharedPtr<FJsonValue>> Runs;
	double WarmupEndT = 0.0;
	double BatchWallStart = 0.0;
	/** Totals over the runs completed so far. */
	double TotalWallSeconds = 0.0;
	double TotalSimSeconds = 0.0;

	// ---- current run ------------------------------------------------------
	int32 RunIndex = 0;
	FString RunName;
	TSharedPtr<FJsonObject> RunSpec;
	double RunSeconds = 60.0;
	/** "stop_score": end the run as soon as either side has this many goals (0 = play out RunSeconds). */
	int32 RunStopScore = 0;
	double RunT0 = 0.0;
	double RunWallStart = 0.0;
	double NextSampleT = 0.0;
	/** Rows as the strings SampleRowJson returned; joined with commas when the file is written. */
	TArray<FString> Rows;
	/** "bots" echo for the run file, filled by SetupScenarioFromObject. */
	TArray<TSharedPtr<FJsonValue>> BotsEcho;

	/** One summary per finished run, for done.json. */
	TArray<FSimHarnessRunSummary> Summaries;
};
