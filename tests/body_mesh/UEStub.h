// Stand-in for the slice of the Unreal Engine API that the generated swimmer meshes use
// (SnorkelerBodyMesh, SnorkelerGearMesh, SnorkelerStickMesh), so tests/body_mesh/harness.cpp can build
// and check the real geometry without an engine. It is NOT the engine: signatures follow UE 5.x as the
// mesh code uses them, so a mismatch with the real engine will not show up here.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <type_traits>
#include <vector>

typedef int8_t int8; typedef int32_t int32; typedef uint32_t uint32; typedef uint8_t uint8; typedef uint16_t uint16;
typedef char TCHAR;
#define TEXT(x) x
#define INDEX_NONE (-1)
#define UE_PI 3.14159265358979323846f
#define UE_SMALL_NUMBER 1.e-8f
#define UE_ARRAY_COUNT(a) ((int32)(sizeof(a) / sizeof((a)[0])))
#define WITH_EDITORONLY_DATA 0
#define check(x)

template <typename T> void Swap(T& A, T& B) { std::swap(A, B); }
template <typename T> std::remove_reference_t<T>&& MoveTemp(T&& V) { return static_cast<std::remove_reference_t<T>&&>(V); }
template <typename Sig> using TFunctionRef = std::function<Sig>;
template <typename T> using TSharedPtr = std::shared_ptr<T>;

template <typename T> struct TArray
{
	std::vector<T> V;
	TArray() {}
	TArray(std::initializer_list<T> L) : V(L) {}
	int32 Num() const { return (int32)V.size(); }
	int32 Add(const T& Item) { V.push_back(Item); return Num() - 1; }
	T& AddDefaulted_GetRef() { V.emplace_back(); return V.back(); }
	void Append(const TArray& O) { V.insert(V.end(), O.V.begin(), O.V.end()); }
	void Reserve(int32 N) { V.reserve(N); }
	void Reset(int32 = 0) { V.clear(); }
	void SetNum(int32 N) { V.resize(N); }
	void SetNumZeroed(int32 N) { V.assign(N, T{}); }
	void Init(const T& Item, int32 N) { V.assign(N, Item); }
	T& Last() { return V.back(); }
	const T& Last() const { return V.back(); }
	T& operator[](int32 I) { return V.at(I); }
	const T& operator[](int32 I) const { return V.at(I); }
	auto begin() { return V.begin(); }
	auto end() { return V.end(); }
	auto begin() const { return V.begin(); }
	auto end() const { return V.end(); }
};
template <typename T> struct TArrayView
{
	T* P; int32 N;
	TArrayView(T* InP, int32 InN) : P(InP), N(InN) {}
	int32 Num() const { return N; }
	T& operator[](int32 I) const { return P[I]; }
	T* begin() const { return P; }
	T* end() const { return P + N; }
};
template <typename K, typename T> struct TMap
{
	std::map<K, T> M;
	const T* Find(const K& Key) const { auto It = M.find(Key); return It == M.end() ? nullptr : &It->second; }
	void Add(const K& Key, const T& Value) { M[Key] = Value; }
};
template <typename T> struct TSharedRefStub : std::shared_ptr<T>
{
	using std::shared_ptr<T>::shared_ptr;
	TSharedRefStub(std::shared_ptr<T> In) : std::shared_ptr<T>(In) {}
	T& Get() const { return *std::shared_ptr<T>::get(); }
};
template <typename T> using TSharedRef = TSharedRefStub<T>;
template <typename T> std::shared_ptr<T> MakeShared() { return std::make_shared<T>(); }

struct FMath
{
	template <typename T> static T Max(T A, T B) { return A > B ? A : B; }
	template <typename T> static T Min(T A, T B) { return A < B ? A : B; }
	static double Max(double A, float B) { return Max<double>(A, B); }
	template <typename T> static T Clamp(T V, T A, T B) { return V < A ? A : (V > B ? B : V); }
	template <typename T> static T Abs(T V) { return V < 0 ? -V : V; }
	template <typename T> static T Square(T V) { return V * V; }
	template <typename T> static T Sign(T V) { return V > 0 ? T(1) : (V < 0 ? T(-1) : T(0)); }
	template <typename T, typename U> static T Lerp(const T& A, const T& B, U T0) { return (T)(A + (B - A) * T0); }
	static float SmoothStep(float A, float B, float X)
	{
		if (X < A) { return 0.f; }
		if (X >= B) { return 1.f; }
		const float T = (B != A) ? Clamp((X - A) / (B - A), 0.f, 1.f) : 0.f;
		return T * T * (3.f - 2.f * T);
	}
	static float Sin(float V) { return std::sin(V); }
	static float Cos(float V) { return std::cos(V); }
	static float Asin(float V) { return std::asin(V); }
	static float Acos(float V) { return std::acos(V); }
	static float Atan2(float Y, float X) { return std::atan2(Y, X); }
	static float Sqrt(float V) { return std::sqrt(V); }
	static float Exp(float V) { return std::exp(V); }
	static float Exp(double V) { return (float)std::exp(V); }
	static float Pow(float A, float B) { return std::pow(A, B); }
	static float RoundToFloat(float V) { return std::floor(V + 0.5f); }
	static int32 RoundToInt32(float V) { return (int32)std::floor(V + 0.5f); }
	static int32 CeilToInt32(float V) { return (int32)std::ceil(V); }
	static bool IsNearlyEqual(float A, float B, float Tol) { return std::fabs(A - B) <= Tol; }
	static float DegreesToRadians(float D) { return D * UE_PI / 180.f; }
};

template <typename R> struct TVec2 { R X = 0, Y = 0; TVec2() {} TVec2(double A, double B) : X((R)A), Y((R)B) {} };
template <typename R> struct TVec
{
	R X = 0, Y = 0, Z = 0;
	static const TVec ZeroVector, UpVector, ForwardVector, RightVector;
	TVec() {}
	template <typename A, typename B, typename C> TVec(A InX, B InY, C InZ) : X((R)InX), Y((R)InY), Z((R)InZ) {}
	template <typename O> explicit TVec(const TVec<O>& V) : X((R)V.X), Y((R)V.Y), Z((R)V.Z) {}
	TVec operator+(const TVec& O) const { return TVec(X + O.X, Y + O.Y, Z + O.Z); }
	TVec operator-(const TVec& O) const { return TVec(X - O.X, Y - O.Y, Z - O.Z); }
	TVec operator-() const { return TVec(-X, -Y, -Z); }
	TVec operator*(R S) const { return TVec(X * S, Y * S, Z * S); }
	TVec operator/(R S) const { return TVec(X / S, Y / S, Z / S); }
	TVec& operator+=(const TVec& O) { X += O.X; Y += O.Y; Z += O.Z; return *this; }
	TVec& operator*=(R S) { X *= S; Y *= S; Z *= S; return *this; }
	R SizeSquared() const { return X * X + Y * Y + Z * Z; }
	R Size() const { return std::sqrt(SizeSquared()); }
	bool IsNearlyZero() const { return SizeSquared() < 1.e-8; }
	bool Normalize() { const R S = Size(); if (S < 1.e-8) { return false; } *this = *this / S; return true; }
	TVec GetSafeNormal(R Tol = (R)1.e-8, const TVec& Fallback = TVec()) const { const R S = SizeSquared(); return S < Tol ? Fallback : *this / std::sqrt(S); }
	static R DotProduct(const TVec& A, const TVec& B) { return A.X * B.X + A.Y * B.Y + A.Z * B.Z; }
	static TVec CrossProduct(const TVec& A, const TVec& B) { return TVec(A.Y * B.Z - A.Z * B.Y, A.Z * B.X - A.X * B.Z, A.X * B.Y - A.Y * B.X); }
};
template <typename R> const TVec<R> TVec<R>::ZeroVector(0, 0, 0);
template <typename R> const TVec<R> TVec<R>::UpVector(0, 0, 1);
template <typename R> const TVec<R> TVec<R>::ForwardVector(1, 0, 0);
template <typename R> const TVec<R> TVec<R>::RightVector(0, 1, 0);
typedef TVec<float> FVector3f;
typedef TVec<double> FVector;
typedef TVec2<double> FVector2D;
typedef TVec2<float> FVector2f;

struct FColor { uint8 B = 0, G = 0, R = 0, A = 0; FColor() {} FColor(uint8 InR, uint8 InG, uint8 InB, uint8 InA = 255) : B(InB), G(InG), R(InR), A(InA) {} };

/** Rotation as an axis and angle with the engine's double-precision quaternion layout. */
struct FQuat
{
	double X = 0, Y = 0, Z = 0, W = 1;
	FQuat() {}
	FQuat(double InX, double InY, double InZ, double InW) : X(InX), Y(InY), Z(InZ), W(InW) {}
	FQuat(const FVector& Axis, double Angle) { const double S = std::sin(Angle * 0.5); X = Axis.X * S; Y = Axis.Y * S; Z = Axis.Z * S; W = std::cos(Angle * 0.5); }
};

// ---- static mesh building: records triangles instead of making an asset ----
struct FVertexInstanceID { int32 I = -1; };
struct FVertexID { int32 I = -1; };
struct FPolygonGroupID { int32 I = -1; };
struct FName { std::string S; FName() {} FName(const char* In) : S(In) {} };
struct FMeshDescription { std::vector<FVector> P, N; std::vector<int32> Idx; };
struct FStaticMeshAttributes { FStaticMeshAttributes(FMeshDescription&) {} void Register() {} };
struct FMeshDescriptionBuilder
{
	FMeshDescription* D = nullptr;
	void SetMeshDescription(FMeshDescription* In) { D = In; }
	void EnablePolyGroups() {}
	void SetNumUVLayers(int32) {}
	FPolygonGroupID AppendPolygonGroup(FName) { return FPolygonGroupID{0}; }
	FVertexID AppendVertex(const FVector& P) { D->P.push_back(P); D->N.push_back(FVector(0, 0, 1)); return FVertexID{(int32)D->P.size() - 1}; }
	FVertexInstanceID AppendInstance(FVertexID V) { return FVertexInstanceID{V.I}; }
	void SetInstanceTangentSpace(FVertexInstanceID I, const FVector& N, const FVector&, float) { D->N[I.I] = N; }
	void SetInstanceUV(FVertexInstanceID, const FVector2D&, int32) {}
	void AppendTriangle(FVertexInstanceID A, FVertexInstanceID B, FVertexInstanceID C, FPolygonGroupID) { for (int32 I : { A.I, B.I, C.I }) { D->Idx.push_back(I); } }
};
struct UPackage {};
struct UObjectStubClass {};
enum EObjectFlags { RF_Transient };
struct FStaticMaterial { FStaticMaterial(void*, FName) {} };
struct UStaticMesh
{
	FMeshDescription Mesh;
	TArray<FStaticMaterial> Materials;
	struct FBuildMeshDescriptionsParams { bool bBuildSimpleCollision, bFastBuild, bCommitMeshDescription; };
	static UObjectStubClass* StaticClass() { return nullptr; }
	TArray<FStaticMaterial>& GetStaticMaterials() { return Materials; }
	bool BuildFromMeshDescriptions(const TArray<const FMeshDescription*>& In, const FBuildMeshDescriptionsParams&) { Mesh = *In[0]; return true; }
	void AddToRoot() {}
};
inline UPackage* GetTransientPackage() { return nullptr; }
inline FName MakeUniqueObjectName(UPackage*, UObjectStubClass*, FName N) { return N; }
template <typename T> T* NewObject(UPackage*, FName, EObjectFlags) { return new T(); }
template <typename T> bool IsValid(T* P) { return P != nullptr; }
struct FApp { static bool CanEverRender() { return true; } };
