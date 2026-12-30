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

struct FUwhEditorButton
{
	int32 Id = 0;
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
	/** Re-enter the editor after TRY IT, keeping the exact same layout & undo stack. */
	void ResumeFromTryIt(ASnorkelerPlayerController* PC);
	void Close(ASnorkelerPlayerController* PC);

	bool IsOpen() const { return bOpen; }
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
	bool HandlePointerDown(ASnorkelerPlayerController* PC, FVector2D ScreenPos, bool bFromTouch);
	bool HandlePointerMove(ASnorkelerPlayerController* PC, FVector2D ScreenPos);
	bool HandlePointerUp(ASnorkelerPlayerController* PC, FVector2D ScreenPos);
	bool HandleKey(ASnorkelerPlayerController* PC, FKey Key, EInputEvent Event);

	// ---- Rendering (called from ASnorkelerHUD::DrawHUD) ---------------------
	void Draw(ASnorkelerPlayerController* PC, UCanvas* Canvas, UFont* Font,
		float PointPx, float SafeLeft, float SafeTop, float SafeRight, float SafeBottom);

	/** Smallest drawn button height in points (for smoke-test >= 44 pt verification). */
	float GetLastMinButtonHeightPt() const { return LastMinButtonHeightPt; }
	/** True if a swimmer/puck is currently being dragged. */
	bool IsDragging() const { return DragTargetId != 0; }
	void SetTypingNameForTest(const FString& Name) { SaveNameInput = Name; }

private:
	FBox GetCourtBox(ASnorkelerPlayerController* PC) const;
	bool ScreenToCourtUV(ASnorkelerPlayerController* PC, FVector2D ScreenPos, double& OutU, double& OutV) const;
	bool CourtUVToScreen(ASnorkelerPlayerController* PC, double U, double V, FVector2D& OutScreen) const;
	void SetupOverheadEditorCamera(ASnorkelerPlayerController* PC);
	void RebuildButtons(ASnorkelerPlayerController* PC, float SizeX, float SizeY,
		float PointPx, float SafeLeft, float SafeTop, float SafeRight, float SafeBottom);
	void ExecuteButton(ASnorkelerPlayerController* PC, int32 ButtonId);
	FString SuggestSaveName() const;
	void DrawButton(UCanvas* Canvas, UFont* Font, const FUwhEditorButton& Btn, float PointPx) const;
	void DrawCourtOverlay(ASnorkelerPlayerController* PC, UCanvas* Canvas, UFont* Font, float PointPx) const;
	void DrawSaveDialog(UCanvas* Canvas, UFont* Font, float SizeX, float SizeY,
		float PointPx, float SafeLeft, float SafeTop, float SafeRight, float SafeBottom);
	void DrawUnsavedDialog(UCanvas* Canvas, UFont* Font, float SizeX, float SizeY, float PointPx);
	void DrawDashedLine(UCanvas* Canvas, FVector2D A, FVector2D B, FLinearColor Color, float Thickness, float Dash, float Gap) const;
	void DrawCircle(UCanvas* Canvas, FVector2D Center, float Radius, FLinearColor Fill, FLinearColor Border, float BorderThick, bool bDashedBorder = false) const;

	UwhScenario::Editor Editor;
	bool bOpen = false;
	bool bSaveDialogOpen = false;
	bool bUnsavedDialogOpen = false;
	bool bPickingGoToTarget = false;
	bool bLastInputWasTouch = false;

	// Drag state: 0 = none, -2 = puck, > 0 = swimmer id.
	int32 DragTargetId = 0;

	// Save dialog state.
	FString SaveNameInput;

	// Transient status banner.
	FString StatusMessage;
	bool bStatusIsError = false;
	double StatusExpireTime = 0.0;

	// Layout cache for hit-testing.
	TArray<FUwhEditorButton> Buttons;
	float LastPointPx = 1.f;
	float LastMinButtonHeightPt = 44.f;
};
