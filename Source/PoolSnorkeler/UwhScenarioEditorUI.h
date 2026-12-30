// Underwater Hockey - in-game Scenario Editor UI, court drag-and-drop (mouse & touch),
// safe Saved/Playbook/ I/O, and BuildRunSpec export.
// Plain C++ helper owned by ASnorkelerPlayerController (no new UCLASS needed).
#pragma once

#include "CoreMinimal.h"
#include "InputCoreTypes.h"
#include "UwhScenarioEditor.h"
#include "UwhTypes.h"

class ASnorkelerPlayerController;
class UCanvas;
class UFont;

namespace UwhEditorBtn
{
	constexpr int32 Back = 1;
	constexpr int32 Undo = 2;
	constexpr int32 AddWhite = 3;
	constexpr int32 AddBlack = 4;
	constexpr int32 ExportSpec = 5;
	constexpr int32 Save = 6;
	constexpr int32 TryIt = 7;

	constexpr int32 AttackTeam = 20;
	constexpr int32 Formation = 21;
	constexpr int32 Opponents = 22;
	constexpr int32 Breath = 23;
	constexpr int32 Referees = 24;
	constexpr int32 Length = 25;

	constexpr int32 SwimmerPos = 40;
	constexpr int32 SwimmerDepth = 41;
	constexpr int32 SwimmerPuck = 42;
	constexpr int32 SwimmerRemove = 43;
	constexpr int32 SwimmerDone = 44;

	constexpr int32 JobNormal = 50;
	constexpr int32 JobHold = 51;
	constexpr int32 JobGoTo = 52;
	constexpr int32 JobChase = 53;
	constexpr int32 JobCarry = 54;
	constexpr int32 JobPass = 55;
	constexpr int32 JobTapPoint = 56;
	constexpr int32 JobPassTarget = 57;

	constexpr int32 SaveConfirm = 70;
	constexpr int32 SaveCancel = 71;
	constexpr int32 SaveBackspace = 72;
	constexpr int32 SaveClear = 73;
	constexpr int32 SaveKeyFirst = 100;

	constexpr int32 UnsavedLeave = 80;
	constexpr int32 UnsavedCancel = 81;
}

struct FUwhEditorButton
{
	int32 Id = 0;
	/** Hit-test rectangle in full-viewport pixels (the same space touches and mouse arrive in). */
	FBox2D Rect = FBox2D(ForceInit);
	FString Label;
	FLinearColor Fill = FLinearColor(0.06f, 0.13f, 0.20f, 0.90f);
	FLinearColor Border = FLinearColor(0.28f, 0.56f, 0.72f, 0.85f);
	FLinearColor TextColor = FLinearColor(0.95f, 0.98f, 1.f, 1.f);
	bool bActive = false;
	bool bDisabled = false;
};

class FUwhScenarioEditorUI
{
public:
	/** Folder for user-authored plays (works in packaged phone builds; Content/Playbook is read-only). */
	static FString GetOwnPlaybookDir();
	/** Folder for exported sim-harness run specs (disjoint from user plays so *-spec plays are never hidden). */
	static FString GetRunSpecDir();
	/** Folder for shipped read-only plays. */
	static FString GetShippedPlaybookDir();
	/** Count valid own play files currently stored under Saved/Playbook/. */
	static int32 CountOwnPlayFiles();
	/** Safe atomic write (write .tmp then rename) inside the given playbook folder. */
	static bool WriteFileAtomicInDir(const FString& Dir, const FString& SafeFilename, const FString& Content, FString& OutFullPath, FString& OutError);
	/** Safe atomic write (write .tmp then rename) inside Saved/Playbook/. Never writes outside it. */
	static bool WriteOwnFileAtomic(const FString& SafeFilename, const FString& Content, FString& OutFullPath, FString& OutError);
	/** Delete an own play inside Saved/Playbook/ only. Validates filename strictly. */
	static bool DeleteOwnPlayFile(const FString& Filename, FString& OutError);
	/** Delete an exported run spec inside Saved/Playbook/specs/ only. Validates filename strictly. */
	static bool DeleteRunSpecFile(const FString& Filename, FString& OutError);

	// ---- Session lifecycle --------------------------------------------------
	void OpenNew(ASnorkelerPlayerController* PC);
	bool OpenExisting(ASnorkelerPlayerController* PC, const FString& FullPath, bool bIsShipped, const FString& Filename, FString& OutError);
	/** Re-enter the editor after TRY IT or from CONTINUE DRAFT, keeping the exact same layout & undo stack. */
	void ResumeFromTryIt(ASnorkelerPlayerController* PC);
	void Close(ASnorkelerPlayerController* PC);

	bool IsOpen() const { return bOpen; }
	/** True when an unsaved editor draft exists (e.g. after TRY IT -> MENU -> END GAME). */
	bool HasUnsavedDraft() const { return bHasDraft && Editor.HasUnsavedChanges(); }
	bool IsSaveDialogOpen() const { return bSaveDialogOpen; }
	bool IsUnsavedDialogOpen() const { return bUnsavedDialogOpen; }
	UwhScenario::Editor& Model() { return Editor; }
	const UwhScenario::Editor& Model() const { return Editor; }

	// ---- Actions callable from UI & SmokeTest -------------------------------
	bool TryIt(ASnorkelerPlayerController* PC, FString& OutError);
	bool SaveCurrentWithName(const FString& RawName, FString& OutSavedPath, FString& OutError);
	bool ExportCurrentRunSpec(ASnorkelerPlayerController* PC, FString& OutSpecPath, FString& OutError);
	void OpenSaveDialog();
	void CloseSaveDialog() { bSaveDialogOpen = false; }
	void RequestLeave(ASnorkelerPlayerController* PC);
	void SetStatusMessage(const FString& Msg, bool bIsError = false);

	// ---- Input (mouse, touch, keyboard) -------------------------------------
	/** PointerId: -1 for mouse, >= 0 for ETouchIndex finger index. Only one finger owns a drag. */
	bool HandlePointerDown(ASnorkelerPlayerController* PC, FVector2D ScreenPos, bool bFromTouch, int32 PointerId = -1);
	bool HandlePointerMove(ASnorkelerPlayerController* PC, FVector2D ScreenPos, int32 PointerId = -1);
	bool HandlePointerUp(ASnorkelerPlayerController* PC, FVector2D ScreenPos, int32 PointerId = -1);
	/** Cancel any in-progress drag (e.g. focus loss, phone call, ReleaseAllTouches). */
	void CancelDrag();
	bool HandleKey(ASnorkelerPlayerController* PC, FKey Key, EInputEvent Event);

	// ---- Rendering (called from ASnorkelerHUD::DrawHUD) ---------------------
	/** SafeLeft/Top/Right/Bottom and ViewportFullX/Y are in full-viewport pixels; CanvasOrigin is subtracted when drawing. */
	void Draw(ASnorkelerPlayerController* PC, UCanvas* Canvas, UFont* Font,
		FVector2D CanvasOrigin, float ViewportFullX, float ViewportFullY,
		float PointPx, float SafeLeft, float SafeTop, float SafeRight, float SafeBottom);

	/** Smallest drawn button height in points (for smoke-test >= 44 pt verification). */
	float GetLastMinButtonHeightPt() const { return LastMinButtonHeightPt; }
	/** True if a swimmer/puck is currently being dragged. */
	bool IsDragging() const { return DragTargetId != 0; }
	int32 GetDragPointerId() const { return DragPointerId; }
	void SetTypingNameForTest(const FString& Name) { SaveNameInput = Name; }
	/** Query a laid-out button's center in full-viewport pixels (for real-input smoke tests). */
	bool GetButtonCenter(int32 ButtonId, FVector2D& OutViewportPos) const;
	/** Project court (u,v) to full-viewport pixels (for real-input smoke tests). */
	bool ProjectCourtUV(ASnorkelerPlayerController* PC, double U, double V, FVector2D& OutViewportPos) const;
	/** The free area between the top bar and the two-row bottom panel in full-viewport pixels. */
	FBox2D GetFreeCourtRect() const { return LastFreeCourtRect; }

private:
	FBox GetCourtBox(ASnorkelerPlayerController* PC) const;
	bool ScreenToCourtUV(ASnorkelerPlayerController* PC, FVector2D ScreenPos, double& OutU, double& OutV) const;
	bool CourtUVToScreen(ASnorkelerPlayerController* PC, double U, double V, FVector2D& OutScreen) const;
	void SetupOverheadEditorCamera(ASnorkelerPlayerController* PC);
	void UpdateEditorCameraFit(ASnorkelerPlayerController* PC, float ViewportFullX, float ViewportFullY,
		float PointPx, float SafeLeft, float SafeTop, float SafeRight, float SafeBottom);
	void RestoreCoachCameraFromEditor(ASnorkelerPlayerController* PC);
	bool ShouldShowTouchKeyboard(ASnorkelerPlayerController* PC) const;
	void RebuildButtons(ASnorkelerPlayerController* PC, float ViewportFullX, float ViewportFullY,
		float PointPx, float SafeLeft, float SafeTop, float SafeRight, float SafeBottom);
	void ExecuteButton(ASnorkelerPlayerController* PC, int32 ButtonId);
	FString SuggestSaveName() const;
	void DrawButton(UCanvas* Canvas, UFont* Font, const FUwhEditorButton& Btn, float PointPx) const;
	void DrawCourtOverlay(ASnorkelerPlayerController* PC, UCanvas* Canvas, UFont* Font, float PointPx) const;
	void DrawSaveDialog(ASnorkelerPlayerController* PC, UCanvas* Canvas, UFont* Font,
		float ViewportFullX, float ViewportFullY,
		float PointPx, float SafeLeft, float SafeTop, float SafeRight, float SafeBottom);
	void DrawUnsavedDialog(UCanvas* Canvas, UFont* Font, float ViewportFullX, float ViewportFullY, float PointPx);
	void DrawDashedLine(UCanvas* Canvas, FVector2D A, FVector2D B, FLinearColor Color, float Thickness, float Dash, float Gap) const;
	void DrawCircle(UCanvas* Canvas, FVector2D Center, float Radius, FLinearColor Fill, FLinearColor Border, float BorderThick, bool bDashedBorder = false) const;

	UwhScenario::Editor Editor;
	bool bOpen = false;
	bool bHasDraft = false;
	bool bSaveDialogOpen = false;
	bool bUnsavedDialogOpen = false;
	bool bPickingGoToTarget = false;
	bool bLastInputWasTouch = false;

	// Drag state: 0 = none, -2 = puck, > 0 = swimmer id.
	int32 DragTargetId = 0;
	int32 DragPointerId = INDEX_NONE;

	// Save dialog state.
	FString SaveNameInput;

	// Transient status banner.
	FString StatusMessage;
	bool bStatusIsError = false;
	double StatusExpireTime = 0.0;

	// Layout cache (in full-viewport pixels) for hit-testing & drawing.
	TArray<FUwhEditorButton> Buttons;
	FVector2D LastCanvasOrigin = FVector2D::ZeroVector;
	FBox2D LastFreeCourtRect = FBox2D(ForceInit);
	float LastPointPx = 1.f;
	float LastMinButtonHeightPt = 44.f;
};
