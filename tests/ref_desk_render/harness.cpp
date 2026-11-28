// Ref Desk render harness: drives the REAL desk / controller / HUD code (Source/PoolSnorkeler/UwhRefDesk*)
// through a scripted match against UEStub.h - a stand-in for the slice of the engine API those files
// use - with AHUD::DrawRect / DrawText recording SVG. Every Shot() is one screen of the desk at the
// size of an iPhone 15 in landscape (2556 x 1179) with its Dynamic Island / home-indicator insets.
// Driven by render.py; see docs/tournament_manager.md "Seeing the screens without an engine".
//
// What it proves: the layout (nothing overlaps, every label fits, every state has a screen), the tap
// pipeline (pointer down / up -> HUD hit test -> desk action), the desk's persistence and resume.
// What it cannot: anything about the real engine (fonts are approximated, the API is a stub).
// UEStub.h is force-included by render.py (-include), so it is not included here.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include "PoolSnorkeler.h"
#include "SnorkelerPlayerController.h"
#include "UwhRefDesk.h"
#include "UwhRefDeskHUD.h"
#include "UwhRefDeskPlayerController.h"
#include "SnorkelerGameMode.h"
#include "UwhRefDeskGameMode.h"

long long GFakeUtcMs = 1761134400000LL;
double GFakeSeconds = 1000.0;
std::wstring GSavedDir;
UEngine GEngineObj; UEngine* GEngine = &GEngineObj;
FLogCategoryLogSnorkeler LogSnorkeler;
const FVector2D FVector2D::ZeroVector;
const FLinearColor FLinearColor::White(1, 1, 1, 1);
const FLinearColor FLinearColor::Transparent(0, 0, 0, 0);
const FKey EKeys::LeftMouseButton; const FKey EKeys::SpaceBar;
static UClass GClass;
UClass* ASpectatorPawn::StaticClass() { return &GClass; }
UClass* ASnorkelerGameMode::StaticClass() { return &GClass; }
UClass* AUwhRefDeskHUD::StaticClass() { return &GClass; }
UClass* AUwhRefDeskPlayerController::StaticClass() { return &GClass; }
UClass* AUwhRefDeskGameMode::StaticClass() { return &GClass; }
UClass* ASnorkelerPlayerController::StaticClass() { return &GClass; }
int GHaptics = 0;
static std::string N(const std::wstring& W) { std::string O; for (wchar_t C : W) O += (char)C; return O; }
IFileManager& IFileManager::Get() { static IFileManager M; return M; }
bool IFileManager::MakeDirectory(const TCHAR* P, bool) { std::filesystem::create_directories(N(P)); return true; }
bool FFileHelper::SaveStringToFile(const FString& S, const TCHAR* Path, EEncodingOptions) { std::ofstream F(N(Path)); F << N(S.S); return (bool)F; }
bool FFileHelper::LoadFileToString(FString& Out, const TCHAR* Path) { std::ifstream F(N(Path)); if (!F) return false; std::stringstream B; B << F.rdbuf(); std::string T = B.str(); Out.S.assign(T.begin(), T.end()); return true; }
FSnorkelerSafeArea ASnorkelerPlayerController::GetSafeAreaPadding(int32 X, int32 Y, float Frac)
{
	FSnorkelerSafeArea P; P.Left = 177; P.Right = 177; P.Top = 0; P.Bottom = 63;
	P.Left = std::max(P.Left, X * Frac); P.Right = std::max(P.Right, X * Frac); P.Top = std::max(P.Top, Y * Frac); P.Bottom = std::max(P.Bottom, Y * Frac);
	return P;
}

static std::ostringstream GSvg;
static std::string Col(const FLinearColor& C) { char B[64]; snprintf(B, 64, "rgba(%d,%d,%d,%.3f)", (int)(std::pow(std::clamp(C.R,0.f,1.f), 1/2.2)*255), (int)(std::pow(std::clamp(C.G,0.f,1.f),1/2.2)*255), (int)(std::pow(std::clamp(C.B,0.f,1.f),1/2.2)*255), C.A); return B; }
void AHUD::DrawRect(FLinearColor C, float X, float Y, float W, float H) { GSvg << "<rect x='" << X << "' y='" << Y << "' width='" << W << "' height='" << H << "' fill='" << Col(C) << "'/>\n"; }
void AHUD::DrawText(const FString& Text, FLinearColor C, float X, float Y, UFont*, float Scale, bool)
{
	std::string T; for (wchar_t Ch : Text.S) { if (Ch == '&') T += "&amp;"; else if (Ch == '<') T += "&lt;"; else if (Ch == '>') T += "&gt;"; else T += (char)Ch; }
	GSvg << "<text x='" << X << "' y='" << (Y + 28 * Scale * 0.80) << "' font-size='" << (28 * Scale * 0.80) << "' fill='" << Col(C) << "' font-family='Roboto, Arial, sans-serif' font-weight='600' xml:space='preserve'>" << T << "</text>\n";
}
// stub haptics counter
struct FHapticCount { FHapticCount() {} };

struct FTestPC : AUwhRefDeskPlayerController
{
	using AUwhRefDeskPlayerController::PointerDown;
	using AUwhRefDeskPlayerController::PointerUp;
};
struct FTestHUD : AUwhRefDeskHUD
{
	FVector2D Screen(float X, float Y) const { return FVector2D(OriginX + X * RefScale, OriginY + Y * RefScale); }
};

static FTestPC PC; static FTestHUD HUD; static UCanvas Canvas;
static const int W = 2556, H = 1179;
static void Frame() { HUD.DrawHUD(); }
static void Shot(const char* Name)
{
	GSvg.str(""); GSvg.clear();
	HUD.DrawHUD();
	std::ofstream F(std::string("out/") + Name + ".svg");
	F << "<svg xmlns='http://www.w3.org/2000/svg' width='" << W << "' height='" << H << "' viewBox='0 0 " << W << " " << H << "'>\n" << GSvg.str() << "</svg>\n";
	fwprintf(stderr, L"shot %s\n", Name);
}
static void Tick(double Seconds)
{
	// advance in 50 ms frames like the game would
	for (double T = 0; T < Seconds - 1e-9; T += 0.05) { GFakeUtcMs += 50; GFakeSeconds += 0.05; PC.PlayerTick(0.05f); }
}
static void Jump(double Seconds) { Tick(Seconds); }
static void Tap(float X, float Y)
{
	const FVector2D P = HUD.Screen(X, Y);
	PC.PointerDown(0, P); PC.PointerUp(0, P);
	GSvg.str(""); HUD.DrawHUD();   // the frame that consumes the tap
	Tick(0.05);
}

static int GFailures = 0;
static void Expect(bool bOk, const char* What)
{
	if (!bOk) { ++GFailures; fwprintf(stderr, L"FAIL: %s\n", What); }
}

int main()
{
	GSavedDir = std::filesystem::absolute("savedir").wstring();
	std::filesystem::remove_all("savedir");
	Canvas.ClipX = W; Canvas.ClipY = H;
	HUD.Canvas = &Canvas; HUD.PlayerOwner = &PC;
	PC.BeginPlay();
	FUwhRefDesk* Desk = PC.GetDesk();
	Tick(0.1);
	Shot("01_home_empty");

	auto& T = Desk->GetTournament();
	T.Name = "Autumn Cup 2026";
	for (const char* Name : { "Sharks", "Manta Rays", "Orcas", "Narwhals" }) { UwhRef::TeamEntry E; E.Name = Name; T.Teams.push_back(E); }
	T.Teams[0].Roster.push_back({ 7, "J SMITH" });
	auto Fix = [&T](const char* Id, const char* Wt, const char* Bk, const char* Time, bool KO)
	{ UwhRef::Fixture F; F.Id = Id; F.White = Wt; F.Black = Bk; F.Time = Time; F.Knockout = KO; F.Label = std::string(Wt) + " v " + Bk; T.Fixtures.push_back(F); };
	Fix("f1", "Sharks", "Manta Rays", "09:00", false);
	Fix("f2", "Orcas", "Narwhals", "09:40", false);
	Fix("f3", "Sharks", "Orcas", "10:20", false);
	Fix("f4", "Manta Rays", "Narwhals", "11:00", false);
	Fix("final", "Sharks", "Narwhals", "15:00", true);
	Desk->SaveTournament();
	Shot("02_home");

	Desk->OpenSetupForFixture(0, false);
	Desk->Draft.ChiefReferee = L"A CHIEF"; Desk->Draft.Timekeeper = L"T KEEPER"; Desk->Draft.WaterReferees = L"W ONE, W TWO, W THREE";
	Shot("03_setup");
	Tap(880 + 192, 640 + 35);   // START MATCH
	Tick(0.2);
	Shot("04_live_pregame");

	Tap(444 + 196, 310 + 72);   // START 1ST HALF (buzzer)
	Tick(1.0);
	Jump(4 * 60 + 41);
	Tap(16 + 196, 468 + 32);    // GOAL on the left panel (White)
	Tap(640 + 64 + 136 * 0, 140 + 124 * 2 + 58);  // key 7
	Shot("05_cappad");
	Tap(240 + 180, 60 + 290 + 46);   // OK
	Tick(0.3);
	Expect(Desk->GetMatch() && Desk->GetMatch()->State().Score[0] == 1, "tapping GOAL, 7, OK scores for White");
	Shot("06_live_goal");
	Tap(444 + 196, 310 + 72);   // PLAY
	Jump(83);
	Tap(872 + 96, 540 + 32);    // PENALTY on the right panel (Black)
	Tap(640 + 64 + 136 * 2, 140 + 58);   // key 3
	Tap(240 + 180, 60 + 290 + 46);   // OK
	Tick(0.1);
	Tap(240 + 40 + 77, 60 + 94 + 27);   // Obstruction chip
	Shot("07_penalty_sheet");
	Tap(240 + 40 + 162 * 2 + 77, 60 + 258 + 46);   // 2 MIN
	Tick(0.3);
	Expect(Desk->GetMatch()->Strength(UwhRef::Side::Black) == 5, "a 2 min penalty leaves Black with 5");
	Expect(!Desk->GetMatch()->Penalties().empty() && Desk->GetMatch()->Penalties()[0].Infringement == "Obstruction", "the infringement chip is recorded");
	Shot("08_live_penalty_pending");
	Tap(872 + 10 + 186, 292 + 24);   // tap the entry: IN BOX
	Tap(444 + 196, 310 + 72);   // PLAY
	Jump(60 + 50);
	Tick(0.2);
	Shot("09_live_penalty_serving");
	Jump(10.5);
	Tick(0.2);
	Shot("10_live_penalty_return");
	Expect(Desk->GetMatch()->Penalties()[0].State == UwhRef::PenaltyState::Complete, "the penalty is served after 2:00 of game time");
	Tap(872 + 10 + 186, 292 + 24);   // RETURN
	Expect(Desk->GetMatch()->Strength(UwhRef::Side::Black) == 6, "RETURN puts the player back");
	Jump(30);
	Tap(16 + 200 + 96, 540 + 32);    // TIME-OUT (left = White)
	Jump(20);
	Shot("11_live_timeout");
	Jump(41);
	Tick(0.2);
	Shot("12_live_timeout_over");
	Tap(444 + 196, 310 + 72);   // PLAY
	Jump(15 * 60);
	Tick(0.2);
	Expect(Desk->GetMatch()->State().Per == UwhRef::Period::HalfTime, "the half ends on its own");
	Shot("13_halftime");
	Jump(3 * 60);
	Tick(0.2);
	Shot("14_halftime_over");
	Tap(444 + 196, 310 + 72);   // START 2ND HALF
	Jump(13 * 60 + 5);
	Tap(444 + 196, 310 + 72);   // STOP
	Jump(10);
	Tick(0.2);
	Shot("15_stop_time");
	Desk->Sheet = EUwhDeskSheet::Menu; Shot("16_menu");
	Desk->Sheet = EUwhDeskSheet::Clock; Shot("17_clock");
	Desk->CloseSheet();
	Desk->AddNote(); for (const wchar_t* K : { L"P", L"O", L"O", L"L" }) Desk->KeyboardKey(K); Desk->KeyboardKey(L"SPACE"); Desk->KeyboardKey(L"L"); Shot("18_keyboard"); Desk->KeyboardConfirm();
	Desk->RequestUndo(); Shot("19_confirm_undo"); Desk->CloseSheet();
	// penalty shot to White for a black foul
	Desk->OpenCapPad(EUwhDeskCapPurpose::Penalty, UwhRef::Side::Black); Desk->CapPadKey(L"5"); Desk->CapPadConfirm(false); Desk->AwardPenaltyShot();
	Tick(0.2);
	Shot("20_shot_setup");
	Desk->Buzzer(); Jump(12); Tick(0.2);
	Shot("21_shot_running");
	Desk->ShotResult(false);
	Desk->Buzzer();
	Jump(10 * 60); Tick(0.2);
	Expect(Desk->GetMatch()->IsFinal() && Desk->GetMatch()->State().Winner == UwhRef::Side::White, "White wins 1-0");
	Shot("22_final");
	Desk->OpenReportForCurrent(); Shot("23_report");
	Desk->Screen = EUwhDeskScreen::Live; Desk->OpenLog(); Shot("24_log");
	Desk->Screen = EUwhDeskScreen::Live; Desk->RequestCloseMatch(); Tick(0.1);
	Shot("25_home_after");
	Desk->Screen = EUwhDeskScreen::Standings; Shot("26_standings");
	Desk->Screen = EUwhDeskScreen::Teams; Shot("27_teams");
	Desk->RosterTeam = 0; Desk->Screen = EUwhDeskScreen::Roster; Shot("28_roster");
	Desk->Screen = EUwhDeskScreen::Rules; Shot("29_rules");

	// resume after the app was killed mid-half
	Desk->ReturnHome();
	Desk->OpenSetupQuickMatch(); Desk->StartMatchFromDraft(); Desk->Buzzer(); Jump(120);
	PC.EndPlay(EEndPlayReason::Quit);
	GFakeUtcMs += 5 * 60 * 1000; GFakeSeconds += 1;
	FTestPC PC2; HUD.PlayerOwner = &PC2; PC2.BeginPlay(); PC2.PlayerTick(0.05f);
	Shot("30_resumed");
	fwprintf(stderr, L"resumed status: %ls\n", *UwhRefDeskText::ToF(PC2.GetDesk()->GetMatch()->StatusLine()));
	fwprintf(stderr, L"resumed clock: %lld\n", (long long)PC2.GetDesk()->GetMatch()->DisplayMs());
	Expect(PC2.GetDesk()->GetMatch()->DisplayMs() == UwhRef::MinutesMs(8), "resume after 5 min away: 2:00 played + 5:00 closed = 8:00 left");
	Expect(PC2.GetDesk()->GetTournament().Standings()[0].Team == "Sharks", "the filed result reaches the table");
	fwprintf(stderr, GFailures ? L"HARNESS FAILED (%d)\n" : L"harness checks passed\n", GFailures);
	return GFailures ? 1 : 0;
}
