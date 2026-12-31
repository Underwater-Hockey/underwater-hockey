// Underwater Hockey - in-game Scenario Editor UI, court drag-and-drop, safe file I/O & BuildRunSpec export.
#include "UwhScenarioEditorUI.h"

#include "CanvasItem.h"
#include "CoachCameraPawn.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformTime.h"
#include "Kismet/GameplayStatics.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Policies/PrettyJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerLocalization.h"
#include "SnorkelerPlayerController.h"
#include "SnorkelerPlayerProfile.h"
#include "UwhPlaybook.h"
#include "UwhPlaybookSubsystem.h"

namespace
{
	enum EEditorButtonId : int32
	{
		Btn_Back = 1,
		Btn_Undo = 2,
		Btn_AddWhite = 3,
		Btn_AddBlack = 4,
		Btn_ExportSpec = 5,
		Btn_Save = 6,
		Btn_TryIt = 7,

		// Scenario settings bar (bottom when no swimmer selected).
		Btn_AttackTeam = 20,
		Btn_Formation = 21,
		Btn_Opponents = 22,
		Btn_Breath = 23,
		Btn_Referees = 24,
		Btn_Length = 25,

		// Selected swimmer panel (bottom when a swimmer is selected).
		Btn_SwimmerPos = 40,
		Btn_SwimmerDepth = 41,
		Btn_SwimmerPuck = 42,
		Btn_SwimmerRemove = 43,
		Btn_SwimmerDone = 44,

		// Swimmer first-phase job chips (attacking side).
		Btn_JobNormal = 50,
		Btn_JobHold = 51,
		Btn_JobGoTo = 52,
		Btn_JobChase = 53,
		Btn_JobCarry = 54,
		Btn_JobPass = 55,
		Btn_JobTapPoint = 56,
		Btn_JobPassTarget = 57,

		// Save dialog.
		Btn_SaveConfirm = 70,
		Btn_SaveCancel = 71,
		Btn_SaveBackspace = 72,
		Btn_SaveClear = 73,
		Btn_SaveKeyFirst = 100, // 100 + char index for touch mini-keyboard

		// Unsaved confirm dialog.
		Btn_UnsavedLeave = 80,
		Btn_UnsavedCancel = 81,
	};

	const FBox GEditorCourtBox(FVector(1250.0, 500.0, -300.0), FVector(3750.0, 2000.0, -10.0));
	// Standard 4-row touch keyboard: digits+dash (11), QWERTYUIOP (10), ASDFGHJKL (9), ZXCVBNM (7).
	const TCHAR* GTouchKeys = TEXT("1234567890-QWERTYUIOPASDFGHJKLZXCVBNM");

	FString StdToF(const std::string& S)
	{
		return FString(UTF8_TO_TCHAR(S.c_str()));
	}

	std::string FToStd(const FString& S)
	{
		return std::string(TCHAR_TO_UTF8(*S));
	}

	const TCHAR* LocalizedOppMode(const std::string& Mode)
	{
		if (Mode == "passive") { return SnkText(ESnorkelerText::EditorOppPassive); }
		if (Mode == "static")  { return SnkText(ESnorkelerText::EditorOppStatic); }
		return SnkText(ESnorkelerText::EditorOppDefault);
	}

	const TCHAR* LocalizedBreathMode(const std::string& Mode)
	{
		if (Mode == "real") { return SnkText(ESnorkelerText::EditorBreathReal); }
		if (Mode == "off")  { return SnkText(ESnorkelerText::EditorBreathOff); }
		return SnkText(ESnorkelerText::EditorBreathGenerous);
	}

	const TCHAR* LocalizedJob(UwhScenario::SwimmerJob Job)
	{
		switch (Job)
		{
		case UwhScenario::SwimmerJob::Normal:      return SnkText(ESnorkelerText::EditorJobNormal);
		case UwhScenario::SwimmerJob::Hold:        return SnkText(ESnorkelerText::EditorJobHold);
		case UwhScenario::SwimmerJob::GoTo:        return SnkText(ESnorkelerText::EditorJobGoTo);
		case UwhScenario::SwimmerJob::ChasePuck:   return SnkText(ESnorkelerText::EditorJobChase);
		case UwhScenario::SwimmerJob::CarryToGoal: return SnkText(ESnorkelerText::EditorJobCarry);
		case UwhScenario::SwimmerJob::PassTo:      return SnkText(ESnorkelerText::EditorJobPass);
		case UwhScenario::SwimmerJob::Preserved:   return SnkText(ESnorkelerText::EditorJobCustom);
		}
		return SnkText(ESnorkelerText::EditorJobNormal);
	}
} // namespace

FString FUwhScenarioEditorUI::GetOwnPlaybookDir()
{
	return FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("Playbook"));
}

FString FUwhScenarioEditorUI::GetRunSpecDir()
{
	return FPaths::Combine(GetOwnPlaybookDir(), TEXT("specs"));
}

FString FUwhScenarioEditorUI::GetShippedPlaybookDir()
{
	return FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Playbook"));
}

int32 FUwhScenarioEditorUI::CountOwnPlayFiles()
{
	const FString OwnDir = GetOwnPlaybookDir();
	TArray<FString> Found;
	IFileManager::Get().FindFiles(Found, *FPaths::Combine(OwnDir, TEXT("*.json")), true, false);
	int32 Count = 0;
	for (const FString& Filename : Found)
	{
		if (!UwhScenario::IsSafePlayFilename(FToStd(Filename))) { continue; }
		const FString FullPath = FPaths::Combine(OwnDir, Filename);
		const int64 Size = IFileManager::Get().FileSize(*FullPath);
		if (Size <= 0 || static_cast<size_t>(Size) > UwhScenario::kMaxPlayFileBytes) { continue; }
		FString Json;
		if (!FFileHelper::LoadFileToString(Json, *FullPath)) { continue; }
		TSharedPtr<FJsonObject> Root;
		const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Json);
		if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid()) { continue; }
		const TArray<TSharedPtr<FJsonValue>>* Phases = nullptr;
		if (!Root->TryGetArrayField(TEXT("phases"), Phases) || !Phases) { continue; }
		++Count;
	}
	return Count;
}

bool FUwhScenarioEditorUI::WriteFileAtomicInDir(const FString& Dir, const FString& SafeFilename, const FString& Content,
	FString& OutFullPath, FString& OutError)
{
	OutFullPath.Reset();
	OutError.Reset();

	if (!UwhScenario::IsSafePlayFilename(FToStd(SafeFilename)))
	{
		OutError = TEXT("invalid play filename");
		return false;
	}
	if (!IFileManager::Get().MakeDirectory(*Dir, true))
	{
		OutError = TEXT("could not create playbook directory");
		return false;
	}
	const FString FinalPath = FPaths::Combine(Dir, SafeFilename);
	const FString TmpPath = FinalPath + TEXT(".tmp");

	if (!FFileHelper::SaveStringToFile(Content, *TmpPath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		OutError = TEXT("could not write temporary file");
		return false;
	}
	if (!IFileManager::Get().Move(*FinalPath, *TmpPath, true, true, false, true))
	{
		IFileManager::Get().Delete(*TmpPath, false, true, true);
		OutError = TEXT("could not rename temporary file into place");
		return false;
	}
	OutFullPath = FinalPath;
	return true;
}

bool FUwhScenarioEditorUI::WriteOwnFileAtomic(const FString& SafeFilename, const FString& Content,
	FString& OutFullPath, FString& OutError)
{
	return WriteFileAtomicInDir(GetOwnPlaybookDir(), SafeFilename, Content, OutFullPath, OutError);
}

bool FUwhScenarioEditorUI::DeleteOwnPlayFile(const FString& Filename, FString& OutError)
{
	OutError.Reset();
	if (!UwhScenario::IsSafePlayFilename(FToStd(Filename)))
	{
		OutError = TEXT("unsafe filename");
		return false;
	}
	const FString FullPath = FPaths::Combine(GetOwnPlaybookDir(), Filename);
	if (!IFileManager::Get().FileExists(*FullPath))
	{
		OutError = TEXT("file not found");
		return false;
	}
	if (!IFileManager::Get().Delete(*FullPath, false, true, true))
	{
		OutError = TEXT("could not delete file");
		return false;
	}
	return true;
}

bool FUwhScenarioEditorUI::DeleteRunSpecFile(const FString& Filename, FString& OutError)
{
	OutError.Reset();
	if (!UwhScenario::IsSafePlayFilename(FToStd(Filename)))
	{
		OutError = TEXT("unsafe filename");
		return false;
	}
	const FString FullPath = FPaths::Combine(GetRunSpecDir(), Filename);
	if (!IFileManager::Get().FileExists(*FullPath))
	{
		OutError = TEXT("file not found");
		return false;
	}
	if (!IFileManager::Get().Delete(*FullPath, false, true, true))
	{
		OutError = TEXT("could not delete file");
		return false;
	}
	return true;
}

FBox FUwhScenarioEditorUI::GetCourtBox(ASnorkelerPlayerController* PC) const
{
	if (PC)
	{
		if (const UWorld* World = PC->GetWorld())
		{
			if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
			{
				return GM->GetCourtBox();
			}
		}
	}
	return GEditorCourtBox;
}

void FUwhScenarioEditorUI::UpdateEditorCameraFit(ASnorkelerPlayerController* PC,
	float ViewportFullX, float ViewportFullY, float PointPx,
	float SafeLeft, float SafeTop, float SafeRight, float SafeBottom)
{
	if (!PC || ViewportFullX <= 1.f || ViewportFullY <= 1.f) { return; }
	ACoachCameraPawn* Cam = PC->GetCoachCamera();
	if (!Cam) { return; }

	const bool bBlackAtk = Editor.GetState().attacking_black;
	// Lay the 25 m court horizontally across wide screens so both goal lines sit inside the free
	// area between the top and bottom bars. Yaw -90 puts +X (White's attack) left-to-right and -Y up;
	// Yaw +90 puts -X (Black's attack) left-to-right and +Y up.
	const float EditorYaw = bBlackAtk ? 90.f : -90.f;
	Cam->SetCoachTeam(bBlackAtk ? EUwhTeam::Black : EUwhTeam::White);
	Cam->SetFollowPuck(false);
	Cam->SetOverheadYawOverride(true, EditorYaw);
	Cam->SetInputBlocked(true);

	const float BtnH = 44.f * PointPx;
	const float Gap = 6.f * PointPx;
	const float FreeLeft = SafeLeft + 10.f * PointPx;
	const float FreeRight = ViewportFullX - SafeRight - 10.f * PointPx;
	const float FreeTop = SafeTop + 6.f * PointPx + BtnH + 10.f * PointPx;
	// Always reserve room for the two-row swimmer panel so selecting a swimmer never shifts the court
	// or hides a swimmer marker / label near the bottom wall.
	const float FreeBottom = ViewportFullY - SafeBottom - 6.f * PointPx - (BtnH * 2.f + Gap) - 10.f * PointPx;
	LastFreeCourtRect = FBox2D(FVector2D(FreeLeft, FreeTop), FVector2D(FreeRight, FreeBottom));

	const float FreeW = FMath::Max(120.f, FreeRight - FreeLeft);
	const float FreeH = FMath::Max(120.f, FreeBottom - FreeTop);
	const float EffW = FMath::Max(80.f, FreeW - 60.f * PointPx);
	const float EffH = FMath::Max(80.f, FreeH - 64.f * PointPx);

	const FBox Court = GetCourtBox(PC);
	const double CourtLenX = FMath::Max(100.0, Court.Max.X - Court.Min.X);
	const double CourtWidY = FMath::Max(100.0, Court.Max.Y - Court.Min.Y);
	const FVector CourtCenter(
		0.5 * (Court.Min.X + Court.Max.X),
		0.5 * (Court.Min.Y + Court.Max.Y),
		UwhScenario::kFloorZ);

	const float HalfHFovRad = FMath::DegreesToRadians(FMath::Clamp(Cam->OverheadFOV, 40.f, 120.f) * 0.5f);
	const float TanHalfH = FMath::Tan(HalfHFovRad);
	const float TanHalfV = TanHalfH * (ViewportFullY / ViewportFullX);

	const double DistW = (CourtLenX * 0.5) / FMath::Max(0.05, static_cast<double>(TanHalfH) * (EffW / ViewportFullX));
	const double DistH = (CourtWidY * 0.5) / FMath::Max(0.05, static_cast<double>(TanHalfV) * (EffH / ViewportFullY));
	const double DistFromFloor = FMath::Max(DistW, DistH);
	// Water surface is Z = 0, court floor is Z = kFloorZ (-300).
	const float HeightAboveWater = static_cast<float>(DistFromFloor + UwhScenario::kFloorZ);
	Cam->SetOverheadHeight(HeightAboveWater);

	// Shift FocusPoint so the court center projects to the center of the free area (not viewport center),
	// accounting for asymmetric top/bottom bars and phone notch insets.
	const double FreeMidX = 0.5 * (FreeLeft + FreeRight);
	const double FreeMidY = 0.5 * (FreeTop + FreeBottom);
	const double NdcX = (FreeMidX - ViewportFullX * 0.5) / (ViewportFullX * 0.5);
	const double NdcY = (ViewportFullY * 0.5 - FreeMidY) / (ViewportFullY * 0.5);

	const FRotationMatrix Basis(FRotator(-90.f, EditorYaw, 0.f));
	const FVector CamRight = Basis.GetUnitAxis(EAxis::Y);
	const FVector CamUp = Basis.GetUnitAxis(EAxis::Z);
	const FVector Focus = CourtCenter
		- CamRight * (NdcX * DistFromFloor * TanHalfH)
		- CamUp * (NdcY * DistFromFloor * TanHalfV);

	Cam->SetFocusPoint(Focus);
	Cam->SnapOverheadPose();
}

void FUwhScenarioEditorUI::RestoreCoachCameraFromEditor(ASnorkelerPlayerController* PC)
{
	if (!PC) { return; }
	if (ACoachCameraPawn* Cam = PC->GetCoachCamera())
	{
		Cam->SetOverheadYawOverride(false, 0.f);
		Cam->SetInputBlocked(false);
	}
}

void FUwhScenarioEditorUI::SetupOverheadEditorCamera(ASnorkelerPlayerController* PC)
{
	if (!PC) { return; }
	UWorld* World = PC->GetWorld();
	if (ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr)
	{
		GM->StartSetup(EUwhGameSetup::Coach);
	}
	if (UUwhPlaybookSubsystem* Book = UUwhPlaybookSubsystem::Get(World))
	{
		Book->UnloadAll();
	}
	UGameplayStatics::SetGamePaused(PC, false);

	PC->SetCoachCamera(ECoachCameraMode::Overhead);
	if (ACoachCameraPawn* Cam = PC->GetCoachCamera())
	{
		Cam->SetTickableWhenPaused(true);
	}
	int32 FullX = 0, FullY = 0;
	PC->GetViewportSize(FullX, FullY);
	if (FullX > 0 && FullY > 0)
	{
		const float PointPx = ASnorkelerPlayerController::GetPointScale(FullX, FullY);
		const FSnorkelerSafeArea Safe = ASnorkelerPlayerController::GetUiSafeArea(FullX, FullY);
		UpdateEditorCameraFit(PC, static_cast<float>(FullX), static_cast<float>(FullY),
			PointPx, Safe.Left, Safe.Top, Safe.Right, Safe.Bottom);
	}
	PC->bShowMouseCursor = true;
}

void FUwhScenarioEditorUI::OpenNew(ASnorkelerPlayerController* PC)
{
	if (PC)
	{
		if (const UWorld* World = PC->GetWorld())
		{
			if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
			{
				Editor.SetCourtGeometry(GM->GetCourtGeometry());
			}
		}
	}
	Editor.NewBlank(false, "3-3");
	bOpen = true;
	bHasDraft = true;
	bSaveDialogOpen = false;
	bUnsavedDialogOpen = false;
	bPickingGoToTarget = false;
	DragTargetId = 0;
	DragPointerId = INDEX_NONE;
	StatusMessage.Reset();
	SetupOverheadEditorCamera(PC);
}

bool FUwhScenarioEditorUI::OpenExisting(ASnorkelerPlayerController* PC, const FString& FullPath,
	bool bIsShipped, const FString& Filename, FString& OutError)
{
	OutError.Reset();
	const int64 FileSize = IFileManager::Get().FileSize(*FullPath);
	if (FileSize <= 0 || static_cast<size_t>(FileSize) > UwhScenario::kMaxPlayFileBytes)
	{
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorLoadError,
			{ FString(TEXT("play file is missing or exceeds size limit")) });
		return false;
	}
	FString Json;
	if (!FFileHelper::LoadFileToString(Json, *FullPath))
	{
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorLoadError,
			{ FString(TEXT("could not read play file")) });
		return false;
	}
	if (PC)
	{
		if (const UWorld* World = PC->GetWorld())
		{
			if (const ASnorkelerGameMode* GM = World->GetAuthGameMode<ASnorkelerGameMode>())
			{
				Editor.SetCourtGeometry(GM->GetCourtGeometry());
			}
		}
	}
	std::string Err;
	if (!Editor.LoadFromJson(FToStd(Json), Err, bIsShipped, FToStd(Filename)))
	{
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorLoadError, { StdToF(Err) });
		return false;
	}
	bOpen = true;
	bHasDraft = true;
	bSaveDialogOpen = false;
	bUnsavedDialogOpen = false;
	bPickingGoToTarget = false;
	DragTargetId = 0;
	DragPointerId = INDEX_NONE;
	StatusMessage.Reset();
	SetupOverheadEditorCamera(PC);
	return true;
}

void FUwhScenarioEditorUI::ResumeFromTryIt(ASnorkelerPlayerController* PC)
{
	bOpen = true;
	bHasDraft = true;
	bSaveDialogOpen = false;
	bUnsavedDialogOpen = false;
	bPickingGoToTarget = false;
	DragTargetId = 0;
	DragPointerId = INDEX_NONE;
	SetupOverheadEditorCamera(PC);
}

void FUwhScenarioEditorUI::Close(ASnorkelerPlayerController* PC)
{
	CancelDrag();
	bOpen = false;
	bHasDraft = false;
	bSaveDialogOpen = false;
	bUnsavedDialogOpen = false;
	bPickingGoToTarget = false;
	Buttons.Reset();
	RestoreCoachCameraFromEditor(PC);
	if (PC)
	{
		PC->LeaveCoachMode();
		PC->OpenCoachPlaybookMenu();
	}
}

void FUwhScenarioEditorUI::RequestLeave(ASnorkelerPlayerController* PC)
{
	if (bSaveDialogOpen)
	{
		bSaveDialogOpen = false;
		return;
	}
	if (Editor.HasUnsavedChanges())
	{
		bUnsavedDialogOpen = true;
		return;
	}
	Close(PC);
}

void FUwhScenarioEditorUI::SetStatusMessage(const FString& Msg, bool bIsError)
{
	StatusMessage = Msg;
	bStatusIsError = bIsError;
	StatusExpireTime = FPlatformTime::Seconds() + 3.5;
}

FString FUwhScenarioEditorUI::SuggestSaveName() const
{
	FString Base = StdToF(Editor.GetState().name);
	if (Base.IsEmpty()) { Base = TEXT("custom-play"); }
	if (Editor.IsShipped() && !Base.EndsWith(TEXT("-copy")))
	{
		Base += TEXT("-copy");
	}
	return Base;
}

void FUwhScenarioEditorUI::OpenSaveDialog()
{
	std::vector<std::string> Errs;
	if (!Editor.ValidateForSave(Errs))
	{
		SetStatusMessage(SnkText(ESnorkelerText::EditorNeedSwimmers), true);
		return;
	}
	SaveNameInput = SuggestSaveName();
	bSaveDialogOpen = true;
	bUnsavedDialogOpen = false;
	bPickingGoToTarget = false;
}

bool FUwhScenarioEditorUI::SaveCurrentWithName(const FString& RawName, FString& OutSavedPath, FString& OutError)
{
	OutSavedPath.Reset();
	OutError.Reset();

	FString Trimmed = RawName.TrimStartAndEnd();
	if (Trimmed.IsEmpty()) { Trimmed = SuggestSaveName(); }
	std::string SafeFile = UwhScenario::SanitizePlayFilename(FToStd(Trimmed));
	std::string Slug = SafeFile.substr(0, SafeFile.size() - 5);

	// Never silently overwrite a DIFFERENT existing own play: pick the first free <slug>-N name.
	const FString OwnDir = GetOwnPlaybookDir();
	const bool bIsSameOwnFile = !Editor.IsShipped() && !Editor.SourceFilename().empty() && SafeFile == Editor.SourceFilename();
	if (!bIsSameOwnFile && IFileManager::Get().FileExists(*FPaths::Combine(OwnDir, StdToF(SafeFile))))
	{
		const std::string BaseSlug = Slug;
		bool bFoundFree = false;
		for (int32 Suffix = 2; Suffix <= 999; ++Suffix)
		{
			const std::string Cand = UwhScenario::SanitizePlayFilename(BaseSlug + "-" + std::to_string(Suffix));
			if (!IFileManager::Get().FileExists(*FPaths::Combine(OwnDir, StdToF(Cand))))
			{
				SafeFile = Cand;
				Slug = SafeFile.substr(0, SafeFile.size() - 5);
				bFoundFree = true;
				break;
			}
		}
		if (!bFoundFree)
		{
			OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorSaveError, { FString(TEXT("too many plays with the same name")) });
			return false;
		}
	}

	// Enforce own-play limit when creating a new file (updating an existing own file is allowed).
	const bool bTargetExists = IFileManager::Get().FileExists(*FPaths::Combine(OwnDir, StdToF(SafeFile)));
	if (!bTargetExists && CountOwnPlayFiles() >= UwhScenario::kMaxOwnPlays)
	{
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorOwnLimitReached,
			{ FStringFormatArg(UwhScenario::kMaxOwnPlays) });
		return false;
	}

	const std::string PrevName = Editor.GetState().name;
	Editor.SetName(Slug);

	std::string JsonStd, ErrStd;
	if (!Editor.SaveToJson(JsonStd, ErrStd))
	{
		Editor.SetName(PrevName);
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorSaveError, { StdToF(ErrStd) });
		return false;
	}
	const FString JsonF = StdToF(JsonStd);

	// Validate through the single existing playbook loader/validator before writing!
	FUwhPlay CheckedPlay;
	TArray<FString> LoadErrors;
	if (!FUwhPlayLoader::Load(JsonF, CheckedPlay, LoadErrors))
	{
		Editor.SetName(PrevName);
		const FString Detail = LoadErrors.Num() > 0 ? LoadErrors[0] : TEXT("validation failed");
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorSaveError, { Detail });
		return false;
	}

	FString WriteErr;
	if (!WriteOwnFileAtomic(StdToF(SafeFile), JsonF, OutSavedPath, WriteErr))
	{
		Editor.SetName(PrevName);
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorSaveError, { WriteErr });
		return false;
	}
	Editor.MarkSaved(SafeFile);
	bHasDraft = false;
	bSaveDialogOpen = false;
	SetStatusMessage(SnkText(ESnorkelerText::EditorSavedStatus), false);
	return true;
}

bool FUwhScenarioEditorUI::ExportCurrentRunSpec(ASnorkelerPlayerController* PC, FString& OutSpecPath, FString& OutError)
{
	OutSpecPath.Reset();
	OutError.Reset();

	std::string JsonStd, ErrStd;
	if (!Editor.SaveToJson(JsonStd, ErrStd))
	{
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorSaveError, { StdToF(ErrStd) });
		SetStatusMessage(SnkText(ESnorkelerText::EditorNeedSwimmers), true);
		return false;
	}
	const FString JsonF = StdToF(JsonStd);
	FUwhPlay Play;
	TArray<FString> Errors;
	if (!FUwhPlayLoader::Load(JsonF, Play, Errors))
	{
		const FString Detail = Errors.Num() > 0 ? Errors[0] : TEXT("play validation failed");
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorSaveError, { Detail });
		SetStatusMessage(OutError, true);
		return false;
	}

	const EUwhTeam Team = Editor.GetState().attacking_black ? EUwhTeam::Black : EUwhTeam::White;
	const std::string SafeBase = UwhScenario::SanitizePlayFilename(Editor.GetState().name);
	const std::string Stem = SafeBase.substr(0, SafeBase.size() - 5);
	const FString RunName = StdToF(Stem);
	const FBox Court = GetCourtBox(PC);

	TSharedPtr<FJsonObject> Spec = FUwhPlayLoader::BuildRunSpec(Play, Team, Court, nullptr, RunName);
	if (Spec.IsValid())
	{
		if (const ASnorkelerGameMode* GM = (PC && PC->GetWorld()) ? PC->GetWorld()->GetAuthGameMode<ASnorkelerGameMode>() : nullptr)
		{
			Spec->SetStringField(TEXT("pool"), UwhPoolSizeToken(GM->GetPoolSize()));
		}
	}
	if (!Spec.IsValid())
	{
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorSaveError, { FString(TEXT("BuildRunSpec failed")) });
		SetStatusMessage(OutError, true);
		return false;
	}

	FString SpecJson;
	const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer =
		TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&SpecJson);
	FJsonSerializer::Serialize(Spec.ToSharedRef(), Writer);

	const std::string SpecFile = UwhScenario::SanitizePlayFilename(Stem + "-spec");
	const FString SpecFilenameF = StdToF(SpecFile);
	FString WriteErr;
	if (!WriteFileAtomicInDir(GetRunSpecDir(), SpecFilenameF, SpecJson, OutSpecPath, WriteErr))
	{
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorSaveError, { WriteErr });
		SetStatusMessage(OutError, true);
		return false;
	}
	const FString RelPath = FString::Printf(TEXT("Saved/Playbook/specs/%s"), *SpecFilenameF);
	SetStatusMessage(USnorkelerLocalization::Format(ESnorkelerText::EditorSpecExported, { RelPath }), false);
	return true;
}

bool FUwhScenarioEditorUI::TryIt(ASnorkelerPlayerController* PC, FString& OutError)
{
	OutError.Reset();
	if (!PC)
	{
		OutError = TEXT("no player controller");
		return false;
	}
	std::vector<std::string> ValErrs;
	if (!Editor.ValidateForSave(ValErrs))
	{
		OutError = ValErrs.empty() ? TEXT("invalid scenario") : StdToF(ValErrs[0]);
		SetStatusMessage(SnkText(ESnorkelerText::EditorNeedSwimmers), true);
		return false;
	}
	std::string JsonStd, ErrStd;
	if (!Editor.SaveToJson(JsonStd, ErrStd))
	{
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorLoadError, { StdToF(ErrStd) });
		SetStatusMessage(OutError, true);
		return false;
	}
	const EUwhTeam Team = Editor.GetState().attacking_black ? EUwhTeam::Black : EUwhTeam::White;
	const FString JsonF = StdToF(JsonStd);

	// Close editor overlay (keeping bHasDraft intact!) and restore normal coach camera controls.
	CancelDrag();
	bOpen = false;
	bSaveDialogOpen = false;
	bUnsavedDialogOpen = false;
	bPickingGoToTarget = false;
	RestoreCoachCameraFromEditor(PC);

	FString RunErr;
	if (!PC->StartCoachPlayFromJson(Team, JsonF, true, RunErr))
	{
		OutError = USnorkelerLocalization::Format(ESnorkelerText::EditorLoadError, { RunErr });
		bOpen = true;
		SetupOverheadEditorCamera(PC);
		SetStatusMessage(OutError, true);
		return false;
	}
	return true;
}

bool FUwhScenarioEditorUI::ScreenToCourtUV(ASnorkelerPlayerController* PC, FVector2D ScreenPos,
	double& OutU, double& OutV) const
{
	if (!PC) { return false; }
	FVector WorldOrigin = FVector::ZeroVector;
	FVector WorldDir = FVector::ZeroVector;
	if (!PC->DeprojectScreenPositionToWorld(ScreenPos.X, ScreenPos.Y, WorldOrigin, WorldDir))
	{
		return false;
	}
	if (FMath::Abs(WorldDir.Z) < 1e-4) { return false; }
	const double T = (UwhScenario::kFloorZ - WorldOrigin.Z) / WorldDir.Z;
	if (T <= 0.0) { return false; }
	const FVector Hit = WorldOrigin + WorldDir * T;

	const EUwhTeam Team = Editor.GetState().attacking_black ? EUwhTeam::Black : EUwhTeam::White;
	const FUwhPlayFrame Frame = FUwhPlayFrame::For(Team, GetCourtBox(PC));
	Frame.ToUV(Hit, OutU, OutV);
	return true;
}

bool FUwhScenarioEditorUI::CourtUVToScreen(ASnorkelerPlayerController* PC, double U, double V,
	FVector2D& OutScreen) const
{
	if (!PC) { return false; }
	const EUwhTeam Team = Editor.GetState().attacking_black ? EUwhTeam::Black : EUwhTeam::White;
	const FUwhPlayFrame Frame = FUwhPlayFrame::For(Team, GetCourtBox(PC));
	const FVector World = Frame.ToWorld(U, V, UwhScenario::kFloorZ);
	return PC->ProjectWorldLocationToScreen(World, OutScreen, false);
}

bool FUwhScenarioEditorUI::GetButtonCenter(int32 ButtonId, FVector2D& OutViewportPos) const
{
	for (const FUwhEditorButton& Btn : Buttons)
	{
		if (Btn.Id == ButtonId && !Btn.bDisabled && Btn.Rect.bIsValid)
		{
			OutViewportPos = Btn.Rect.GetCenter();
			return true;
		}
	}
	return false;
}

bool FUwhScenarioEditorUI::ProjectCourtUV(ASnorkelerPlayerController* PC, double U, double V, FVector2D& OutViewportPos) const
{
	return CourtUVToScreen(PC, U, V, OutViewportPos);
}

void FUwhScenarioEditorUI::CancelDrag()
{
	if (DragTargetId != 0)
	{
		Editor.EndDrag(true);
		DragTargetId = 0;
	}
	DragPointerId = INDEX_NONE;
}

bool FUwhScenarioEditorUI::HandlePointerDown(ASnorkelerPlayerController* PC, FVector2D ScreenPos, bool bFromTouch, int32 PointerId)
{
	if (!bOpen || !PC) { return false; }
	bLastInputWasTouch = bFromTouch;

	// One finger owns an active drag: ignore any second finger while dragging.
	if (DragTargetId != 0)
	{
		return true;
	}

	// 1. Check buttons first (dialogs block court input). All button rects are in full-viewport pixels.
	for (int32 i = Buttons.Num() - 1; i >= 0; --i)
	{
		const FUwhEditorButton& Btn = Buttons[i];
		if (!Btn.bDisabled && Btn.Rect.IsInside(ScreenPos))
		{
			ExecuteButton(PC, Btn.Id);
			return true;
		}
	}
	if (bSaveDialogOpen || bUnsavedDialogOpen)
	{
		return true;
	}

	// 2. If picking a GO TO target point, tap anywhere on the court sets it.
	if (bPickingGoToTarget)
	{
		double U = 0.5, V = 0.5;
		if (ScreenToCourtUV(PC, ScreenPos, U, V))
		{
			Editor.SetSwimmerJobTarget(Editor.SelectedId(), U, V);
			bPickingGoToTarget = false;
		}
		return true;
	}

	// 3. Hit-test swimmers and puck on the court (both ScreenPos and CourtUVToScreen are full-viewport pixels).
	const float PickRadius = FMath::Max(28.f * LastPointPx, 24.f);
	float BestDist = PickRadius;
	int32 BestId = 0;

	const UwhScenario::State& St = Editor.GetState();
	for (const UwhScenario::Swimmer& Sw : St.swimmers)
	{
		FVector2D Pos;
		if (CourtUVToScreen(PC, Sw.u, Sw.v, Pos))
		{
			const float D = FVector2D::Distance(Pos, ScreenPos);
			if (D <= BestDist)
			{
				BestDist = D;
				BestId = Sw.id;
			}
		}
	}

	// Check puck (slightly smaller priority if directly on top of carrier).
	{
		const double PuckDrawU = (St.carrier_id > 0) ? FMath::Clamp(St.puck_u + 0.022, 0.02, 0.98) : St.puck_u;
		FVector2D PuckPos;
		if (CourtUVToScreen(PC, PuckDrawU, St.puck_v, PuckPos))
		{
			const float D = FVector2D::Distance(PuckPos, ScreenPos);
			if (D <= BestDist && (BestId == 0 || D < BestDist * 0.7f))
			{
				BestDist = D;
				BestId = -2;
			}
		}
	}

	if (BestId != 0)
	{
		Editor.Select(BestId);
		DragTargetId = BestId;
		DragPointerId = PointerId;
		Editor.BeginDrag();
		return true;
	}

	// Tapping empty court deselects swimmer.
	Editor.Select(-1);
	return true;
}

bool FUwhScenarioEditorUI::HandlePointerMove(ASnorkelerPlayerController* PC, FVector2D ScreenPos, int32 PointerId)
{
	if (!bOpen || !PC) { return false; }
	if (DragTargetId == 0 || PointerId != DragPointerId) { return false; }
	double U = 0.5, V = 0.5;
	if (!ScreenToCourtUV(PC, ScreenPos, U, V)) { return true; }

	if (DragTargetId == -2)
	{
		Editor.MovePuckPreview(U, V);
	}
	else if (DragTargetId > 0)
	{
		Editor.MoveSwimmerPreview(DragTargetId, U, V);
	}
	return true;
}

bool FUwhScenarioEditorUI::HandlePointerUp(ASnorkelerPlayerController* PC, FVector2D ScreenPos, int32 PointerId)
{
	(void)PC;
	(void)ScreenPos;
	if (!bOpen) { return false; }
	if (DragTargetId != 0 && PointerId == DragPointerId)
	{
		Editor.EndDrag(true);
		DragTargetId = 0;
		DragPointerId = INDEX_NONE;
		return true;
	}
	return false;
}

bool FUwhScenarioEditorUI::HandleKey(ASnorkelerPlayerController* PC, FKey Key, EInputEvent Event)
{
	if (!bOpen || !PC) { return false; }
	// Consume every keyboard, gamepad, and wheel event while the editor is open so nothing outside reacts.
	if (Event != IE_Pressed && Event != IE_Repeat) { return true; }

	if (Key == EKeys::Escape || Key == EKeys::Gamepad_Special_Right || Key == EKeys::Gamepad_FaceButton_Right)
	{
		if (bSaveDialogOpen) { bSaveDialogOpen = false; }
		else if (bUnsavedDialogOpen) { bUnsavedDialogOpen = false; }
		else if (bPickingGoToTarget) { bPickingGoToTarget = false; }
		else { RequestLeave(PC); }
		return true;
	}

	if (bSaveDialogOpen)
	{
		if (Key == EKeys::Enter)
		{
			FString Path, Err;
			if (!SaveCurrentWithName(SaveNameInput, Path, Err))
			{
				SetStatusMessage(Err, true);
			}
			return true;
		}
		if (Key == EKeys::BackSpace)
		{
			if (!SaveNameInput.IsEmpty()) { SaveNameInput.LeftChopInline(1); }
			return true;
		}
		if (Key == EKeys::SpaceBar)
		{
			if (SaveNameInput.Len() < static_cast<int32>(UwhScenario::kMaxPlayNameLen)) { SaveNameInput += TEXT(" "); }
			return true;
		}
		if (Key == EKeys::Hyphen || Key == EKeys::Subtract)
		{
			if (SaveNameInput.Len() < static_cast<int32>(UwhScenario::kMaxPlayNameLen)) { SaveNameInput += TEXT("-"); }
			return true;
		}
		if (Key == EKeys::Underscore)
		{
			if (SaveNameInput.Len() < static_cast<int32>(UwhScenario::kMaxPlayNameLen)) { SaveNameInput += TEXT("_"); }
			return true;
		}
		const FString KeyName = Key.GetFName().ToString();
		if (KeyName.Len() == 1 && FChar::IsAlpha(KeyName[0]))
		{
			if (SaveNameInput.Len() < static_cast<int32>(UwhScenario::kMaxPlayNameLen))
			{
				const bool bShift = PC->IsInputKeyDown(EKeys::LeftShift) || PC->IsInputKeyDown(EKeys::RightShift);
				SaveNameInput += bShift ? KeyName.ToUpper() : KeyName.ToLower();
			}
			return true;
		}
		static const FKey DigitKeys[10] = {
			EKeys::Zero, EKeys::One, EKeys::Two, EKeys::Three, EKeys::Four,
			EKeys::Five, EKeys::Six, EKeys::Seven, EKeys::Eight, EKeys::Nine
		};
		for (int32 d = 0; d < 10; ++d)
		{
			if (Key == DigitKeys[d])
			{
				if (SaveNameInput.Len() < static_cast<int32>(UwhScenario::kMaxPlayNameLen))
				{
					SaveNameInput.AppendChar(static_cast<TCHAR>('0' + d));
				}
				return true;
			}
		}
		return true;
	}

	// Outside save dialog: M acts like BACK (same as Escape / Start).
	if (Key == EKeys::M)
	{
		if (bUnsavedDialogOpen) { bUnsavedDialogOpen = false; }
		else if (bPickingGoToTarget) { bPickingGoToTarget = false; }
		else { RequestLeave(PC); }
		return true;
	}

	// Non-dialog shortcuts.
	if (Key == EKeys::Z && (PC->IsInputKeyDown(EKeys::LeftControl) || PC->IsInputKeyDown(EKeys::RightControl)))
	{
		Editor.Undo();
		return true;
	}
	if (Key == EKeys::Delete || Key == EKeys::BackSpace)
	{
		if (Editor.SelectedId() > 0)
		{
			Editor.RemoveSwimmer(Editor.SelectedId());
			return true;
		}
	}
	return true;
}

void FUwhScenarioEditorUI::ExecuteButton(ASnorkelerPlayerController* PC, int32 ButtonId)
{
	const UwhScenario::State& St = Editor.GetState();

	if (ButtonId >= Btn_SaveKeyFirst && ButtonId < Btn_SaveKeyFirst + 64)
	{
		const int32 Idx = ButtonId - Btn_SaveKeyFirst;
		const int32 Len = FCString::Strlen(GTouchKeys);
		if (Idx >= 0 && Idx < Len && SaveNameInput.Len() < static_cast<int32>(UwhScenario::kMaxPlayNameLen))
		{
			SaveNameInput.AppendChar(FChar::ToLower(GTouchKeys[Idx]));
		}
		return;
	}

	switch (ButtonId)
	{
	case Btn_Back:
		RequestLeave(PC);
		break;
	case Btn_Undo:
		Editor.Undo();
		bPickingGoToTarget = false;
		break;
	case Btn_AddWhite:
	{
		const bool bIsOpp = St.attacking_black;
		const int32 Count = Editor.CountTeam(bIsOpp);
		const double U = bIsOpp ? 0.65 : 0.35;
		const double V = FMath::Clamp(0.20 + 0.12 * Count, 0.12, 0.88);
		Editor.AddSwimmer(bIsOpp, U, V);
		bPickingGoToTarget = false;
		break;
	}
	case Btn_AddBlack:
	{
		const bool bIsOpp = !St.attacking_black;
		const int32 Count = Editor.CountTeam(bIsOpp);
		const double U = bIsOpp ? 0.65 : 0.35;
		const double V = FMath::Clamp(0.20 + 0.12 * Count, 0.12, 0.88);
		Editor.AddSwimmer(bIsOpp, U, V);
		bPickingGoToTarget = false;
		break;
	}
	case Btn_ExportSpec:
	{
		FString Path, Err;
		ExportCurrentRunSpec(PC, Path, Err);
		break;
	}
	case Btn_Save:
		OpenSaveDialog();
		break;
	case Btn_TryIt:
	{
		FString Err;
		TryIt(PC, Err);
		break;
	}
	case Btn_AttackTeam:
		Editor.SetAttackingTeam(!St.attacking_black);
		if (ACoachCameraPawn* Cam = PC ? PC->GetCoachCamera() : nullptr)
		{
			Cam->SetCoachTeam(Editor.GetState().attacking_black ? EUwhTeam::Black : EUwhTeam::White);
		}
		break;
	case Btn_Formation:
	{
		const auto& Forms = UwhScenario::KnownFormations();
		size_t Idx = 0;
		for (size_t i = 0; i < Forms.size(); ++i)
		{
			if (Forms[i] == St.formation) { Idx = i; break; }
		}
		Editor.SetFormation(Forms[(Idx + 1) % Forms.size()]);
		break;
	}
	case Btn_Opponents:
	{
		if (St.opponents == "default") { Editor.SetOpponentsMode("passive"); }
		else if (St.opponents == "passive") { Editor.SetOpponentsMode("static"); }
		else { Editor.SetOpponentsMode("default"); }
		break;
	}
	case Btn_Breath:
	{
		if (St.breath == "generous") { Editor.SetBreathMode("real"); }
		else if (St.breath == "real") { Editor.SetBreathMode("off"); }
		else { Editor.SetBreathMode("generous"); }
		break;
	}
	case Btn_Referees:
		Editor.SetReferees((St.referees + 1) % 4);
		break;
	case Btn_Length:
	{
		static const int Steps[] = { 15, 20, 30, 40, 60, 90, 120 };
		int Next = 30;
		for (int s : Steps)
		{
			if (s > St.seconds) { Next = s; break; }
		}
		if (St.seconds >= 120) { Next = 15; }
		Editor.SetSeconds(Next);
		break;
	}
	case Btn_SwimmerPos:
		Editor.CycleSwimmerPosition(St.selected_id, 1);
		break;
	case Btn_SwimmerDepth:
		if (const UwhScenario::Swimmer* Sw = Editor.FindSwimmer(St.selected_id))
		{
			Editor.SetSwimmerDown(Sw->id, !Sw->down);
		}
		break;
	case Btn_SwimmerPuck:
		Editor.SetCarrier(St.carrier_id == St.selected_id ? -1 : St.selected_id);
		break;
	case Btn_SwimmerRemove:
		Editor.RemoveSwimmer(St.selected_id);
		bPickingGoToTarget = false;
		break;
	case Btn_SwimmerDone:
		Editor.Select(-1);
		bPickingGoToTarget = false;
		break;
	case Btn_JobNormal:
		Editor.SetSwimmerJob(St.selected_id, UwhScenario::SwimmerJob::Normal);
		bPickingGoToTarget = false;
		break;
	case Btn_JobHold:
		Editor.SetSwimmerJob(St.selected_id, UwhScenario::SwimmerJob::Hold);
		bPickingGoToTarget = false;
		break;
	case Btn_JobGoTo:
		Editor.SetSwimmerJob(St.selected_id, UwhScenario::SwimmerJob::GoTo);
		bPickingGoToTarget = true;
		break;
	case Btn_JobChase:
		Editor.SetSwimmerJob(St.selected_id, UwhScenario::SwimmerJob::ChasePuck);
		bPickingGoToTarget = false;
		break;
	case Btn_JobCarry:
		Editor.SetSwimmerJob(St.selected_id, UwhScenario::SwimmerJob::CarryToGoal);
		bPickingGoToTarget = false;
		break;
	case Btn_JobPass:
		Editor.SetSwimmerJob(St.selected_id, UwhScenario::SwimmerJob::PassTo);
		bPickingGoToTarget = false;
		break;
	case Btn_JobTapPoint:
		bPickingGoToTarget = !bPickingGoToTarget;
		break;
	case Btn_JobPassTarget:
		Editor.CycleSwimmerPassTarget(St.selected_id, 1);
		break;
	case Btn_SaveConfirm:
	{
		FString Path, Err;
		if (!SaveCurrentWithName(SaveNameInput, Path, Err))
		{
			SetStatusMessage(Err, true);
		}
		break;
	}
	case Btn_SaveCancel:
		bSaveDialogOpen = false;
		break;
	case Btn_SaveBackspace:
		if (!SaveNameInput.IsEmpty()) { SaveNameInput.LeftChopInline(1); }
		break;
	case Btn_SaveClear:
		SaveNameInput.Reset();
		break;
	case Btn_UnsavedLeave:
		Close(PC);
		break;
	case Btn_UnsavedCancel:
		bUnsavedDialogOpen = false;
		break;
	default:
		break;
	}
}

bool FUwhScenarioEditorUI::ShouldShowTouchKeyboard(ASnorkelerPlayerController* PC) const
{
	return bLastInputWasTouch || (PC && PC->GetTouchState().bEnabled);
}

void FUwhScenarioEditorUI::RebuildButtons(ASnorkelerPlayerController* PC, float ViewportFullX, float ViewportFullY,
	float PointPx, float SafeLeft, float SafeTop, float SafeRight, float SafeBottom)
{
	Buttons.Reset();
	LastPointPx = PointPx;
	LastMinButtonHeightPt = 999.f;

	auto AddBtn = [&](int32 Id, float X, float Y, float W, float H, const FString& Label,
		FLinearColor Fill = FLinearColor(0.06f, 0.13f, 0.20f, 0.90f),
		bool bActive = false, bool bDisabled = false)
	{
		FUwhEditorButton B;
		B.Id = Id;
		B.Rect = FBox2D(FVector2D(X, Y), FVector2D(X + W, Y + H));
		B.Label = Label;
		B.Fill = bActive ? FLinearColor(0.10f, 0.42f, 0.56f, 0.96f) : Fill;
		B.Border = bActive ? FLinearColor(0.45f, 0.92f, 1.f, 1.f) : FLinearColor(0.28f, 0.56f, 0.72f, 0.85f);
		B.TextColor = bDisabled ? FLinearColor(0.55f, 0.62f, 0.68f, 0.75f) : FLinearColor(0.96f, 0.98f, 1.f, 1.f);
		B.bActive = bActive;
		B.bDisabled = bDisabled;
		Buttons.Add(B);
		if (PointPx > 0.01f)
		{
			LastMinButtonHeightPt = FMath::Min(LastMinButtonHeightPt, H / PointPx);
		}
	};

	const float AreaLeft = SafeLeft + 6.f * PointPx;
	const float AreaRight = ViewportFullX - SafeRight - 6.f * PointPx;
	const float AreaW = FMath::Max(200.f * PointPx, AreaRight - AreaLeft);
	const float BtnH = 44.f * PointPx;
	const float Gap = 6.f * PointPx;
	const UwhScenario::State& St = Editor.GetState();

	// ---- Modal dialogs take exclusive button ownership ----------------------
	if (bUnsavedDialogOpen)
	{
		const float CardW = FMath::Min(AreaW, 380.f * PointPx);
		const float CardH = 132.f * PointPx;
		const float CardX = AreaLeft + (AreaW - CardW) * 0.5f;
		const float CardY = SafeTop + ((ViewportFullY - SafeTop - SafeBottom) - CardH) * 0.5f;
		const float BW = (CardW - 3.f * 12.f * PointPx) * 0.5f;
		const float BY = CardY + CardH - BtnH - 12.f * PointPx;
		AddBtn(Btn_UnsavedLeave, CardX + 12.f * PointPx, BY, BW, BtnH,
			SnkText(ESnorkelerText::EditorLeaveAnyway), FLinearColor(0.52f, 0.14f, 0.14f, 0.95f));
		AddBtn(Btn_UnsavedCancel, CardX + 24.f * PointPx + BW, BY, BW, BtnH,
			SnkText(ESnorkelerText::EditorCancel));
		return;
	}

	if (bSaveDialogOpen)
	{
		const bool bShowTouchKeys = ShouldShowTouchKeyboard(PC);
		const float Pad = 10.f * PointPx;
		const float KeyGap = 3.f * PointPx;
		const float KeyH = 44.f * PointPx;
		const float CardW = FMath::Min(AreaW, bShowTouchKeys ? 600.f * PointPx : 420.f * PointPx);
		const float KeysBlockH = bShowTouchKeys ? (4.f * KeyH + 3.f * KeyGap + 8.f * PointPx) : 0.f;
		const float CardH = bShowTouchKeys ? (98.f * PointPx + KeysBlockH + BtnH + Pad * 2.f) : 190.f * PointPx;
		const float CardX = AreaLeft + (AreaW - CardW) * 0.5f;
		const float CardY = FMath::Clamp(
			SafeTop + ((ViewportFullY - SafeTop - SafeBottom) - CardH) * 0.5f,
			SafeTop + 4.f * PointPx,
			FMath::Max(SafeTop + 4.f * PointPx, ViewportFullY - SafeBottom - CardH - 4.f * PointPx));

		const float ActionY = CardY + CardH - BtnH - Pad;
		const float ActionW = (CardW - Pad * 5.f) / 4.f;
		AddBtn(Btn_SaveCancel, CardX + Pad, ActionY, ActionW, BtnH, SnkText(ESnorkelerText::EditorCancel));
		AddBtn(Btn_SaveClear, CardX + Pad * 2.f + ActionW, ActionY, ActionW, BtnH, TEXT("CLR"));
		AddBtn(Btn_SaveBackspace, CardX + Pad * 3.f + ActionW * 2.f, ActionY, ActionW, BtnH, TEXT("DEL"));
		AddBtn(Btn_SaveConfirm, CardX + Pad * 4.f + ActionW * 3.f, ActionY, ActionW, BtnH,
			SnkText(ESnorkelerText::EditorSave), FLinearColor(0.10f, 0.44f, 0.24f, 0.96f));

		if (bShowTouchKeys)
		{
			// Standard 4-row keyboard: digits + dash (11), QWERTYUIOP (10), ASDFGHJKL (9), ZXCVBNM (7).
			const int32 RowStarts[4] = { 0, 11, 21, 30 };
			const int32 RowLens[4] = { 11, 10, 9, 7 };
			const float KeyTop = CardY + 98.f * PointPx;
			const float InnerW = CardW - Pad * 2.f;
			const float BaseKeyW = (InnerW - KeyGap * 10.f) / 11.f;
			for (int32 r = 0; r < 4; ++r)
			{
				const int32 Count = RowLens[r];
				const float KW = (r == 0) ? BaseKeyW : FMath::Min(BaseKeyW * 1.12f, (InnerW - KeyGap * (Count - 1)) / Count);
				const float RowW = Count * KW + (Count - 1) * KeyGap;
				const float RowStartX = CardX + Pad + (InnerW - RowW) * 0.5f;
				const float KY = KeyTop + r * (KeyH + KeyGap);
				for (int32 c = 0; c < Count; ++c)
				{
					const int32 Idx = RowStarts[r] + c;
					FString K;
					K.AppendChar(GTouchKeys[Idx]);
					AddBtn(Btn_SaveKeyFirst + Idx, RowStartX + c * (KW + KeyGap), KY, KW, KeyH, K,
						FLinearColor(0.08f, 0.16f, 0.24f, 0.94f));
				}
			}
		}
		return;
	}

	// ---- Top bar (7 equal-height 44 pt buttons distributed cleanly) -----------
	{
		const float TopY = SafeTop + 6.f * PointPx;
		const int32 WhiteCount = Editor.CountTeam(St.attacking_black);
		const int32 BlackCount = Editor.CountTeam(!St.attacking_black);
		const FString UndoLbl = Editor.CanUndo()
			? FString::Printf(TEXT("%s (%d)"), SnkText(ESnorkelerText::EditorUndo), static_cast<int32>(Editor.UndoCount()))
			: FString(SnkText(ESnorkelerText::EditorUndo));
		const FString WhiteLbl = FString::Printf(TEXT("%s (%d)"), SnkText(ESnorkelerText::EditorAddWhite), WhiteCount);
		const FString BlackLbl = FString::Printf(TEXT("%s (%d)"), SnkText(ESnorkelerText::EditorAddBlack), BlackCount);

		const float W = (AreaW - Gap * 6.f) / 7.f;
		float X = AreaLeft;
		AddBtn(Btn_Back, X, TopY, W, BtnH, SnkText(ESnorkelerText::MenuBack), FLinearColor(0.32f, 0.12f, 0.12f, 0.92f));
		X += W + Gap;
		AddBtn(Btn_Undo, X, TopY, W, BtnH, UndoLbl, FLinearColor(0.06f, 0.13f, 0.20f, 0.90f), false, !Editor.CanUndo());
		X += W + Gap;
		AddBtn(Btn_AddWhite, X, TopY, W, BtnH, WhiteLbl, FLinearColor(0.14f, 0.26f, 0.34f, 0.92f), false, WhiteCount >= UwhScenario::kMaxTeamSwimmers);
		X += W + Gap;
		AddBtn(Btn_AddBlack, X, TopY, W, BtnH, BlackLbl, FLinearColor(0.10f, 0.12f, 0.18f, 0.94f), false, BlackCount >= UwhScenario::kMaxTeamSwimmers);
		X += W + Gap;
		AddBtn(Btn_ExportSpec, X, TopY, W, BtnH, SnkText(ESnorkelerText::EditorExportSpec));
		X += W + Gap;
		AddBtn(Btn_Save, X, TopY, W, BtnH, SnkText(ESnorkelerText::EditorSave), FLinearColor(0.10f, 0.34f, 0.50f, 0.95f));
		X += W + Gap;
		AddBtn(Btn_TryIt, X, TopY, W, BtnH, SnkText(ESnorkelerText::EditorTryIt), FLinearColor(0.10f, 0.44f, 0.24f, 0.96f));
	}

	// ---- Bottom panel: Selected Swimmer OR Scenario Settings ----------------
	const UwhScenario::Swimmer* Sel = Editor.FindSwimmer(St.selected_id);
	const float BotY = ViewportFullY - SafeBottom - BtnH - 6.f * PointPx;

	if (Sel)
	{
		// Row 1 (bottom): POS, BOTTOM/SURFACE, PUCK, REMOVE, DONE.
		const float W1 = (AreaW - Gap * 4.f) / 5.f;
		float X = AreaLeft;
		const FString PosLbl = FString::Printf(TEXT("%s: %s"), SnkText(ESnorkelerText::EditorPos), *StdToF(Sel->pos));
		AddBtn(Btn_SwimmerPos, X, BotY, W1, BtnH, PosLbl);
		X += W1 + Gap;
		AddBtn(Btn_SwimmerDepth, X, BotY, W1, BtnH,
			Sel->down ? SnkText(ESnorkelerText::EditorBottom) : SnkText(ESnorkelerText::EditorSurface),
			FLinearColor(0.06f, 0.13f, 0.20f, 0.90f), Sel->down);
		X += W1 + Gap;
		const bool bHasPuck = (St.carrier_id == Sel->id);
		AddBtn(Btn_SwimmerPuck, X, BotY, W1, BtnH, SnkText(ESnorkelerText::EditorHasPuck),
			FLinearColor(0.06f, 0.13f, 0.20f, 0.90f), bHasPuck);
		X += W1 + Gap;
		const bool bCanRemove = Editor.CountTeam(Sel->is_opponent) > UwhScenario::kMinTeamSwimmers;
		AddBtn(Btn_SwimmerRemove, X, BotY, W1, BtnH, SnkText(ESnorkelerText::EditorRemove),
			FLinearColor(0.42f, 0.12f, 0.12f, 0.92f), false, !bCanRemove);
		X += W1 + Gap;
		AddBtn(Btn_SwimmerDone, X, BotY, W1, BtnH, SnkText(ESnorkelerText::EditorDone),
			FLinearColor(0.10f, 0.34f, 0.50f, 0.95f));

		// Row 2 (above Row 1, attacking side only): first-phase job chips.
		if (!Sel->is_opponent)
		{
			const float Row2Y = BotY - BtnH - Gap;
			const bool bShowExtra = (Sel->job == UwhScenario::SwimmerJob::GoTo || Sel->job == UwhScenario::SwimmerJob::PassTo);
			const int32 NumCols = bShowExtra ? 7 : 6;
			const float W2 = (AreaW - Gap * (NumCols - 1)) / NumCols;
			float X2 = AreaLeft;

			AddBtn(Btn_JobNormal, X2, Row2Y, W2, BtnH, SnkText(ESnorkelerText::EditorJobNormal),
				FLinearColor(0.06f, 0.13f, 0.20f, 0.90f), Sel->job == UwhScenario::SwimmerJob::Normal);
			X2 += W2 + Gap;
			AddBtn(Btn_JobHold, X2, Row2Y, W2, BtnH, SnkText(ESnorkelerText::EditorJobHold),
				FLinearColor(0.06f, 0.13f, 0.20f, 0.90f), Sel->job == UwhScenario::SwimmerJob::Hold);
			X2 += W2 + Gap;
			AddBtn(Btn_JobGoTo, X2, Row2Y, W2, BtnH, SnkText(ESnorkelerText::EditorJobGoTo),
				FLinearColor(0.06f, 0.13f, 0.20f, 0.90f), Sel->job == UwhScenario::SwimmerJob::GoTo);
			X2 += W2 + Gap;
			AddBtn(Btn_JobChase, X2, Row2Y, W2, BtnH, SnkText(ESnorkelerText::EditorJobChase),
				FLinearColor(0.06f, 0.13f, 0.20f, 0.90f), Sel->job == UwhScenario::SwimmerJob::ChasePuck);
			X2 += W2 + Gap;
			AddBtn(Btn_JobCarry, X2, Row2Y, W2, BtnH, SnkText(ESnorkelerText::EditorJobCarry),
				FLinearColor(0.06f, 0.13f, 0.20f, 0.90f), Sel->job == UwhScenario::SwimmerJob::CarryToGoal);
			X2 += W2 + Gap;
			const bool bCanPass = Editor.CountTeam(false) >= 2;
			AddBtn(Btn_JobPass, X2, Row2Y, W2, BtnH, SnkText(ESnorkelerText::EditorJobPass),
				FLinearColor(0.06f, 0.13f, 0.20f, 0.90f), Sel->job == UwhScenario::SwimmerJob::PassTo, !bCanPass);
			X2 += W2 + Gap;

			if (Sel->job == UwhScenario::SwimmerJob::GoTo)
			{
				AddBtn(Btn_JobTapPoint, X2, Row2Y, W2, BtnH, SnkText(ESnorkelerText::EditorTapPoint),
					FLinearColor(0.18f, 0.36f, 0.16f, 0.95f), bPickingGoToTarget);
			}
			else if (Sel->job == UwhScenario::SwimmerJob::PassTo)
			{
				const FString ToLbl = FString::Printf(TEXT("%s: %s"), SnkText(ESnorkelerText::EditorPassTo), *StdToF(Sel->pass_target));
				AddBtn(Btn_JobPassTarget, X2, Row2Y, W2, BtnH, ToLbl, FLinearColor(0.18f, 0.36f, 0.16f, 0.95f));
			}
		}
	}
	else
	{
		// Scenario settings row (6 equal 44 pt buttons).
		const float W = (AreaW - Gap * 5.f) / 6.f;
		float X = AreaLeft;
		const FString AtkLbl = FString::Printf(TEXT("%s: %s"), SnkText(ESnorkelerText::EditorAttack),
			St.attacking_black ? SnkText(ESnorkelerText::TeamBlack) : SnkText(ESnorkelerText::TeamWhite));
		const FString FormLbl = FString::Printf(TEXT("%s: %s"), SnkText(ESnorkelerText::EditorFormation), *StdToF(St.formation));
		const FString OppLbl = FString::Printf(TEXT("%s: %s"), SnkText(ESnorkelerText::EditorOpponents), LocalizedOppMode(St.opponents));
		const FString BrLbl = FString::Printf(TEXT("%s: %s"), SnkText(ESnorkelerText::EditorBreath), LocalizedBreathMode(St.breath));
		const FString RefLbl = FString::Printf(TEXT("%s: %d"), SnkText(ESnorkelerText::EditorRefs), St.referees);
		const FString LenLbl = FString::Printf(TEXT("%s: %ds"), SnkText(ESnorkelerText::EditorLength), St.seconds);

		AddBtn(Btn_AttackTeam, X, BotY, W, BtnH, AtkLbl); X += W + Gap;
		AddBtn(Btn_Formation, X, BotY, W, BtnH, FormLbl); X += W + Gap;
		AddBtn(Btn_Opponents, X, BotY, W, BtnH, OppLbl); X += W + Gap;
		AddBtn(Btn_Breath, X, BotY, W, BtnH, BrLbl); X += W + Gap;
		AddBtn(Btn_Referees, X, BotY, W, BtnH, RefLbl); X += W + Gap;
		AddBtn(Btn_Length, X, BotY, W, BtnH, LenLbl);
	}
}

void FUwhScenarioEditorUI::DrawButton(UCanvas* Canvas, UFont* Font, const FUwhEditorButton& Btn, float PointPx) const
{
	// Btn.Rect is in full-viewport pixels; subtract LastCanvasOrigin to paint on the safe-zone-shifted Canvas.
	const float X = static_cast<float>(Btn.Rect.Min.X - LastCanvasOrigin.X);
	const float Y = static_cast<float>(Btn.Rect.Min.Y - LastCanvasOrigin.Y);
	const float W = static_cast<float>(Btn.Rect.Max.X - Btn.Rect.Min.X);
	const float H = static_cast<float>(Btn.Rect.Max.Y - Btn.Rect.Min.Y);

	// Fill + crisp 1.5 px border.
	FCanvasTileItem FillItem(FVector2D(X, Y), FVector2D(W, H), Btn.Fill);
	FillItem.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(FillItem);

	const float B = FMath::Max(1.f, 1.5f * PointPx);
	FCanvasTileItem TopB(FVector2D(X, Y), FVector2D(W, B), Btn.Border);
	FCanvasTileItem BotB(FVector2D(X, Y + H - B), FVector2D(W, B), Btn.Border);
	FCanvasTileItem LftB(FVector2D(X, Y), FVector2D(B, H), Btn.Border);
	FCanvasTileItem RgtB(FVector2D(X + W - B, Y), FVector2D(B, H), Btn.Border);
	for (FCanvasTileItem* Edge : { &TopB, &BotB, &LftB, &RgtB })
	{
		Edge->BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(*Edge);
	}

	// Auto-scale label to fit inside button width without clipping.
	float BaseScale = 0.72f * PointPx;
	float TextW = 0.f, TextH = 0.f;
	Canvas->TextSize(Font, Btn.Label, TextW, TextH, BaseScale, BaseScale);
	const float MaxW = FMath::Max(8.f, W - 8.f * PointPx);
	if (TextW > MaxW && TextW > 1.f)
	{
		const float Shrink = MaxW / TextW;
		BaseScale *= Shrink;
		TextW *= Shrink;
		TextH *= Shrink;
	}

	FCanvasTextItem TextItem(
		FVector2D(X + (W - TextW) * 0.5f, Y + (H - TextH) * 0.5f),
		FText::FromString(Btn.Label), Font, Btn.TextColor);
	TextItem.Scale = FVector2D(BaseScale, BaseScale);
	TextItem.EnableShadow(FLinearColor(0.f, 0.f, 0.f, 0.85f));
	Canvas->DrawItem(TextItem);
}

void FUwhScenarioEditorUI::DrawDashedLine(UCanvas* Canvas, FVector2D A, FVector2D B,
	FLinearColor Color, float Thickness, float Dash, float Gap) const
{
	const FVector2D Delta = B - A;
	const float Len = Delta.Size();
	if (Len < 1.f) { return; }
	const FVector2D Dir = Delta / Len;
	float Pos = 0.f;
	while (Pos < Len)
	{
		const float End = FMath::Min(Len, Pos + Dash);
		FCanvasLineItem Line(A + Dir * Pos, A + Dir * End);
		Line.SetColor(Color);
		Line.LineThickness = Thickness;
		Canvas->DrawItem(Line);
		Pos = End + Gap;
	}
}

void FUwhScenarioEditorUI::DrawCircle(UCanvas* Canvas, FVector2D Center, float Radius,
	FLinearColor Fill, FLinearColor Border, float BorderThick, bool bDashedBorder) const
{
	const int32 Steps = FMath::Clamp(FMath::RoundToInt(Radius), 8, 40);
	for (int32 i = -Steps; i <= Steps; ++i)
	{
		const float YOff = (static_cast<float>(i) / static_cast<float>(Steps)) * Radius;
		const float HalfW = FMath::Sqrt(FMath::Max(0.f, Radius * Radius - YOff * YOff));
		const float BandH = (Radius / static_cast<float>(Steps)) * 1.15f;
		FCanvasTileItem Band(FVector2D(Center.X - HalfW, Center.Y + YOff - BandH * 0.5f),
			FVector2D(HalfW * 2.f, BandH), Fill);
		Band.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Band);
	}

	const int32 Segs = 24;
	for (int32 i = 0; i < Segs; ++i)
	{
		if (bDashedBorder && (i % 2 == 1)) { continue; }
		const float A0 = (2.f * PI * i) / Segs;
		const float A1 = (2.f * PI * (i + 1)) / Segs;
		FCanvasLineItem Seg(
			Center + FVector2D(FMath::Cos(A0), FMath::Sin(A0)) * Radius,
			Center + FVector2D(FMath::Cos(A1), FMath::Sin(A1)) * Radius);
		Seg.SetColor(Border);
		Seg.LineThickness = BorderThick;
		Canvas->DrawItem(Seg);
	}
}

void FUwhScenarioEditorUI::DrawCourtOverlay(ASnorkelerPlayerController* PC, UCanvas* Canvas, UFont* Font, float PointPx) const
{
	const UwhScenario::State& St = Editor.GetState();
	auto ToCanvas = [this](const FVector2D& ViewportPos) -> FVector2D
	{
		return ViewportPos - LastCanvasOrigin;
	};

	// 1. Court outline, both goals (u=0 own goal, u=1 target goal), and attacking direction chevron.
	FVector2D C00, C10, C11, C01;
	if (CourtUVToScreen(PC, 0.0, 0.0, C00) && CourtUVToScreen(PC, 1.0, 0.0, C10) &&
		CourtUVToScreen(PC, 1.0, 1.0, C11) && CourtUVToScreen(PC, 0.0, 1.0, C01))
	{
		const FVector2D P00 = ToCanvas(C00), P10 = ToCanvas(C10), P11 = ToCanvas(C11), P01 = ToCanvas(C01);
		const FLinearColor CourtBorder(0.55f, 0.88f, 1.f, 0.72f);
		const float T = FMath::Max(1.5f, 2.f * PointPx);
		for (const TPair<FVector2D, FVector2D>& Edge : {
			TPair<FVector2D, FVector2D>(P00, P10),
			TPair<FVector2D, FVector2D>(P10, P11),
			TPair<FVector2D, FVector2D>(P11, P01),
			TPair<FVector2D, FVector2D>(P01, P00) })
		{
			FCanvasLineItem L(Edge.Key, Edge.Value);
			L.SetColor(CourtBorder);
			L.LineThickness = T;
			Canvas->DrawItem(L);
		}

		// Highlight both goal troughs (3 m wide centered on each goal line, v in [0.40, 0.60]).
		auto DrawGoalMarker = [&](double GoalU, double InwardDir, FLinearColor GoalCol)
		{
			FVector2D GA, GB, GC, GD;
			if (CourtUVToScreen(PC, GoalU, 0.40, GA) && CourtUVToScreen(PC, GoalU, 0.60, GB) &&
				CourtUVToScreen(PC, GoalU + InwardDir * 0.025, 0.60, GC) && CourtUVToScreen(PC, GoalU + InwardDir * 0.025, 0.40, GD))
			{
				const FVector2D A = ToCanvas(GA), B = ToCanvas(GB), C = ToCanvas(GC), D = ToCanvas(GD);
				const float GT = FMath::Max(2.f, 3.f * PointPx);
				for (const TPair<FVector2D, FVector2D>& E : {
					TPair<FVector2D, FVector2D>(A, B),
					TPair<FVector2D, FVector2D>(B, C),
					TPair<FVector2D, FVector2D>(C, D),
					TPair<FVector2D, FVector2D>(D, A) })
				{
					FCanvasLineItem GL(E.Key, E.Value);
					GL.SetColor(GoalCol);
					GL.LineThickness = GT;
					Canvas->DrawItem(GL);
				}
			}
		};
		DrawGoalMarker(0.0, +1.0, FLinearColor(0.55f, 0.85f, 1.f, 0.92f));  // own goal
		DrawGoalMarker(1.0, -1.0, FLinearColor(1.0f, 0.80f, 0.22f, 0.96f)); // target goal

		// Attack arrow along centre line.
		FVector2D Mid0, Mid1;
		if (CourtUVToScreen(PC, 0.42, 0.50, Mid0) && CourtUVToScreen(PC, 0.58, 0.50, Mid1))
		{
			const FVector2D A = ToCanvas(Mid0), B = ToCanvas(Mid1);
			const FLinearColor ArrowCol(0.35f, 0.92f, 0.65f, 0.60f);
			FCanvasLineItem Shaft(A, B);
			Shaft.SetColor(ArrowCol);
			Shaft.LineThickness = 2.5f * PointPx;
			Canvas->DrawItem(Shaft);
			const FVector2D Dir = (B - A).GetSafeNormal();
			const FVector2D Perp(-Dir.Y, Dir.X);
			FCanvasLineItem H1(B, B - Dir * 10.f * PointPx + Perp * 7.f * PointPx);
			FCanvasLineItem H2(B, B - Dir * 10.f * PointPx - Perp * 7.f * PointPx);
			H1.SetColor(ArrowCol); H1.LineThickness = 2.5f * PointPx;
			H2.SetColor(ArrowCol); H2.LineThickness = 2.5f * PointPx;
			Canvas->DrawItem(H1);
			Canvas->DrawItem(H2);
		}
	}

	// 2. Draw job intent arrows behind swimmer markers.
	for (const UwhScenario::Swimmer& Sw : St.swimmers)
	{
		if (Sw.is_opponent) { continue; }
		FVector2D FromVP;
		if (!CourtUVToScreen(PC, Sw.u, Sw.v, FromVP)) { continue; }

		FVector2D ToVP = FVector2D::ZeroVector;
		bool bHasArrow = false;
		FLinearColor ArrowCol(0.95f, 0.82f, 0.25f, 0.90f);

		if (Sw.job == UwhScenario::SwimmerJob::GoTo)
		{
			bHasArrow = CourtUVToScreen(PC, Sw.target_u, Sw.target_v, ToVP);
			ArrowCol = FLinearColor(0.35f, 0.95f, 0.55f, 0.92f);
		}
		else if (Sw.job == UwhScenario::SwimmerJob::CarryToGoal)
		{
			bHasArrow = CourtUVToScreen(PC, 0.96, 0.50, ToVP);
			ArrowCol = FLinearColor(1.0f, 0.68f, 0.22f, 0.92f);
		}
		else if (Sw.job == UwhScenario::SwimmerJob::ChasePuck)
		{
			bHasArrow = CourtUVToScreen(PC, St.puck_u, St.puck_v, ToVP);
			ArrowCol = FLinearColor(0.98f, 0.45f, 0.70f, 0.88f);
		}
		else if (Sw.job == UwhScenario::SwimmerJob::PassTo && !Sw.pass_target.empty())
		{
			for (const UwhScenario::Swimmer& Mate : St.swimmers)
			{
				if (!Mate.is_opponent && Mate.pos == Sw.pass_target)
				{
					bHasArrow = CourtUVToScreen(PC, Mate.u, Mate.v, ToVP);
					ArrowCol = FLinearColor(0.42f, 0.86f, 1.0f, 0.92f);
					break;
				}
			}
		}

		if (bHasArrow)
		{
			const FVector2D From = ToCanvas(FromVP);
			const FVector2D To = ToCanvas(ToVP);
			DrawDashedLine(Canvas, From, To, ArrowCol, 2.2f * PointPx, 9.f * PointPx, 5.f * PointPx);
			DrawCircle(Canvas, To, 5.f * PointPx, ArrowCol, FLinearColor::White, 1.f);
		}
	}

	// 3. Draw swimmers.
	const float SwRadius = FMath::Max(16.f * PointPx, 14.f);
	for (const UwhScenario::Swimmer& Sw : St.swimmers)
	{
		FVector2D PosVP;
		if (!CourtUVToScreen(PC, Sw.u, Sw.v, PosVP)) { continue; }
		const FVector2D Pos = ToCanvas(PosVP);

		const bool bIsBlackTeam = (Sw.is_opponent != St.attacking_black);
		const bool bSelected = (St.selected_id == Sw.id);
		const FLinearColor Fill = bIsBlackTeam
			? FLinearColor(0.08f, 0.10f, 0.15f, 0.95f)
			: FLinearColor(0.90f, 0.95f, 0.98f, 0.95f);
		const FLinearColor Border = bSelected
			? FLinearColor(1.0f, 0.82f, 0.18f, 1.0f)
			: (bIsBlackTeam ? FLinearColor(0.55f, 0.72f, 0.95f, 0.95f) : FLinearColor(0.12f, 0.30f, 0.45f, 0.95f));
		const FLinearColor LabelCol = bIsBlackTeam
			? FLinearColor(0.95f, 0.97f, 1.f, 1.f)
			: FLinearColor(0.05f, 0.10f, 0.16f, 1.f);

		if (bSelected)
		{
			DrawCircle(Canvas, Pos, SwRadius + 5.f * PointPx, FLinearColor(1.f, 0.82f, 0.18f, 0.22f),
				FLinearColor(1.f, 0.82f, 0.18f, 0.95f), 2.5f * PointPx);
		}
		DrawCircle(Canvas, Pos, SwRadius, Fill, Border, (bSelected ? 3.f : 2.f) * PointPx, !Sw.down);

		const FString PosStr = StdToF(Sw.pos);
		const float Scale = 0.68f * PointPx;
		float TW = 0.f, TH = 0.f;
		Canvas->TextSize(Font, PosStr, TW, TH, Scale, Scale);
		FCanvasTextItem Txt(FVector2D(Pos.X - TW * 0.5f, Pos.Y - TH * 0.5f), FText::FromString(PosStr), Font, LabelCol);
		Txt.Scale = FVector2D(Scale, Scale);
		Canvas->DrawItem(Txt);

		// Depth/job tag: place ABOVE marker if beneath would cross the bottom panel free edge.
		FString SubTag = Sw.down ? TEXT("") : SnkText(ESnorkelerText::EditorSurface);
		if (!Sw.is_opponent && Sw.job != UwhScenario::SwimmerJob::Normal)
		{
			if (!SubTag.IsEmpty()) { SubTag += TEXT(" "); }
			SubTag += LocalizedJob(Sw.job);
		}
		if (!SubTag.IsEmpty())
		{
			const float SScale = 0.52f * PointPx;
			float STW = 0.f, STH = 0.f;
			Canvas->TextSize(Font, SubTag, STW, STH, SScale, SScale);
			const bool bPlaceAbove = LastFreeCourtRect.bIsValid
				&& (PosVP.Y + SwRadius + STH + 6.f * PointPx > LastFreeCourtRect.Max.Y);
			const float TagY = bPlaceAbove
				? (Pos.Y - SwRadius - STH - 5.f * PointPx)
				: (Pos.Y + SwRadius + 2.f * PointPx);
			FCanvasTileItem TagBg(FVector2D(Pos.X - STW * 0.5f - 3.f * PointPx, TagY),
				FVector2D(STW + 6.f * PointPx, STH + 2.f * PointPx), FLinearColor(0.02f, 0.05f, 0.09f, 0.82f));
			TagBg.BlendMode = SE_BLEND_Translucent;
			Canvas->DrawItem(TagBg);
			FCanvasTextItem TagTxt(FVector2D(Pos.X - STW * 0.5f, TagY + 1.f * PointPx),
				FText::FromString(SubTag), Font, FLinearColor(0.88f, 0.96f, 1.f, 0.95f));
			TagTxt.Scale = FVector2D(SScale, SScale);
			Canvas->DrawItem(TagTxt);
		}
	}

	// 4. Draw puck marker (slightly ahead of carrier nose so position label stays crisp).
	{
		const double DrawPuckU = (St.carrier_id > 0) ? FMath::Clamp(St.puck_u + 0.022, 0.02, 0.98) : St.puck_u;
		FVector2D PuckVP;
		if (CourtUVToScreen(PC, DrawPuckU, St.puck_v, PuckVP))
		{
			const FVector2D PuckPos = ToCanvas(PuckVP);
			const bool bPuckSel = (St.selected_id == -2);
			const float PR = FMath::Max(9.f * PointPx, 8.f);
			DrawCircle(Canvas, PuckPos, PR,
				FLinearColor(0.95f, 0.20f, 0.52f, 0.98f),
				bPuckSel ? FLinearColor(1.f, 0.92f, 0.30f, 1.f) : FLinearColor::White,
				(bPuckSel ? 3.f : 1.8f) * PointPx);
		}
	}
}

void FUwhScenarioEditorUI::DrawSaveDialog(ASnorkelerPlayerController* PC, UCanvas* Canvas, UFont* Font,
	float ViewportFullX, float ViewportFullY,
	float PointPx, float SafeLeft, float SafeTop, float SafeRight, float SafeBottom)
{
	// Dim full viewport including safe-zone margins.
	FCanvasTileItem Dim(FVector2D(-LastCanvasOrigin.X - 4.f, -LastCanvasOrigin.Y - 4.f),
		FVector2D(ViewportFullX + 8.f, ViewportFullY + 8.f), FLinearColor(0.01f, 0.03f, 0.06f, 0.68f));
	Dim.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Dim);

	const float AreaLeft = SafeLeft + 6.f * PointPx;
	const float AreaRight = ViewportFullX - SafeRight - 6.f * PointPx;
	const float AreaW = FMath::Max(200.f * PointPx, AreaRight - AreaLeft);
	const bool bShowTouchKeys = ShouldShowTouchKeyboard(PC);
	const float Pad = 10.f * PointPx;
	const float KeyGap = 3.f * PointPx;
	const float KeyH = 44.f * PointPx;
	const float BtnH = 44.f * PointPx;
	const float CardW = FMath::Min(AreaW, bShowTouchKeys ? 600.f * PointPx : 420.f * PointPx);
	const float KeysBlockH = bShowTouchKeys ? (4.f * KeyH + 3.f * KeyGap + 8.f * PointPx) : 0.f;
	const float CardH = bShowTouchKeys ? (98.f * PointPx + KeysBlockH + BtnH + Pad * 2.f) : 190.f * PointPx;
	const float CardX = AreaLeft + (AreaW - CardW) * 0.5f - static_cast<float>(LastCanvasOrigin.X);
	const float CardY = FMath::Clamp(
		SafeTop + ((ViewportFullY - SafeTop - SafeBottom) - CardH) * 0.5f,
		SafeTop + 4.f * PointPx,
		FMath::Max(SafeTop + 4.f * PointPx, ViewportFullY - SafeBottom - CardH - 4.f * PointPx))
		- static_cast<float>(LastCanvasOrigin.Y);

	FCanvasTileItem Card(FVector2D(CardX, CardY), FVector2D(CardW, CardH), FLinearColor(0.04f, 0.10f, 0.16f, 0.97f));
	Card.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Card);

	const FString Title = Editor.IsShipped()
		? SnkText(ESnorkelerText::EditorSaveCopyTitle)
		: SnkText(ESnorkelerText::EditorSaveTitle);
	const float TScale = 0.88f * PointPx;
	FCanvasTextItem TitleItem(FVector2D(CardX + 12.f * PointPx, CardY + 8.f * PointPx),
		FText::FromString(Title), Font, FLinearColor(0.96f, 0.99f, 1.f, 1.f));
	TitleItem.Scale = FVector2D(TScale, TScale);
	Canvas->DrawItem(TitleItem);

	const float HScale = 0.60f * PointPx;
	FCanvasTextItem HintItem(FVector2D(CardX + 12.f * PointPx, CardY + 32.f * PointPx),
		FText::FromString(SnkText(ESnorkelerText::EditorSaveNameHint)), Font, FLinearColor(0.72f, 0.84f, 0.94f, 0.95f));
	HintItem.Scale = FVector2D(HScale, HScale);
	Canvas->DrawItem(HintItem);

	// Input box.
	const float BoxX = CardX + 12.f * PointPx;
	const float BoxY = CardY + 52.f * PointPx;
	const float BoxW = CardW - 24.f * PointPx;
	const float BoxH = 38.f * PointPx;
	FCanvasTileItem BoxBg(FVector2D(BoxX, BoxY), FVector2D(BoxW, BoxH), FLinearColor(0.02f, 0.05f, 0.09f, 0.98f));
	BoxBg.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(BoxBg);

	const FString Shown = SaveNameInput + TEXT("_");
	const float IScale = 0.82f * PointPx;
	FCanvasTextItem InputTxt(FVector2D(BoxX + 8.f * PointPx, BoxY + 8.f * PointPx),
		FText::FromString(Shown), Font, FLinearColor(1.f, 0.95f, 0.65f, 1.f));
	InputTxt.Scale = FVector2D(IScale, IScale);
	Canvas->DrawItem(InputTxt);
}

void FUwhScenarioEditorUI::DrawUnsavedDialog(UCanvas* Canvas, UFont* Font, float ViewportFullX, float ViewportFullY, float PointPx)
{
	FCanvasTileItem Dim(FVector2D(-LastCanvasOrigin.X - 4.f, -LastCanvasOrigin.Y - 4.f),
		FVector2D(ViewportFullX + 8.f, ViewportFullY + 8.f), FLinearColor(0.01f, 0.03f, 0.06f, 0.68f));
	Dim.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Dim);

	const float CardW = FMath::Min(ViewportFullX - 40.f * PointPx, 380.f * PointPx);
	const float CardH = 132.f * PointPx;
	const float CardX = (ViewportFullX - CardW) * 0.5f - static_cast<float>(LastCanvasOrigin.X);
	const float CardY = (ViewportFullY - CardH) * 0.5f - static_cast<float>(LastCanvasOrigin.Y);

	FCanvasTileItem Card(FVector2D(CardX, CardY), FVector2D(CardW, CardH), FLinearColor(0.04f, 0.10f, 0.16f, 0.97f));
	Card.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Card);

	const FString Prompt = SnkText(ESnorkelerText::EditorUnsavedPrompt);
	float Scale = 0.78f * PointPx;
	float TW = 0.f, TH = 0.f;
	Canvas->TextSize(Font, Prompt, TW, TH, Scale, Scale);
	const float MaxW = CardW - 24.f * PointPx;
	if (TW > MaxW && TW > 1.f) { Scale *= MaxW / TW; TW = MaxW; }

	FCanvasTextItem Txt(FVector2D(CardX + (CardW - TW) * 0.5f, CardY + 24.f * PointPx),
		FText::FromString(Prompt), Font, FLinearColor(1.f, 0.92f, 0.65f, 1.f));
	Txt.Scale = FVector2D(Scale, Scale);
	Canvas->DrawItem(Txt);
}

void FUwhScenarioEditorUI::Draw(ASnorkelerPlayerController* PC, UCanvas* Canvas, UFont* Font,
	FVector2D CanvasOrigin, float ViewportFullX, float ViewportFullY,
	float PointPx, float SafeLeft, float SafeTop, float SafeRight, float SafeBottom)
{
	if (!bOpen || !PC || !Canvas || !Font) { return; }

	LastCanvasOrigin = CanvasOrigin;
	bLastInputWasTouch = bLastInputWasTouch || PC->GetTouchState().bEnabled;

	// 1. Keep the overhead camera framed inside the free area between top & bottom bars.
	UpdateEditorCameraFit(PC, ViewportFullX, ViewportFullY, PointPx, SafeLeft, SafeTop, SafeRight, SafeBottom);

	// 2. Rebuild hit-tested buttons in full-viewport pixels for current viewport & safe area.
	RebuildButtons(PC, ViewportFullX, ViewportFullY, PointPx, SafeLeft, SafeTop, SafeRight, SafeBottom);

	// 3. Draw court overlay (boundaries, goals, attack direction, job arrows, swimmers, puck).
	DrawCourtOverlay(PC, Canvas, Font, PointPx);

	// 4. Informational banners below top bar (later phases kept / empty hint / pick target / status).
	const float AreaLeft = SafeLeft + 6.f * PointPx;
	const float AreaW = FMath::Max(200.f * PointPx, (ViewportFullX - SafeRight - 6.f * PointPx) - AreaLeft);
	float BannerY = SafeTop + 54.f * PointPx - static_cast<float>(LastCanvasOrigin.Y);
	auto DrawBanner = [&](const FString& Text, FLinearColor Bg, FLinearColor Fg)
	{
		float Scale = 0.66f * PointPx;
		float TW = 0.f, TH = 0.f;
		Canvas->TextSize(Font, Text, TW, TH, Scale, Scale);
		const float MaxW = AreaW - 20.f * PointPx;
		if (TW > MaxW && TW > 1.f) { Scale *= MaxW / TW; TW = MaxW; TH *= MaxW / TW; }
		const float BW = TW + 16.f * PointPx;
		const float BH = TH + 8.f * PointPx;
		const float BX = AreaLeft + (AreaW - BW) * 0.5f - static_cast<float>(LastCanvasOrigin.X);
		FCanvasTileItem Pill(FVector2D(BX, BannerY), FVector2D(BW, BH), Bg);
		Pill.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Pill);
		FCanvasTextItem Txt(FVector2D(BX + 8.f * PointPx, BannerY + 4.f * PointPx),
			FText::FromString(Text), Font, Fg);
		Txt.Scale = FVector2D(Scale, Scale);
		Canvas->DrawItem(Txt);
		BannerY += BH + 4.f * PointPx;
	};

	if (Editor.HasLaterPhases())
	{
		DrawBanner(SnkText(ESnorkelerText::EditorLaterPhasesKept),
			FLinearColor(0.08f, 0.18f, 0.28f, 0.88f), FLinearColor(0.85f, 0.95f, 1.f, 1.f));
	}
	if (Editor.GetState().swimmers.empty())
	{
		DrawBanner(SnkText(ESnorkelerText::EditorEmptyHint),
			FLinearColor(0.04f, 0.11f, 0.18f, 0.86f), FLinearColor(0.88f, 0.96f, 1.f, 1.f));
	}
	if (bPickingGoToTarget)
	{
		DrawBanner(SnkText(ESnorkelerText::EditorTapPoint),
			FLinearColor(0.14f, 0.36f, 0.16f, 0.92f), FLinearColor(0.95f, 1.f, 0.92f, 1.f));
	}
	if (!StatusMessage.IsEmpty() && FPlatformTime::Seconds() < StatusExpireTime)
	{
		DrawBanner(StatusMessage,
			bStatusIsError ? FLinearColor(0.45f, 0.10f, 0.10f, 0.92f) : FLinearColor(0.08f, 0.34f, 0.20f, 0.92f),
			FLinearColor::White);
	}

	// 5. Dialog backdrops (if any) before drawing buttons on top.
	if (bSaveDialogOpen)
	{
		DrawSaveDialog(PC, Canvas, Font, ViewportFullX, ViewportFullY, PointPx, SafeLeft, SafeTop, SafeRight, SafeBottom);
	}
	else if (bUnsavedDialogOpen)
	{
		DrawUnsavedDialog(Canvas, Font, ViewportFullX, ViewportFullY, PointPx);
	}

	// 6. Draw all interactive buttons.
	for (const FUwhEditorButton& Btn : Buttons)
	{
		DrawButton(Canvas, Font, Btn, PointPx);
	}
}
