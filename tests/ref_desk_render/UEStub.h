// Stand-in for the slice of the Unreal Engine API the Ref Desk files use, with just enough behaviour
// (FString formatting, files, a fake clock, SVG drawing hooks) for tests/ref_desk_render/harness.cpp.
// It is NOT the engine: signatures follow UE 5.x as the desk code assumes them, so a mismatch with the
// real engine will not show up here.
#include <cwchar>
#include <cwctype>
// Minimal stand-in for the UE API surface the Ref Desk files use. Syntax/type checking only.
#pragma once
#include <cstdint>
#include <cmath>
#include <string>
#include <vector>
#include <functional>
#include <memory>
#include <utility>
#include <type_traits>
#include <initializer_list>
#include <algorithm>

typedef int32_t int32; typedef uint32_t uint32; typedef uint8_t uint8; typedef long long int64; typedef unsigned long long uint64;
typedef wchar_t TCHAR; typedef char ANSICHAR;
#define TEXT(x) L##x
#define INDEX_NONE (-1)
#define UE_PI 3.14159265358979323846f
#define POOLSNORKELER_API
#define UCLASS(...)
#define USTRUCT(...)
#define UENUM(...)
#define UMETA(...)
#define UPROPERTY(...)
#define UFUNCTION(...)
#define GENERATED_BODY()
template <typename T, size_t N> char (&UEArrayCountHelper(const T (&)[N]))[N + 1];
#define UE_ARRAY_COUNT(a) (sizeof(UEArrayCountHelper(a)) - 1)
#define DECLARE_LOG_CATEGORY_EXTERN(Name, V, C) struct FLogCategory##Name {}; extern FLogCategory##Name Name;

template <typename T> std::remove_reference_t<T>&& MoveTemp(T&& V) { return static_cast<std::remove_reference_t<T>&&>(V); }

template <typename T> class TArray
{
public:
	std::vector<T> V;
	TArray() {}
	TArray(std::initializer_list<T> L) : V(L) {}
	int32 Num() const { return (int32)V.size(); }
	int32 Add(const T& Item) { V.push_back(Item); return Num() - 1; }
	void Append(const TArray& O) { V.insert(V.end(), O.V.begin(), O.V.end()); }
	void RemoveAt(int32 Index, int32 Count = 1) { V.erase(V.begin() + Index, V.begin() + Index + Count); }
	void Reset() { V.clear(); }
	void SetNum(int32 N) { V.resize(N); }
	bool IsValidIndex(int32 I) const { return I >= 0 && I < Num(); }
	T& operator[](int32 I) { return V[I]; }
	const T& operator[](int32 I) const { return V[I]; }
	typename std::vector<T>::iterator begin() { return V.begin(); }
	typename std::vector<T>::iterator end() { return V.end(); }
	typename std::vector<T>::const_iterator begin() const { return V.begin(); }
	typename std::vector<T>::const_iterator end() const { return V.end(); }
	template <typename P> void Sort(P Pred)
	{
		if constexpr (std::is_pointer_v<T>) { std::sort(V.begin(), V.end(), [&](T A, T B) { return Pred(*A, *B); }); }
		else { std::sort(V.begin(), V.end(), Pred); }
	}
};
template <typename K, typename VV> struct TPair { K Key; VV Value; TPair(const K& InK, const VV& InV) : Key(InK), Value(InV) {} };
template <typename Sig> using TFunction = std::function<Sig>;
template <typename T> class TObjectPtr { public: T* P = nullptr; TObjectPtr() {} TObjectPtr(T* In) : P(In) {} operator T*() const { return P; } T* operator->() const { return P; } T* Get() const { return P; } };
template <typename T> class TWeakObjectPtr { public: T* P = nullptr; TWeakObjectPtr() {} TWeakObjectPtr(T* In) : P(In) {} T* Get() const { return P; } T* operator->() const { return P; } bool IsValid() const { return P != nullptr; } void Reset() { P = nullptr; } };
template <typename T> class TUniquePtr { public: std::unique_ptr<T> P; TUniquePtr() {} TUniquePtr(std::unique_ptr<T>&& In) : P(std::move(In)) {} TUniquePtr& operator=(std::unique_ptr<T>&& In) { P = std::move(In); return *this; } T* Get() const { return P.get(); } T* operator->() const { return P.get(); } explicit operator bool() const { return (bool)P; } };
template <typename T, typename... A> std::unique_ptr<T> MakeUnique(A&&... Args) { return std::make_unique<T>(std::forward<A>(Args)...); }

class FString;
template <typename T> constexpr bool UEPrintfArgOk = std::is_arithmetic_v<std::decay_t<T>> || std::is_pointer_v<std::decay_t<T>> || std::is_enum_v<std::decay_t<T>>;
class FString
{
public:
	std::wstring S;
	FString() {}
	FString(const TCHAR* In) : S(In ? In : L"") {}
	explicit FString(const std::wstring& In) : S(In) {}
	const TCHAR* operator*() const { return S.c_str(); }
	bool IsEmpty() const { return S.empty(); }
	int32 Len() const { return (int32)S.size(); }
	const TCHAR& operator[](int32 I) const { return S[I]; }
	void Reset() { S.clear(); }
	void LeftChopInline(int32 Count) { S.resize(S.size() > (size_t)Count ? S.size() - Count : 0); }
	FString ToUpper() const { FString O(*this); for (auto& C : O.S) C = towupper(C); return O; }
	FString ToLower() const { FString O(*this); for (auto& C : O.S) C = towlower(C); return O; }
	FString TrimStartAndEnd() const { size_t B = S.find_first_not_of(L" \t"); if (B == std::wstring::npos) return FString(); size_t E = S.find_last_not_of(L" \t"); return FString(S.substr(B, E - B + 1)); }
	int32 ParseIntoArray(TArray<FString>& Out, const TCHAR* Delim, bool bCull = true) const
	{
		Out.Reset(); std::wstring D(Delim); size_t Start = 0;
		while (true) { size_t P = S.find(D, Start); std::wstring Part = S.substr(Start, P == std::wstring::npos ? std::wstring::npos : P - Start); if (!(bCull && Part.empty())) Out.Add(FString(Part)); if (P == std::wstring::npos) break; Start = P + D.size(); }
		return Out.Num();
	}
	static FString FromInt(int32 N) { return FString(std::to_wstring(N)); }
	static FString Chr(TCHAR C) { return FString(std::wstring(1, C)); }
	template <typename... A> static FString Printf(const TCHAR* Fmt, A... Args)
	{
		static_assert((UEPrintfArgOk<A> && ...), "Printf argument must be arithmetic, pointer or enum (pass *String)");
		std::wstring F(Fmt), G; for (size_t I = 0; I < F.size(); ++I) { G += F[I]; if (F[I] == L'%' && I + 1 < F.size()) { if (F[I+1] == L'%') { G += L'%'; ++I; continue; } size_t J = I + 1; while (J < F.size() && wcschr(L"+-0123456789.l", F[J])) { G += F[J]; ++J; } if (J < F.size() && F[J] == L's') { G += L"ls"; I = J; } else { I = J - 1; } } }
		wchar_t Buf[4096]; swprintf(Buf, 4096, G.c_str(), Args...); return FString(std::wstring(Buf));
	}
	FString& operator+=(const FString& O) { S += O.S; return *this; }
	FString& operator+=(const TCHAR* O) { S += O; return *this; }
	friend FString operator+(const FString& A, const FString& B) { return FString(A.S + B.S); }
	friend FString operator+(const FString& A, const TCHAR* B) { return FString(A.S + B); }
	friend FString operator+(const TCHAR* A, const FString& B) { return FString(std::wstring(A) + B.S); }
	friend FString operator/(const FString& A, const FString& B) { return FString(A.S + L"/" + B.S); }
	friend FString operator/(const FString& A, const TCHAR* B) { return FString(A.S + L"/" + B); }
	bool operator==(const FString& O) const { return S == O.S; }
	bool operator==(const TCHAR* O) const { return S == O; }
	bool operator!=(const FString& O) const { return S != O.S; }
};
struct FCString { static int32 Atoi(const TCHAR* S) { return (int32)wcstol(S, nullptr, 10); } };
struct FTCHARToUTF8 { std::string B; explicit FTCHARToUTF8(const TCHAR* In) { for (const TCHAR* P = In; *P; ++P) B += (char)*P; } const ANSICHAR* Get() const { return B.c_str(); } };
struct FUTF8ToTCHAR { std::wstring B; explicit FUTF8ToTCHAR(const ANSICHAR* In) { for (const char* P = In; *P; ++P) B += (wchar_t)(unsigned char)*P; } const TCHAR* Get() const { return B.c_str(); } };
#define TCHAR_TO_UTF8(str) (ANSICHAR*)FTCHARToUTF8((const TCHAR*)str).Get()
#define UTF8_TO_TCHAR(str) (TCHAR*)FUTF8ToTCHAR((const ANSICHAR*)str).Get()

struct FMath
{
	template <typename T> static T Max(T A, T B) { return A > B ? A : B; }
	template <typename T> static T Min(T A, T B) { return A < B ? A : B; }
	template <typename T> static T Clamp(T V, T Lo, T Hi) { return V < Lo ? Lo : (V > Hi ? Hi : V); }
	static float Lerp(float A, float B, float T) { return A + (B - A) * T; }
	static float Sin(float V) { return std::sin(V); }
	static int32 RoundToInt(float V) { return (int32)V; }
	static int32 FloorToInt(float V) { return (int32)V; }
	static bool RandBool() { return true; }
};
struct FVector2D { double X = 0, Y = 0; FVector2D() {} FVector2D(double InX, double InY) : X(InX), Y(InY) {} static const FVector2D ZeroVector; static double Distance(const FVector2D& A, const FVector2D& B) { return std::hypot(A.X - B.X, A.Y - B.Y); } };
struct FVector { double X = 0, Y = 0, Z = 0; };
struct FLinearColor { float R = 0, G = 0, B = 0, A = 0; FLinearColor() {} FLinearColor(float InR, float InG, float InB, float InA = 1.f) : R(InR), G(InG), B(InB), A(InA) {} static const FLinearColor White; static const FLinearColor Transparent; };

extern long long GFakeUtcMs; extern double GFakeSeconds; extern std::wstring GSavedDir;
struct FTimespan { double Ms = 0; double GetTotalMilliseconds() const { return Ms; } double GetTotalSeconds() const { return Ms / 1000.0; } };
struct FDateTime { long long Ms = 0; FDateTime() {} FDateTime(int32, int32, int32) {} static FDateTime UtcNow() { FDateTime D; D.Ms = GFakeUtcMs; return D; } FString ToString() const { return FString(TEXT("2026.01.01-00.00.00")); } friend FTimespan operator-(const FDateTime& A, const FDateTime& B) { FTimespan T; T.Ms = (double)(A.Ms - B.Ms); return T; } };
struct FPlatformTime { static double Seconds() { return GFakeSeconds; } };
struct FPaths { static FString ProjectSavedDir() { return FString(GSavedDir); } };
struct FFileHelper
{
	enum class EEncodingOptions { AutoDetect, ForceAnsi, ForceUnicode, ForceUTF8, ForceUTF8WithoutBOM };
	static bool SaveStringToFile(const FString& S, const TCHAR* Path, EEncodingOptions E = EEncodingOptions::AutoDetect);
	static bool LoadFileToString(FString& Out, const TCHAR* Path);
};
struct IFileManager { static IFileManager& Get(); bool MakeDirectory(const TCHAR* P, bool Tree = false); FDateTime GetTimeStamp(const TCHAR*) { return FDateTime(); } bool Move(const TCHAR* D, const TCHAR* S, bool R = true, bool E = false, bool A = false, bool N = false) { (void)D; (void)S; (void)R; (void)E; (void)A; (void)N; return true; } };
struct FGenericPlatformApplicationMisc { enum EScreenSaverAction { Disable, Enable }; };
struct FPlatformApplicationMisc : FGenericPlatformApplicationMisc { static bool ControlScreensaver(EScreenSaverAction A) { (void)A; return true; } static void ClipboardCopy(const TCHAR* S) { (void)S; } };
enum class EMobileHapticsType : uint8 { FeedbackSuccess, FeedbackWarning, FeedbackError, SelectionChanged, ImpactLight, ImpactMedium, ImpactHeavy };
struct FPlatformMisc { static void PrepareMobileHaptics(EMobileHapticsType) {} static void TriggerMobileHaptics() {} static void ReleaseMobileHaptics() {} };
#define UE_LOG(Cat, Verb, Fmt, ...) fwprintf(stderr, L"%ls\n", *FString::Printf(Fmt, ##__VA_ARGS__))

// ---- UObject world
class UClass { public: FString GetPathName() const { return FString(); } };
template <typename T> class TSubclassOf { public: TSubclassOf() {} TSubclassOf(UClass*) {} };
class UObject { public: virtual ~UObject() {} class UWorld* GetWorld() const { return nullptr; } };
template <typename To, typename From> To* Cast(From* F) { return dynamic_cast<To*>(F); }
class UFont : public UObject { public: int32 GetStringSize(const TCHAR* T) const { double W = 0; for (const TCHAR* P = T; *P; ++P) { wchar_t C = *P; W += (C == L' ') ? 6.5 : (iswupper(C) || iswdigit(C)) ? 15.5 : iswlower(C) ? 12.5 : 8.0; } return (int32)W; } float GetMaxCharHeight() const { return 28.f; } };
class UCanvas : public UObject { public: float ClipX = 0, ClipY = 0; };
class UEngine { public: UFont Font; UFont* GetLargeFont() { return &Font; } };
extern UEngine* GEngine;
class UGameViewportClient : public UObject { public: uint32 bDisableWorldRendering : 1; };
class UWorld : public UObject { public: UGameViewportClient* GetGameViewport() const { return nullptr; } };
struct FActorTickFunction { bool bCanEverTick = true; };
namespace EEndPlayReason { enum Type { Destroyed, LevelTransition, EndPlayInEditor, RemovedFromWorld, Quit }; }
class AActor : public UObject { public: FActorTickFunction PrimaryActorTick; virtual void BeginPlay() {} virtual void EndPlay(const EEndPlayReason::Type) {} };
class APawn : public AActor {};
class ASpectatorPawn : public APawn { public: static UClass* StaticClass(); };
namespace ETouchIndex { enum Type { Touch1, Touch2, MAX_TOUCHES }; }
enum EInputEvent { IE_Pressed, IE_Released, IE_Repeat };
struct FKey {};
struct EKeys { static const FKey LeftMouseButton; static const FKey SpaceBar; };
class UInputComponent : public UObject
{
public:
	template <class U> void BindTouch(EInputEvent, U*, void (U::*)(ETouchIndex::Type, FVector)) {}
	template <class U> void BindKey(const FKey, EInputEvent, U*, void (U::*)()) {}
};
enum class EMouseLockMode { DoNotLock, LockOnCapture, LockAlways };
struct FInputModeGameAndUI { FInputModeGameAndUI& SetLockMouseToViewportBehavior(EMouseLockMode) { return *this; } FInputModeGameAndUI& SetHideCursorDuringCapture(bool) { return *this; } };
class APlayerController : public AActor
{
public:
	bool bShowMouseCursor = false, bEnableClickEvents = false, bEnableMouseOverEvents = false, bEnableTouchEvents = false, bEnableTouchOverEvents = false;
	UInputComponent* InputComponent = nullptr;
	virtual void SetupInputComponent() {}
	virtual void PlayerTick(float) {}
	bool IsLocalController() const { return true; }
	bool GetMousePosition(float& X, float& Y) const { X = Y = 0; return true; }
	void GetViewportSize(int32& X, int32& Y) const { X = Y = 0; }
	void SetInputMode(const FInputModeGameAndUI&) {}
	APawn* GetPawn() const { return nullptr; }
};
class AHUD : public AActor
{
public:
	UCanvas* Canvas = nullptr;
	APlayerController* PlayerOwner = nullptr;
	virtual void DrawHUD() {}
	void DrawText(const FString& Text, FLinearColor C, float X, float Y, UFont* F = nullptr, float Scale = 1.f, bool bScalePos = false);
	void DrawRect(FLinearColor C, float X, float Y, float W, float H);
	void DrawLine(float, float, float, float, FLinearColor, float = 0.f) {}
};
class AGameModeBase : public AActor { public: TSubclassOf<APlayerController> PlayerControllerClass; TSubclassOf<AHUD> HUDClass; TSubclassOf<APawn> DefaultPawnClass; };
struct FName { FName() {} explicit FName(const TCHAR*) {} };
struct UGameplayStatics
{
	static FString GetCurrentLevelName(const UObject*, bool bRemovePrefix = true) { (void)bRemovePrefix; return FString(); }
	static void OpenLevel(const UObject*, FName, bool bAbsolute = true, FString Options = FString()) { (void)bAbsolute; (void)Options; }
};
