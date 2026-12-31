// Underwater Hockey - VenueSmokeTest (Acceptance #1, #3, #4, #5 for Issue #21 part 3: Night & Natatorium).
// Kept in its own translation unit so SnorkelerPlayerController.cpp stays untouched.
#include "SnorkelerPlayerController.h"
#include "CoachCameraPawn.h"
#include "PoolSnorkeler.h"
#include "SnorkelerCharacter.h"
#include "SnorkelerGameMode.h"
#include "SnorkelerHUD.h"
#include "SnorkelerLocalization.h"
#include "SnorkelerMovementComponent.h"
#include "PuckActor.h"
#include "SnorkelerVenue.h"
#include "UwhReplaySubsystem.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/InstancedStaticMeshComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Containers/Ticker.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "HAL/FileManager.h"
#include "Misc/Paths.h"
#include "RHI.h"
#include "UnrealClient.h"

#if !UE_BUILD_SHIPPING

int32 ASnorkelerVenue::GetVisiblePartCountForTest(EUwhVenue ForVenue) const
{
	auto CountVis = [](const TArray<TObjectPtr<UInstancedStaticMeshComponent>>& Arr)
	{
		int32 N = 0;
		for (const UInstancedStaticMeshComponent* P : Arr)
		{
			if (IsValid(P) && P->IsVisible() && P->GetInstanceCount() > 0) { ++N; }
		}
		return N;
	};
	switch (ForVenue)
	{
	case EUwhVenue::Indoor:     return CountVis(IndoorParts);
	case EUwhVenue::Outdoor:    return CountVis(OutdoorParts);
	case EUwhVenue::Beach:      return CountVis(BeachParts);
	case EUwhVenue::Night:      return CountVis(NightParts) + CountVis(NightPoolParts);
	case EUwhVenue::Natatorium: return CountVis(NatatoriumParts);
	default: return 0;
	}
}

namespace
{
	void SnkVenuePoseCoachCam(ASnorkelerPlayerController* PC, const FVector& Loc, const FRotator& Rot)
	{
		if (!PC) { return; }
		PC->SetCoachCamera(ECoachCameraMode::Free);
		if (ACoachCameraPawn* Cam = PC->GetCoachCamera())
		{
			Cam->SetFreePose(Loc, Rot);
		}
	}

	APuckActor* SnkVenueFindPuck(UWorld* World)
	{
		for (TActorIterator<APuckActor> It(World); It; ++It)
		{
			if (IsValid(*It)) { return *It; }
		}
		return nullptr;
	}
}

#endif // !UE_BUILD_SHIPPING

void ASnorkelerPlayerController::VenueSmokeTest(const FString& Options)
{
#if UE_BUILD_SHIPPING
	(void)Options;
#else
	const bool bQuit = Options.Contains(TEXT("quit"), ESearchCase::IgnoreCase);
	const bool bStills = Options.Contains(TEXT("stills"), ESearchCase::IgnoreCase);
	const bool bFlashCheck = Options.Contains(TEXT("flashcheck"), ESearchCase::IgnoreCase);
	const bool bPerf = Options.Contains(TEXT("perfbench"), ESearchCase::IgnoreCase);
	const bool bTouch = Options.Contains(TEXT("touch"), ESearchCase::IgnoreCase);
	const bool bEs31 = GetWorld() && GetWorld()->GetFeatureLevel() <= ERHIFeatureLevel::ES3_1;
	const FString Prefix = bEs31 ? TEXT("es31_") : TEXT("pc_");

	if (bFlashCheck)
	{
		// Captures Outdoor settled, then frames 2, 6, 30 after Outdoor -> Night,
		// then frames 2, 6, 30 after Night -> Outdoor from night_deck_corner camera.
		struct FVenueFlashState
		{
			TWeakObjectPtr<ASnorkelerPlayerController> PC;
			bool bQuit = false;
			FString Prefix;
			int32 Stage = 0;
			int32 WaitFrames = 20;
		};
		TSharedRef<FVenueFlashState> F = MakeShared<FVenueFlashState>();
		F->PC = this;
		F->bQuit = bQuit;
		F->Prefix = Prefix;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([F](float) -> bool
		{
			ASnorkelerPlayerController* PC = F->PC.Get();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
			ASnorkelerVenue* Venue = World ? ASnorkelerVenue::FindOrSpawn(World) : nullptr;
			if (!PC || !World || !GM || !Venue) { if (F->bQuit) { FPlatformMisc::RequestExit(false); } return false; }
			if (F->WaitFrames > 0) { --F->WaitFrames; return true; }

			auto Snap = [&](const TCHAR* Name)
			{
				const FString Path = FPaths::ProjectSavedDir() / TEXT("Screenshots/WindowsEditor/Venues") / (F->Prefix + Name + TEXT(".png"));
				IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
				FScreenshotRequest::RequestScreenshot(Path, /*bShowUI=*/false, /*bAddUniqueSuffix=*/false);
				UE_LOG(LogSnorkeler, Log, TEXT("[VenueFlash] captured %s"), *Path);
			};

			const FVector CamLoc(-480.0, -460.0, 340.0);
			const FVector CamLook(2650.0, 1350.0, -30.0);
			if (F->Stage == 0)
			{
				PC->ConsoleCommand(TEXT("snorkeler.HudHide 1"));
				GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
				Venue->SetVenue(EUwhVenue::Outdoor, false);
				GM->StartSetup(EUwhGameSetup::FreeSwim);
				SnkVenuePoseCoachCam(PC, CamLoc, (CamLook - CamLoc).Rotation());
				F->Stage = 1;
				F->WaitFrames = 30;
				return true;
			}
			if (F->Stage == 1)
			{
				Snap(TEXT("flash_outdoor_settled"));
				F->Stage = 2;
				F->WaitFrames = 2;
				return true;
			}
			if (F->Stage == 2)
			{
				Venue->SetVenue(EUwhVenue::Night, false);
				F->Stage = 3;
				F->WaitFrames = 2;
				return true;
			}
			if (F->Stage == 3)
			{
				Snap(TEXT("flash_o2n_f2"));
				F->Stage = 4;
				F->WaitFrames = 4;
				return true;
			}
			if (F->Stage == 4)
			{
				Snap(TEXT("flash_o2n_f6"));
				F->Stage = 5;
				F->WaitFrames = 24;
				return true;
			}
			if (F->Stage == 5)
			{
				Snap(TEXT("flash_night_settled"));
				F->Stage = 6;
				F->WaitFrames = 2;
				return true;
			}
			if (F->Stage == 6)
			{
				Venue->SetVenue(EUwhVenue::Outdoor, false);
				F->Stage = 7;
				F->WaitFrames = 2;
				return true;
			}
			if (F->Stage == 7)
			{
				Snap(TEXT("flash_n2o_f2"));
				F->Stage = 8;
				F->WaitFrames = 4;
				return true;
			}
			if (F->Stage == 8)
			{
				Snap(TEXT("flash_n2o_f6"));
				F->Stage = 9;
				F->WaitFrames = 24;
				return true;
			}
			if (F->Stage == 9)
			{
				Snap(TEXT("flash_outdoor_settled2"));
				F->Stage = 10;
				F->WaitFrames = 3;
				return true;
			}
			PC->ConsoleCommand(TEXT("snorkeler.HudHide 0"));
			if (F->bQuit) { FPlatformMisc::RequestExit(false); }
			return false;
		}));
		return;
	}

	if (bPerf)
	{
		// 16 phases: 0..7 = 3v3 swimmer FPV (Outdoor, Indoor, Night, Natatorium x 2);
		//            8..15 = deck view (Outdoor, Indoor, Night, Natatorium x 2).
		// Each phase: 120-frame real pause, then 2000-frame average of frame time and draw calls.
		struct FVenuePerfState
		{
			TWeakObjectPtr<ASnorkelerPlayerController> PC;
			bool bQuit = false;
			int32 Phase = 0;
			int32 WaitFrames = 120;
			int32 Samples = 0;
			double SumMs = 0.0;
			int64 SumDC = 0;
			bool bConfigured = false;
		};
		TSharedRef<FVenuePerfState> B = MakeShared<FVenuePerfState>();
		B->PC = this;
		B->bQuit = bQuit;
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([B](float DeltaTime) -> bool
		{
			ASnorkelerPlayerController* PC = B->PC.Get();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
			ASnorkelerVenue* Venue = World ? ASnorkelerVenue::FindOrSpawn(World) : nullptr;
			if (!PC || !World || !GM || !Venue) { if (B->bQuit) { FPlatformMisc::RequestExit(false); } return false; }
			if (B->Phase >= 16) { if (B->bQuit) { FPlatformMisc::RequestExit(false); } return false; }

			static const EUwhVenue Order[4] = { EUwhVenue::Outdoor, EUwhVenue::Indoor, EUwhVenue::Night, EUwhVenue::Natatorium };
			const EUwhVenue V = Order[B->Phase % 4];
			const bool bDeckView = (B->Phase >= 8);

			if (!B->bConfigured)
			{
				if (B->Phase == 0)
				{
					GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
					GM->StartSetup(EUwhGameSetup::ThreeVThree);
					GM->OnBuzzer();
				}
				Venue->SetVenue(V, false);
				if (bDeckView)
				{
					const FVector Loc(-480.0, -460.0, 340.0);
					const FVector Look(2650.0, 1350.0, -30.0);
					SnkVenuePoseCoachCam(PC, Loc, (Look - Loc).Rotation());
				}
				else
				{
					PC->SetCoachCamera(ECoachCameraMode::Off);
					if (ASnorkelerCharacter* H = Cast<ASnorkelerCharacter>(PC->GetPawn()))
					{
						H->SetFirstPerson(true);
					}
				}
				B->bConfigured = true;
				B->WaitFrames = 120;
				B->Samples = 0;
				B->SumMs = 0.0;
				B->SumDC = 0;
				return true;
			}
			if (B->WaitFrames > 0) { --B->WaitFrames; return true; }

			B->SumMs += static_cast<double>(DeltaTime) * 1000.0;
			B->SumDC += GNumDrawCallsRHI[0];
			++B->Samples;
			if (B->Samples < 2000) { return true; }

			const double AvgMs = B->SumMs / 2000.0;
			const double AvgDC = static_cast<double>(B->SumDC) / 2000.0;
			UE_LOG(LogSnorkeler, Log, TEXT("[VenuePerf] phase=%d view=%s venue=%s round=%d frames=2000 frame_ms=%.3f draw_calls=%.1f"),
				B->Phase, bDeckView ? TEXT("deck") : TEXT("3v3_fpv"), ASnorkelerVenue::GetVenueToken(V),
				((B->Phase % 8) / 4) + 1, AvgMs, AvgDC);

			++B->Phase;
			B->bConfigured = false;
			if (B->Phase >= 16)
			{
				Venue->SetVenue(EUwhVenue::Outdoor, false);
				if (B->bQuit) { FPlatformMisc::RequestExit(false); }
				return false;
			}
			return true;
		}));
		return;
	}

	if (bStills)
	{
		struct FVenueStillsState
		{
			TWeakObjectPtr<ASnorkelerPlayerController> PC;
			bool bQuit = false;
			bool bTouch = false;
			FString Prefix;
			int32 ShotIdx = 0;
			int32 WaitFrames = 20;
			bool bPositioned = false;
			bool bPinPuckScene = false;
			TWeakObjectPtr<ASnorkelerCharacter> PinnedWhite;
			TWeakObjectPtr<ASnorkelerCharacter> PinnedBlack;
		};
		TSharedRef<FVenueStillsState> S = MakeShared<FVenueStillsState>();
		S->PC = this;
		S->bQuit = bQuit;
		S->bTouch = bTouch;
		S->Prefix = Prefix;

		// 28 shots:
		//  0..9  : Night 50m (deck_corner, from_stand, table_signal, overhead, underwater_along, fpv_wall, puck_3m, puck_6m, look_up, belt_cam)
		// 10..19 : Natatorium 50m (same 10 views)
		// 20..21 : Outdoor 50m (puck_3m, puck_6m - identical camera & players for contrast comparison)
		// 22..23 : 25 m pool (night_25m_deck, natatorium_25m_deck)
		// 24..27 : VENUE menu page (en_pc, de_pc, en_touch, de_touch)
		FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([S](float) -> bool
		{
			ASnorkelerPlayerController* PC = S->PC.Get();
			UWorld* World = PC ? PC->GetWorld() : nullptr;
			ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
			ASnorkelerVenue* Venue = World ? ASnorkelerVenue::FindOrSpawn(World) : nullptr;
			if (!PC || !World || !GM || !Venue) { if (S->bQuit) { FPlatformMisc::RequestExit(false); } return false; }

			auto PinPuckActors = [&]()
			{
				if (APuckActor* Puck = SnkVenueFindPuck(World))
				{
					Puck->ClearCarrier();
					Puck->SetActorLocation(FVector(2500.0, 1250.0, -296.0), false, nullptr, ETeleportType::TeleportPhysics);
				}
				if (ASnorkelerCharacter* W = S->PinnedWhite.Get())
				{
					W->SetAutoPilot(false);
					W->SetActorLocationAndRotation(FVector(2480.0, 1150.0, -258.0), FRotator(0.f, 50.f, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
					if (USnorkelerMovementComponent* MC = W->GetSnorkelerMovement())
					{
						MC->SetMovementMode(MOVE_Custom, SnorkelerMove::CMOVE_Underwater);
						MC->Velocity = FVector::ZeroVector;
					}
				}
				if (ASnorkelerCharacter* B = S->PinnedBlack.Get())
				{
					B->SetAutoPilot(false);
					B->SetActorLocationAndRotation(FVector(2520.0, 1350.0, -258.0), FRotator(0.f, -130.f, 0.f), false, nullptr, ETeleportType::TeleportPhysics);
					if (USnorkelerMovementComponent* MC = B->GetSnorkelerMovement())
					{
						MC->SetMovementMode(MOVE_Custom, SnorkelerMove::CMOVE_Underwater);
						MC->Velocity = FVector::ZeroVector;
					}
				}
			};

			if (S->bPositioned && S->bPinPuckScene)
			{
				PinPuckActors();
			}
			if (S->WaitFrames > 0 || (S->bPositioned && Venue->IsSkyCaptureFlushing()))
			{
				if (S->WaitFrames > 0) { --S->WaitFrames; }
				return true;
			}

			static const TCHAR* Names[28] = {
				TEXT("night_deck_corner"), TEXT("night_from_stand"), TEXT("night_table_signal"), TEXT("night_overhead"),
				TEXT("night_underwater_along"), TEXT("night_fpv_wall"), TEXT("night_puck_3m"), TEXT("night_puck_6m"),
				TEXT("night_look_up"), TEXT("night_belt_cam"),
				TEXT("natatorium_deck_corner"), TEXT("natatorium_from_stand"), TEXT("natatorium_table_signal"), TEXT("natatorium_overhead"),
				TEXT("natatorium_underwater_along"), TEXT("natatorium_fpv_wall"), TEXT("natatorium_puck_3m"), TEXT("natatorium_puck_6m"),
				TEXT("natatorium_look_up"), TEXT("natatorium_belt_cam"),
				TEXT("outdoor_puck_3m"), TEXT("outdoor_puck_6m"),
				TEXT("night_25m_deck"), TEXT("natatorium_25m_deck"),
				TEXT("menu_en_pc"), TEXT("menu_de_pc"), TEXT("menu_en_touch"), TEXT("menu_de_touch"),
			};

			if (S->ShotIdx >= 28)
			{
				USnorkelerLocalization::SetLanguage(ESnorkelerLanguage::English);
				PC->ConsoleCommand(TEXT("snorkeler.TouchControls 0"));
				PC->ConsoleCommand(TEXT("snorkeler.HudHide 0"));
				Venue->SetVenue(EUwhVenue::Outdoor, false);
				if (S->bQuit) { FPlatformMisc::RequestExit(false); }
				return false;
			}

			auto PosePuckScene = [&](double DistCm)
			{
				// Use ThreeVThree so there are White and Black AI bots in full kit (SetCoachCamera
				// parks and hides the human pawn, which previously left OneVOne with no visible White player).
				PC->SetCoachCamera(ECoachCameraMode::Off);
				GM->StartSetup(EUwhGameSetup::ThreeVThree);
				GM->OnBuzzer();
				const FVector Target(2500.0, 1250.0, -270.0);
				const FVector Loc(2500.0 - DistCm, 1250.0, -210.0);
				SnkVenuePoseCoachCam(PC, Loc, (Target - Loc).Rotation());

				S->PinnedWhite.Reset();
				S->PinnedBlack.Reset();
				for (TActorIterator<ASnorkelerCharacter> It(World); It; ++It)
				{
					ASnorkelerCharacter* C = *It;
					if (!IsValid(C) || C->IsPlayerControlled() || C->bSpectator) { continue; }
					if (!C->bReferee && C->GetTeam() == EUwhTeam::White && !S->PinnedWhite.IsValid())
					{
						S->PinnedWhite = C;
					}
					else if (!C->bReferee && C->GetTeam() == EUwhTeam::Black && !S->PinnedBlack.IsValid())
					{
						S->PinnedBlack = C;
					}
					else
					{
						// Move all extra bots and referees out of frame so only White, Black, and puck appear.
						C->SetAutoPilot(false);
						C->SetActorLocation(FVector(400.0, 200.0, -30.0), false, nullptr, ETeleportType::TeleportPhysics);
					}
				}
				S->bPinPuckScene = true;
				PinPuckActors();
			};

			if (!S->bPositioned)
			{
				S->bPinPuckScene = false;
				const int32 Idx = S->ShotIdx;
				if (Idx < 24)
				{
					PC->ConsoleCommand(TEXT("snorkeler.HudHide 1"));
					if (Idx == 0)
					{
						GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
						Venue->SetVenue(EUwhVenue::Night, false);
						GM->StartSetup(EUwhGameSetup::FreeSwim);
					}
					else if (Idx == 10)
					{
						GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
						Venue->SetVenue(EUwhVenue::Natatorium, false);
						GM->StartSetup(EUwhGameSetup::FreeSwim);
					}
					else if (Idx == 20)
					{
						GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
						Venue->SetVenue(EUwhVenue::Outdoor, false);
					}
					else if (Idx == 22)
					{
						PC->SetCoachCamera(ECoachCameraMode::Off);
						GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool25m, EUwhCourtSize::Club);
						Venue->SetVenue(EUwhVenue::Night, false);
						GM->StartSetup(EUwhGameSetup::FreeSwim);
					}
					else if (Idx == 23)
					{
						PC->SetCoachCamera(ECoachCameraMode::Off);
						GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool25m, EUwhCourtSize::Club);
						Venue->SetVenue(EUwhVenue::Natatorium, false);
						GM->StartSetup(EUwhGameSetup::FreeSwim);
					}

					const UwhCourt::CourtGeometry& CG = GM->GetCourtGeometry();
					const UwhCourt::Box3& PG = CG.pool;
					const int32 View = (Idx < 20) ? (Idx % 10) : -1;

					if (View == 0 || Idx == 22 || Idx == 23) // deck_corner (and 25m deck)
					{
						const FVector Loc(PG.min.x - 480.0, PG.min.y - 460.0, 340.0);
						const FVector Look(PG.Center().x + 150.0, PG.Center().y + 100.0, -30.0);
						SnkVenuePoseCoachCam(PC, Loc, (Look - Loc).Rotation());
					}
					else if (View == 1) // from_stand (in Night: looking across pool toward lit clubhouse; in Natatorium: from north stand)
					{
						if (Idx < 10)
						{
							const FVector Loc(3200.0, 2950.0, 460.0);
							const FVector Look(-1950.0, 1250.0, 160.0);
							SnkVenuePoseCoachCam(PC, Loc, (Look - Loc).Rotation());
						}
						else
						{
							const FVector Loc(1400.0, 4200.0, 560.0);
							const FVector Look(3000.0, 1100.0, 120.0);
							SnkVenuePoseCoachCam(PC, Loc, (Look - Loc).Rotation());
						}
					}
					else if (View == 2) // table_signal
					{
						const FVector Loc(CG.ref_table_spot.x + 760.0, PG.min.y + 380.0, 250.0);
						const FVector Look(CG.ref_table_spot.x + 180.0, CG.ref_table_spot.y + 80.0, 95.0);
						SnkVenuePoseCoachCam(PC, Loc, (Look - Loc).Rotation());
					}
					else if (View == 3) // overhead below roof
					{
						const double Z = (Idx >= 10 && Idx < 20) ? 1380.0 : 2500.0;
						SnkVenuePoseCoachCam(PC, FVector(PG.Center().x, PG.Center().y, Z), FRotator(-89.5f, -90.f, 0.f));
					}
					else if (View == 4) // underwater_along
					{
						SnkVenuePoseCoachCam(PC, FVector(1200.0, 1250.0, -155.0), FRotator(-4.f, 0.f, 0.f));
					}
					else if (View == 5) // fpv_wall
					{
						PC->SetCoachCamera(ECoachCameraMode::Off);
						GM->StartSetup(EUwhGameSetup::FreeSwim);
						if (ASnorkelerCharacter* H = Cast<ASnorkelerCharacter>(PC->GetPawn()))
						{
							H->SetFirstPerson(true);
							H->SetActorLocation(FVector(PG.min.x + 120.0, PG.Center().y, -170.0), false, nullptr, ETeleportType::TeleportPhysics);
							H->SetActorRotation(FRotator(0.f, 0.f, 0.f));
							if (USnorkelerMovementComponent* HM = H->GetSnorkelerMovement())
							{
								HM->SetMovementMode(MOVE_Custom, SnorkelerMove::CMOVE_Underwater);
								HM->Velocity = FVector::ZeroVector;
							}
							PC->SetControlRotation(FRotator(-8.f, 0.f, 0.f));
						}
					}
					else if (View == 6 || Idx == 20) // puck_3m
					{
						PosePuckScene(300.0);
					}
					else if (View == 7 || Idx == 21) // puck_6m
					{
						PosePuckScene(600.0);
					}
					else if (View == 8) // look_up at surface
					{
						SnkVenuePoseCoachCam(PC, FVector(3400.0, 1250.0, -220.0), FRotator(48.f, 180.f, 0.f));
					}
					else if (View == 9) // belt_cam
					{
						PC->SetCoachCamera(ECoachCameraMode::Off);
						GM->StartSetup(EUwhGameSetup::CameraRig);
						GM->OnBuzzer();
					}
				}
				else
				{
					// Menu stills (24..27): VENUE page in EN & DE (longest), PC & touch
					PC->ConsoleCommand(TEXT("snorkeler.HudHide 0"));
					GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
					Venue->SetVenue(EUwhVenue::Natatorium, false);
					const bool bDe = (Idx == 25 || Idx == 27);
					const bool bT = (Idx >= 26);
					USnorkelerLocalization::SetLanguage(bDe ? ESnorkelerLanguage::German : ESnorkelerLanguage::English);
					PC->ConsoleCommand(bT ? TEXT("snorkeler.TouchControls 1") : TEXT("snorkeler.TouchControls 0"));
					PC->SetCoachCamera(ECoachCameraMode::Off);
					PC->OpenSettings();
				}

				S->bPositioned = true;
				const bool bSwitchedVenue = (Idx == 0 || Idx == 10 || Idx == 20 || Idx == 22 || Idx == 23 || Idx == 24);
				S->WaitFrames = bSwitchedVenue ? 30 : 18;
				return true;
			}

			const FString Path = FPaths::ProjectSavedDir() / TEXT("Screenshots/WindowsEditor/Venues") / (S->Prefix + Names[S->ShotIdx] + TEXT(".png"));
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(Path), true);
			FScreenshotRequest::RequestScreenshot(Path, /*bShowUI=*/true, /*bAddUniqueSuffix=*/false);
			UE_LOG(LogSnorkeler, Log, TEXT("[VenueStills] captured %s"), *Path);
			S->bPositioned = false;
			++S->ShotIdx;
			S->WaitFrames = 3;
			return true;
		}));
		return;
	}

	// Default: full VenueSmokeTest (Acceptance #1)
	struct FVenueSmokeState
	{
		TWeakObjectPtr<ASnorkelerPlayerController> PC;
		bool bQuit = false;
		bool bTouch = false;
		int32 Step = 0;
		int32 WaitFrames = 15;
		int32 PassCount = 0;
		int32 FailCount = 0;
		EUwhVenue OrigSavedVenue = EUwhVenue::Outdoor;

		void Check(bool bCond, const TCHAR* Label)
		{
			if (bCond) { ++PassCount; UE_LOG(LogSnorkeler, Log, TEXT("[VenueSmoke] PASS: %s"), Label); }
			else       { ++FailCount; UE_LOG(LogSnorkeler, Error, TEXT("[VenueSmoke] FAIL: %s"), Label); }
		}
	};

	TSharedRef<FVenueSmokeState> S = MakeShared<FVenueSmokeState>();
	S->PC = this;
	S->bQuit = bQuit;
	S->bTouch = bTouch;
	S->OrigSavedVenue = ASnorkelerVenue::LoadSavedVenue();

	FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([S](float) -> bool
	{
		ASnorkelerPlayerController* PC = S->PC.Get();
		UWorld* World = PC ? PC->GetWorld() : nullptr;
		ASnorkelerGameMode* GM = World ? World->GetAuthGameMode<ASnorkelerGameMode>() : nullptr;
		ASnorkelerVenue* Venue = World ? ASnorkelerVenue::FindOrSpawn(World) : nullptr;
		if (!PC || !World || !GM || !Venue) { if (S->bQuit) { FPlatformMisc::RequestExit(false); } return false; }
		if (S->WaitFrames > 0) { --S->WaitFrames; return true; }

		if (S->Step == 0)
		{
			if (S->bTouch) { PC->ConsoleCommand(TEXT("snorkeler.TouchControls 1")); }
			GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
			Venue->SetVenue(EUwhVenue::Outdoor, false);
			PC->OpenSettings();
			const FSnorkelerMenuState& MS = PC->GetMenuState();
			int32 VenueTiles = 0;
			bool bNoOverlap = true;
			TArray<FBox2D> Boxes;
			for (const FSnorkelerMenuItem& It : MS.Items)
			{
				if (It.Action >= SnorkelerMenuAction_VenueFirst && It.Action < SnorkelerMenuAction_VenueFirst + static_cast<int32>(EUwhVenue::Count))
				{
					++VenueTiles;
					FBox2D B(It.Centre - It.HalfSize, It.Centre + It.HalfSize);
					for (const FBox2D& Prev : Boxes)
					{
						if (B.Intersect(Prev)) { bNoOverlap = false; }
					}
					Boxes.Add(B);
				}
			}
			S->Check(VenueTiles == 5, TEXT("GAME SETTINGS shows all 5 venue tiles"));
			S->Check(bNoOverlap, TEXT("5 venue tiles do not overlap"));
			S->Check(SnorkelerMenuAction_VenueFirst + static_cast<int32>(EUwhVenue::Count) < SnorkelerMenuAction_BodyFirst,
				TEXT("Venue action IDs stay clear of Body action IDs"));

			// Measure all 10 languages x 5 venue tiles at minimum readable phone sizes (>=10pt label, >=9pt detail)
			if (ASnorkelerHUD* HUD = Cast<ASnorkelerHUD>(PC->GetHUD()))
			{
				float MinTileW = FLT_MAX;
				for (const FSnorkelerMenuItem& It : MS.Items)
				{
					if (It.Action >= SnorkelerMenuAction_VenueFirst && It.Action < SnorkelerMenuAction_VenueFirst + static_cast<int32>(EUwhVenue::Count))
					{
						MinTileW = FMath::Min(MinTileW, static_cast<float>(It.HalfSize.X * 2.0));
					}
				}
				const float TextW = HUD->GetVenueTileTextWidthForTest(MinTileW);
				const ESnorkelerLanguage OrigLang = USnorkelerLocalization::GetLanguage();
				int32 OverflowCount = 0;
				float MaxLabelW = 0.f;
				float MaxDetailW = 0.f;
				for (int32 li = 0; li < static_cast<int32>(ESnorkelerLanguage::Count); ++li)
				{
					const ESnorkelerLanguage Lang = static_cast<ESnorkelerLanguage>(li);
					USnorkelerLocalization::SetLanguage(Lang);
					for (int32 vi = 0; vi < static_cast<int32>(EUwhVenue::Count); ++vi)
					{
						const EUwhVenue V = static_cast<EUwhVenue>(vi);
						const FString Label(ASnorkelerVenue::GetVenueLabel(V));
						const FString Detail(ASnorkelerVenue::GetVenueDetail(V));
						const float LW = HUD->MeasureUiTextWidthForTest(Label, 10.f, true);
						const float DW = HUD->MeasureUiTextWidthForTest(Detail, 9.f, false);
						MaxLabelW = FMath::Max(MaxLabelW, LW);
						MaxDetailW = FMath::Max(MaxDetailW, DW);
						if (LW > TextW)
						{
							++OverflowCount;
							UE_LOG(LogSnorkeler, Warning, TEXT("[VenueTileWidth] OVERFLOW label lang=%d venue=%s '%s' %.1f > %.1f px @10pt"),
								li, ASnorkelerVenue::GetVenueToken(V), *Label, LW, TextW);
						}
						if (DW > TextW)
						{
							++OverflowCount;
							UE_LOG(LogSnorkeler, Warning, TEXT("[VenueTileWidth] OVERFLOW detail lang=%d venue=%s '%s' %.1f > %.1f px @9pt"),
								li, ASnorkelerVenue::GetVenueToken(V), *Detail, DW, TextW);
						}
					}
				}
				USnorkelerLocalization::SetLanguage(OrigLang);
				UE_LOG(LogSnorkeler, Log, TEXT("[VenueTileWidth] 10 langs x 5 venues: tileTextW=%.1f maxLabel=%.1f (@10pt) maxDetail=%.1f (@9pt) overflows=%d"),
					TextW, MaxLabelW, MaxDetailW, OverflowCount);
				S->Check(TextW > 0.f && OverflowCount == 0,
					TEXT("all 10 languages x 5 venue tiles fit at >=10pt label and >=9pt detail"));
			}

			// Cycle all 5 venues via real menu action and verify exact OUTDOOR restore after each
			const FSnorkelerVenueWorldSnapshot& Snap = Venue->GetWorldSnapshotForTest();
			for (int32 i = 0; i < static_cast<int32>(EUwhVenue::Count); ++i)
			{
				const EUwhVenue V = static_cast<EUwhVenue>(i);
				PC->ChooseMenuItem(SnorkelerMenuAction_VenueFirst + i);
				S->Check(Venue->GetVenue() == V, *FString::Printf(TEXT("menu selected %s"), ASnorkelerVenue::GetVenueToken(V)));
				S->Check(ASnorkelerVenue::LoadSavedVenue() == V, *FString::Printf(TEXT("saved choice persisted %s"), ASnorkelerVenue::GetVenueToken(V)));
				S->Check(Venue->GetVisiblePartCountForTest(V) > 0, *FString::Printf(TEXT("visible parts > 0 for %s"), ASnorkelerVenue::GetVenueToken(V)));

				if (V == EUwhVenue::Night)
				{
					UDirectionalLightComponent* Sun = Snap.Sun.Get();
					S->Check(Sun && !Sun->bAtmosphereSunLight && !Sun->CastShadows && Sun->LightFunctionMaterial == nullptr,
						TEXT("Night disables sun disc, daylight shadows, and caustic light function"));
					S->Check(Snap.Water.Get() && Snap.Water.Get()->GetMaterial(0) != Snap.WaterMaterial.Get(),
						TEXT("Night applies venue WaterMID"));
				}
				if (V == EUwhVenue::Natatorium)
				{
					S->Check(FMath::IsNearlyEqual(Venue->GetCoachCameraRoofLimitZ(), 1420.f, 1.f),
						TEXT("Natatorium sets coach camera roof limit Z=1420"));
				}

				// Return to Outdoor via menu and check exact snapshot restoration (including SkyAtmosphere, SkyLight lower hemisphere, and GlobalPP exposure)
				PC->ChooseMenuItem(SnorkelerMenuAction_VenueFirst + static_cast<int32>(EUwhVenue::Outdoor));
				UDirectionalLightComponent* Sun = Snap.Sun.Get();
				USkyLightComponent* Sky = Snap.SkyLight.Get();
				UExponentialHeightFogComponent* Fog = Snap.Fog.Get();
				USkyAtmosphereComponent* Atmos = Snap.SkyAtmosphere.Get();
				APostProcessVolume* PPV = Snap.GlobalPP.Get();
				const bool bRestored =
					(!Sun || (FMath::IsNearlyEqual(Sun->Intensity, Snap.SunIntensity, 0.01f)
						&& Sun->LightColor == Snap.SunColor
						&& Sun->bAtmosphereSunLight == Snap.bSunAtmosphere
						&& Sun->CastShadows == Snap.bSunCastShadows
						&& Sun->LightFunctionMaterial == Snap.SunLightFunction.Get()))
					&& (!Sky || (FMath::IsNearlyEqual(Sky->Intensity, Snap.SkyIntensity, 0.01f)
						&& Sky->LightColor == Snap.SkyColor
						&& Sky->bLowerHemisphereIsBlack == Snap.bSkyLowerHemisphereIsBlack
						&& Sky->LowerHemisphereColor.Equals(Snap.SkyLowerHemisphereColor, 1e-3f)))
					&& (!Fog || FMath::IsNearlyEqual(Fog->FogDensity, Snap.FogDensity, 1e-4f))
					&& (!Atmos || (Atmos->SkyLuminanceFactor.Equals(Snap.SkyLuminanceFactor, 1e-3f)
						&& FMath::IsNearlyEqual(Atmos->RayleighScatteringScale, Snap.RayleighScatteringScale, 1e-4f)
						&& FMath::IsNearlyEqual(Atmos->MieScatteringScale, Snap.MieScatteringScale, 1e-4f)))
					&& (!PPV || (PPV->Settings.bOverride_AutoExposureMinBrightness == Snap.bHadAutoExpMin
						&& FMath::IsNearlyEqual(PPV->Settings.AutoExposureMinBrightness, Snap.AutoExpMin, 1e-3f)
						&& PPV->Settings.bOverride_AutoExposureMaxBrightness == Snap.bHadAutoExpMax
						&& FMath::IsNearlyEqual(PPV->Settings.AutoExposureMaxBrightness, Snap.AutoExpMax, 1e-3f)))
					&& (!Snap.Water.Get() || Snap.Water.Get()->GetMaterial(0) == Snap.WaterMaterial.Get());
				S->Check(bRestored, *FString::Printf(TEXT("exact OUTDOOR restore after %s"), ASnorkelerVenue::GetVenueToken(V)));
			}

			// Console commands
			PC->ConsoleCommand(TEXT("Venue night"));
			S->Check(Venue->GetVenue() == EUwhVenue::Night, TEXT("console 'Venue night' switches to Night"));
			PC->ConsoleCommand(TEXT("Venue natatorium"));
			S->Check(Venue->GetVenue() == EUwhVenue::Natatorium, TEXT("console 'Venue natatorium' switches to Natatorium"));

			// Coach camera roof clamp check in Indoor & Natatorium
			PC->SetCoachCamera(ECoachCameraMode::Overhead);
			if (ACoachCameraPawn* Cam = PC->GetCoachCamera())
			{
				Cam->SetOverheadHeight(3000.f);
				Cam->SnapOverheadPose();
				S->Check(Cam->GetActorLocation().Z <= 1425.0, TEXT("CoachCamera Overhead clamped below Natatorium roof"));
				Venue->SetVenue(EUwhVenue::Indoor, false);
				Cam->SnapOverheadPose();
				S->Check(Cam->GetActorLocation().Z <= 1055.0, TEXT("CoachCamera Overhead clamped below Indoor roof"));
			}
			PC->SetCoachCamera(ECoachCameraMode::Off);

			// Mid-game venue change & both pools (50m and 25m)
			GM->StartSetup(EUwhGameSetup::ThreeVThree);
			GM->OnBuzzer();
			Venue->SetVenue(EUwhVenue::Night, false);
			S->Check(Venue->GetVenue() == EUwhVenue::Night && Venue->GetVisiblePartCountForTest(EUwhVenue::Night) > 0,
				TEXT("mid-game switch to Night in 50m pool"));
			Venue->SetVenue(EUwhVenue::Natatorium, false);
			S->Check(Venue->GetVenue() == EUwhVenue::Natatorium && Venue->GetVisiblePartCountForTest(EUwhVenue::Natatorium) > 0,
				TEXT("mid-game switch to Natatorium in 50m pool"));

			GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool25m, EUwhCourtSize::Club);
			Venue->SetVenue(EUwhVenue::Night, false);
			S->Check(Venue->GetVenue() == EUwhVenue::Night && Venue->GetVisiblePartCountForTest(EUwhVenue::Night) > 0,
				TEXT("Night works in 25m pool"));

			// Item #15: verify deck light positions match floodlight masts in 25m and 50m pools,
			// and verify zero growth of components or MIDs across repeated pool-size switches.
			auto CheckMastsAndLights = [&](const TCHAR* PoolLabel)
			{
				const TArray<FVector>& Masts = Venue->GetNightMastPositionsForTest();
				const TArray<FVector> DeckLights = Venue->GetNightDeckLightPositionsForTest();
				const bool bDesktop = World->GetFeatureLevel() > ERHIFeatureLevel::ES3_1;
				bool bMatched = (Masts.Num() == 6);
				if (bDesktop)
				{
					bMatched = bMatched && (DeckLights.Num() == Masts.Num());
					for (int32 i = 0; bMatched && i < Masts.Num(); ++i)
					{
						if (FMath::Abs(DeckLights[i].X - Masts[i].X) > 1.0
							|| FMath::Abs(DeckLights[i].Y - Masts[i].Y) > 150.0)
						{
							bMatched = false;
						}
					}
				}
				else
				{
					bMatched = bMatched && (Venue->GetNightLightCountForTest() == 0);
				}
				S->Check(bMatched, *FString::Printf(TEXT("Night lights match mast positions in %s pool"), PoolLabel));
			};
			CheckMastsAndLights(TEXT("25m"));

			const int32 BaseMats = Venue->GetBuiltMaterialCountForTest();
			const int32 BasePoolParts = Venue->GetNightPoolPartCountForTest();
			const int32 BaseLights = Venue->GetNightLightCountForTest();
			for (int32 Cycle = 0; Cycle < 3; ++Cycle)
			{
				GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
				if (Cycle == 0) { CheckMastsAndLights(TEXT("50m")); }
				GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool25m, EUwhCourtSize::Club);
			}
			S->Check(Venue->GetBuiltMaterialCountForTest() == BaseMats
				&& Venue->GetNightPoolPartCountForTest() == BasePoolParts
				&& Venue->GetNightLightCountForTest() == BaseLights,
				TEXT("no growth of Night components or material instances after repeated pool switches"));

			Venue->SetVenue(EUwhVenue::Natatorium, false);
			S->Check(Venue->GetVenue() == EUwhVenue::Natatorium && Venue->GetVisiblePartCountForTest(EUwhVenue::Natatorium) > 0,
				TEXT("Natatorium works in 25m pool"));

			// Start a short replay recording in Night to test replay venue preservation
			GM->ApplyPoolAndCourtSize(EUwhPoolSize::Pool50m, EUwhCourtSize::Standard);
			Venue->SetVenue(EUwhVenue::Night, false);
			GM->StartSetup(EUwhGameSetup::OneVOne);
			GM->OnBuzzer();
			S->Step = 1;
			S->WaitFrames = 30;
			return true;
		}

		if (S->Step == 1)
		{
			// Verify replay subsystem records venue="Night" and restores venue when playing back
			if (UUwhReplaySubsystem* Rep = World->GetSubsystem<UUwhReplaySubsystem>())
			{
				Rep->StartRecording(TEXT("match"), TEXT("1v1"));
				Rep->AppendTestSamples(World, 15, 0.1);
				FString SavedFile;
				const bool bSaved = Rep->StopAndSaveRecording(&SavedFile, FString(), /*bSynchronous=*/true);
				S->Check(bSaved && !SavedFile.IsEmpty(), TEXT("replay saved in Night venue"));
				if (bSaved && !SavedFile.IsEmpty())
				{
					Venue->SetVenue(EUwhVenue::Outdoor, false);
					FString Err;
					const bool bPlay = Rep->StartReplayFromFile(SavedFile, false, Err);
					S->Check(bPlay && Venue->GetVenue() == EUwhVenue::Night, TEXT("replay playback switches venue to Night"));
					Rep->StopReplay();
					S->Check(Venue->GetVenue() == EUwhVenue::Outdoor, TEXT("replay stop restores prior Outdoor venue"));
					UUwhReplaySubsystem::DeleteSavedReplay(SavedFile, Err);
				}
			}

			// Restore saved venue and pool
			ASnorkelerVenue::SaveVenueChoice(S->OrigSavedVenue);
			Venue->SetVenue(EUwhVenue::Outdoor, false);
			UE_LOG(LogSnorkeler, Log, TEXT("[VenueSmoke] SUMMARY: pass=%d fail=%d"), S->PassCount, S->FailCount);
			if (S->bQuit) { FPlatformMisc::RequestExit(false); }
			return false;
		}
		return false;
	}));
#endif
}
