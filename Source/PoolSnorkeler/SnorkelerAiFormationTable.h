// Underwater Hockey - the built-in AI formation slot tables (docs/ai_tactics.md "The tables").
//
// These three types used to live in the anonymous namespace at the top of SnorkelerAIController.cpp.
// They moved out here so the coach-mode playbook can read exactly the rows the AI reads
// (UUwhPlaybookSubsystem::GetPositionSlots lays a play's formation override on top of them), instead
// of a second copy of the numbers drifting out of step with the first.
//
// The table DATA is still file-static in SnorkelerAIController.cpp - nothing else has any business
// editing it - and only the two lookups below are linkable from another translation unit. They are
// deliberately NOT in an anonymous namespace there, for the same reason: UBT unity-builds the module
// and merges every file's anonymous namespace, so the names stay distinctive (see the note in
// SnorkelerHUD.cpp) and the definitions stay external.
#pragma once

#include "CoreMinimal.h"
#include "UwhTypes.h"

/**
 * One slot, in the PLAY FRAME:
 *   Ahead - centimetres along A, the unit attack direction (+ = toward the goal we attack);
 *   Side  - centimetres along S, the unit vector from the puck toward the side wall it is NEAREST
 *           ("the strong side"), so + is the wall side and - is the open water.
 */
struct FSnorkelerAiSlotXY
{
	float Ahead = 0.f;
	float Side = 0.f;
};

/** One position's row: where it stands in each of the three possession modes, plus its flags. */
struct FSnorkelerAiPositionDef
{
	EUwhPosition Position = EUwhPosition::LF;
	EUwhPositionClass Class = EUwhPositionClass::Forward;
	/** Loose puck / a teammate carries / an opponent carries. */
	FSnorkelerAiSlotXY Loose;
	FSnorkelerAiSlotXY TeamCarries;
	FSnorkelerAiSlotXY OpponentCarries;
	/** Play-side player that alternates its breathing with the other cycling position, so one of
	    them is always down (the wiki's "the right and centre backs cycle behind each other"). */
	bool bStrongSideCycles = false;
	/** The deepest man: initiates deep swings and is the preferred deep-swing receiver. */
	bool bDeepSwingStarter = false;
	/** Sits off the wall in the open water as the lateral-swing receiver. */
	bool bSwingReceiver = false;
};

/** One formation: its six rows, declared in formation order (offensive-leaning players first). */
struct FSnorkelerAiFormationDef
{
	EUwhFormation Formation = EUwhFormation::F_3_3;
	int32 Count = 0;
	FSnorkelerAiPositionDef Positions[6];
};

/** The table for one formation. Never null: falls back on 3-3. */
const FSnorkelerAiFormationDef& SnorkelerAiGetFormation(EUwhFormation Formation);
/** One position's entry inside a formation, or null if that formation does not field it. */
const FSnorkelerAiPositionDef* SnorkelerAiFindPosition(EUwhFormation Formation, EUwhPosition Position);
