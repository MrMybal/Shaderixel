// Shaderixel Link: session export, Shaderixel launch, result polling and reimport.
#include "ShaderixelLink.h"
#include "ShaderixelLinkSettings.h"
#include "ShaderixelPom.h"
#include "Misc/SecureHash.h"
#include "Materials/MaterialExpressionPixelNormalWS.h"

#include "AssetToolsModule.h"
#if ENGINE_MAJOR_VERSION >= 5
#include "AssetRegistry/AssetRegistryModule.h"
#else
#include "AssetRegistryModule.h"
#endif
#include "Factories/TextureFactory.h"
#include "Dom/JsonObject.h"
#include "EditorReimportHandler.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Components/DecalComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Blueprint.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SCS_Node.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Factories/MaterialFactoryNew.h"
#include "Factories/MaterialInstanceConstantFactoryNew.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/Notifications/NotificationManager.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "MaterialEditingLibrary.h"
#include "Materials/Material.h"
#if __has_include("MaterialDomain.h")
#include "MaterialDomain.h"
#endif
#include "Materials/MaterialExpressionTextureSampleParameter2D.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "StaticMeshResources.h"
#include "StaticMeshAttributes.h"
#include "MeshDescription.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionOneMinus.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "EditorFramework/AssetImportData.h"
#include "Widgets/Notifications/SNotificationList.h"

#if PLATFORM_WINDOWS
#include "Windows/WindowsHWrapper.h"
#endif

#define LOCTEXT_NAMESPACE "ShaderixelLink"

namespace
{
const TCHAR* MasterMaterialPath = TEXT("/Game/Shaderixel/M_ShaderixelPBR2.M_ShaderixelPBR2");

#if SX_UE5
using FSxVec3 = FVector3f;
using FSxVec2 = FVector2f;
#else
using FSxVec3 = FVector;
using FSxVec2 = FVector2D;
#endif

// Static mesh from the OBJ written by Shaderixel (Y up, file units): Unreal X = -Z, Y = X, Z = Y, times Scale.
UStaticMesh* BuildStaticMeshFromObj(const FString& ObjFile, const FString& PackagePath, const FString& AssetName, float Scale, UMaterialInterface* Material,
	FString& Error, bool bPreciseUVs = false)
{
	TArray<FString> Lines;
	if (!FFileHelper::LoadFileToStringArray(Lines, *ObjFile))
	{
		Error = TEXT("OBJ illisible : ") + ObjFile;
		return nullptr;
	}
	TArray<FSxVec3> P, N;
	TArray<FSxVec2> T;
	struct FCorner { int32 V, T, N; };
	TArray<FCorner> Corners;  // 3 per triangle
	auto ToUnreal = [Scale](float X, float Y, float Z) { return FSxVec3(-Z * Scale, X * Scale, Y * Scale); };
	for (const FString& Raw : Lines)
	{
		FString L = Raw.TrimStartAndEnd();
		TArray<FString> Tok;
		L.ParseIntoArrayWS(Tok);
		if (Tok.Num() == 0)
			continue;
		if (Tok[0] == TEXT("v") && Tok.Num() >= 4)
			P.Add(ToUnreal(FCString::Atof(*Tok[1]), FCString::Atof(*Tok[2]), FCString::Atof(*Tok[3])));
		else if (Tok[0] == TEXT("vn") && Tok.Num() >= 4)
		{
			FSxVec3 V = ToUnreal(FCString::Atof(*Tok[1]), FCString::Atof(*Tok[2]), FCString::Atof(*Tok[3]));
			N.Add(V.GetSafeNormal());
		}
		else if (Tok[0] == TEXT("vt") && Tok.Num() >= 3)
			T.Add(FSxVec2(FCString::Atof(*Tok[1]), 1.0f - FCString::Atof(*Tok[2])));
		else if (Tok[0] == TEXT("f") && Tok.Num() >= 4)
		{
			TArray<FCorner> Poly;
			for (int32 i = 1; i < Tok.Num(); ++i)
			{
				TArray<FString> Parts;
				Tok[i].ParseIntoArray(Parts, TEXT("/"), false);
				auto Idx = [](const TArray<FString>& A, int32 k, int32 Count) {
					if (k >= A.Num() || A[k].IsEmpty())
						return -1;
					const int32 I = FCString::Atoi(*A[k]);
					return I < 0 ? Count + I : I - 1;
				};
				Poly.Add({Idx(Parts, 0, P.Num()), Idx(Parts, 1, T.Num()), Idx(Parts, 2, N.Num())});
			}
			for (int32 i = 1; i + 1 < Poly.Num(); ++i)
			{
				Corners.Add(Poly[0]);
				Corners.Add(Poly[i]);
				Corners.Add(Poly[i + 1]);
			}
		}
	}
	if (P.Num() == 0 || Corners.Num() < 3)
	{
		Error = TEXT("OBJ vide : ") + ObjFile;
		return nullptr;
	}
	const FString PackageName = PackagePath / AssetName;
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, *(PackageName + TEXT(".") + AssetName), nullptr, LOAD_NoWarn | LOAD_Quiet);
	const bool bNew = Mesh == nullptr;
	if (bNew)
	{
		UPackage* Package = SX_CREATE_PACKAGE(*PackageName);
		if (!Package)
		{
			Error = TEXT("paquet impossible : ") + PackageName;
			return nullptr;
		}
		Mesh = NewObject<UStaticMesh>(Package, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
	}
	Mesh->Modify();
	if (Mesh->GetNumSourceModels() == 0)
		Mesh->AddSourceModel();
	FStaticMeshSourceModel& Src = Mesh->GetSourceModel(0);
	Src.BuildSettings.bRecomputeNormals = false;
	Src.BuildSettings.bRecomputeTangents = true;
	// Half UVs lose fractions of a texel on repeated high-frequency height maps.
	if (bPreciseUVs) Src.BuildSettings.bUseFullPrecisionUVs = true;
	Src.BuildSettings.bGenerateLightmapUVs = true;
	Src.BuildSettings.SrcLightmapIndex = 0;
	Src.BuildSettings.DstLightmapIndex = 1;
	FMeshDescription* MD = Mesh->CreateMeshDescription(0);
	if (!MD)
	{
		Error = TEXT("description de maillage impossible");
		return nullptr;
	}
	FStaticMeshAttributes Attr(*MD);
	Attr.Register();
	auto Positions = Attr.GetVertexPositions();
	auto Normals = Attr.GetVertexInstanceNormals();
	auto UVs = Attr.GetVertexInstanceUVs();
#if SX_UE5
	UVs.SetNumChannels(1);
#else
	UVs.SetNumIndices(1);
#endif
	TArray<FVertexID> VertexIds;
	VertexIds.Reserve(P.Num());
	for (const FSxVec3& V : P)
	{
		const FVertexID Id = MD->CreateVertex();
		Positions[Id] = V;
		VertexIds.Add(Id);
	}
	const FPolygonGroupID Group = MD->CreatePolygonGroup();
	Attr.GetPolygonGroupMaterialSlotNames()[Group] = FName(TEXT("Shaderixel"));
	for (int32 c = 0; c + 2 < Corners.Num(); c += 3)
	{
		TArray<FVertexInstanceID> Tri;
		bool bOk = true;
		for (int32 k = 0; k < 3; ++k)
		{
			const FCorner& K = Corners[c + k];
			if (!P.IsValidIndex(K.V))
			{
				bOk = false;
				break;
			}
			const FVertexInstanceID VI = MD->CreateVertexInstance(VertexIds[K.V]);
			Normals[VI] = N.IsValidIndex(K.N) ? N[K.N] : FSxVec3(0, 0, 1);
			UVs.Set(VI, 0, T.IsValidIndex(K.T) ? T[K.T] : FSxVec2(0, 0));
			Tri.Add(VI);
		}
		if (bOk)
			MD->CreatePolygon(Group, Tri);
	}
	Mesh->CommitMeshDescription(0);
	TArray<FStaticMaterial>& Materials = SX_STATIC_MATERIALS(Mesh);
	if (Materials.Num() == 0)
		Materials.Add(FStaticMaterial(Material, FName(TEXT("Shaderixel")), FName(TEXT("Shaderixel"))));
	else
		Materials[0].MaterialInterface = Material;
	Mesh->Build(false);
	Mesh->PostEditChange();
	Mesh->MarkPackageDirty();
	if (bNew)
		FAssetRegistryModule::AssetCreated(Mesh);
	return Mesh;
}

TextureCompressionSettings CompressionFromName(const FString& Name, TextureCompressionSettings Def)
{
	if (Name == TEXT("BC7"))
		return TC_BC7;
	if (Name == TEXT("Normalmap"))
		return TC_Normalmap;
	if (Name == TEXT("Masks"))
		return TC_Masks;
	if (Name == TEXT("Grayscale"))
		return TC_Grayscale;
	if (Name == TEXT("Default"))
		return TC_Default;
	return Def;
}

FString Sanitize(const FString& In)
{
	FString Out;
	for (TCHAR C : In)
		Out.AppendChar(FChar::IsAlnum(C) || C == TEXT('_') || C == TEXT('-') ? C : TEXT('_'));
	return Out;
}

// Role of a texture from its parameter / asset name (and its compression).
FString RoleFromName(const FString& InName, const UTexture* Texture)
{
	const FString N = InName.ToLower();
	// Normal first ("normal" contains "orm"); ORM as a whole word only.
	if ((Texture && Texture->CompressionSettings == TC_Normalmap) || N.Contains(TEXT("normal")) || N.EndsWith(TEXT("_n")) || N.Contains(TEXT("nrm")))
		return TEXT("Normal");
	if (N == TEXT("orm") || N.EndsWith(TEXT("_orm")) || N.StartsWith(TEXT("orm_")) || N.Contains(TEXT("_orm_")) || N.Contains(TEXT("occlusionroughnessmetal")) ||
		N.EndsWith(TEXT("_arm")))
		return TEXT("ORM");
	if (N.Contains(TEXT("basecolor")) || N.Contains(TEXT("base_color")) || N.Contains(TEXT("albedo")) || N.Contains(TEXT("diffuse")) || N.EndsWith(TEXT("_bc")) ||
		N.EndsWith(TEXT("_d")) || N.EndsWith(TEXT("_col")) || N == TEXT("color") || N.EndsWith(TEXT("_color")))
		return TEXT("BaseColor");
	if (N.Contains(TEXT("rough")))
		return TEXT("Roughness");
	if (N.Contains(TEXT("metal")))
		return TEXT("Metallic");
	if (N.Contains(TEXT("occlusion")) || N.EndsWith(TEXT("_ao")) || N == TEXT("ao"))
		return TEXT("AO");
	if (N.Contains(TEXT("emiss")))
		return TEXT("Emissive");
	if (N.Contains(TEXT("height")) || N.Contains(TEXT("displace")))
		return TEXT("Height");
	return FString();
}

bool IsDataRole(const FString& Role)
{
	return Role == TEXT("ORM") || Role == TEXT("Roughness") || Role == TEXT("Metallic") || Role == TEXT("AO") || Role == TEXT("Height");
}

bool SaveJson(const TSharedRef<FJsonObject>& Obj, const FString& File)
{
	FString Text;
	TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
	if (!FJsonSerializer::Serialize(Obj, Writer))
		return false;
	return FFileHelper::SaveStringToFile(Text, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
}

TSharedPtr<FJsonObject> LoadJson(const FString& File)
{
	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *File))
		return nullptr;
	TSharedPtr<FJsonObject> Obj;
	TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(Text);
	if (!FJsonSerializer::Deserialize(Reader, Obj))
		return nullptr;
	return Obj;
}

// Mip 0 of the texture's source as PNG (8 bits BGRA, or 16 bits RGBA for 16-bit sources).
bool ExportTexturePng(UTexture2D* Texture, const FString& File, FString& Error)
{
	FTextureSource& Src = Texture->Source;
	if (!Src.IsValid())
	{
		Error = TEXT("pas de données source");
		return false;
	}
	const int32 W = Src.GetSizeX(), H = Src.GetSizeY();
	TArray64<uint8> Data;
	if (!Src.GetMipData(Data, 0))
	{
		Error = TEXT("lecture des pixels impossible");
		return false;
	}
	IImageWrapperModule& Wrappers = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	TSharedPtr<IImageWrapper> Png = Wrappers.CreateImageWrapper(EImageFormat::PNG);
	const int64 Pixels = (int64)W * H;
	bool bOk = false;
	switch (Src.GetFormat())
	{
	case TSF_BGRA8:
		bOk = Png->SetRaw(Data.GetData(), Data.Num(), W, H, ERGBFormat::BGRA, 8);
		break;
	case TSF_G8:
	{
		TArray64<uint8> Bgra;
		Bgra.SetNumUninitialized(Pixels * 4);
		for (int64 i = 0; i < Pixels; ++i)
		{
			Bgra[i * 4] = Bgra[i * 4 + 1] = Bgra[i * 4 + 2] = Data[i];
			Bgra[i * 4 + 3] = 255;
		}
		bOk = Png->SetRaw(Bgra.GetData(), Bgra.Num(), W, H, ERGBFormat::BGRA, 8);
		break;
	}
	case TSF_RGBA16:
		bOk = Png->SetRaw(Data.GetData(), Data.Num(), W, H, ERGBFormat::RGBA, 16);
		break;
	case TSF_G16:
	{
		TArray64<uint16> Rgba;
		Rgba.SetNumUninitialized(Pixels * 4);
		const uint16* G = (const uint16*)Data.GetData();
		for (int64 i = 0; i < Pixels; ++i)
		{
			Rgba[i * 4] = Rgba[i * 4 + 1] = Rgba[i * 4 + 2] = G[i];
			Rgba[i * 4 + 3] = 65535;
		}
		bOk = Png->SetRaw(Rgba.GetData(), Rgba.Num() * 2, W, H, ERGBFormat::RGBA, 16);
		break;
	}
	case TSF_RGBA16F:
	{
		// Float sources: values clamped to 0..1, written as 16-bit (the reimported texture stays 16 bits).
		TArray64<uint16> Rgba;
		Rgba.SetNumUninitialized(Pixels * 4);
		const FFloat16* F = (const FFloat16*)Data.GetData();
		for (int64 i = 0; i < Pixels * 4; ++i)
			Rgba[i] = (uint16)FMath::RoundToInt(FMath::Clamp(F[i].GetFloat(), 0.0f, 1.0f) * 65535.0f);
		bOk = Png->SetRaw(Rgba.GetData(), Rgba.Num() * 2, W, H, ERGBFormat::RGBA, 16);
		break;
	}
	default:
		Error = TEXT("format source non pris en charge (HDR / RGBE)");
		return false;
	}
	if (!bOk)
	{
		Error = TEXT("encodage PNG impossible");
		return false;
	}
	const TArray64<uint8> Bytes = Png->GetCompressed();
	return FFileHelper::SaveArrayToFile(Bytes, *File);
}

// OBJ of the triangles of one material slot (LOD 0), meters. OBJ is right-handed Y up (Shaderixel flips z when
// loading): Unreal (x, y, z) -> (y, z, -x), so the model is not mirrored once loaded.
bool BuildMeshObj(UStaticMesh* Mesh, int32 Slot, int32 UVChannel, FString& Out, FString& Error)
{
	const FStaticMeshRenderData* RenderData = SX_RENDER_DATA(Mesh);
	if (!RenderData || RenderData->LODResources.Num() == 0)
	{
		Error = TEXT("maillage sans données de rendu");
		return false;
	}
	const FStaticMeshLODResources& LOD = RenderData->LODResources[0];
	const uint32 NumVerts = LOD.VertexBuffers.PositionVertexBuffer.GetNumVertices();
	const uint32 NumUV = LOD.VertexBuffers.StaticMeshVertexBuffer.GetNumTexCoords();
	if (NumVerts == 0 || NumUV == 0)
	{
		Error = TEXT("maillage sans UV");
		return false;
	}
	const uint32 UV = (uint32)FMath::Clamp(UVChannel, 0, (int32)NumUV - 1);
	TArray<uint32> Indices;
	LOD.IndexBuffer.GetCopy(Indices);
	TArray<int32> Remap;
	Remap.Init(INDEX_NONE, NumVerts);
	TArray<uint32> Used;
	TArray<int32> Tris;
	for (const FStaticMeshSection& Section : LOD.Sections)
	{
		if (Section.MaterialIndex != Slot)
			continue;
		for (uint32 i = 0; i < Section.NumTriangles * 3; ++i)
		{
			const uint32 V = Indices[Section.FirstIndex + i];
			if (Remap[V] == INDEX_NONE)
			{
				Remap[V] = Used.Num();
				Used.Add(V);
			}
			Tris.Add(Remap[V]);
		}
	}
	if (Tris.Num() == 0)
	{
		Error = TEXT("aucun triangle pour cet emplacement de matériau");
		return false;
	}
	Out.Reset();
	Out.Reserve(Used.Num() * 110 + Tris.Num() * 12);
	Out += FString::Printf(TEXT("# Shaderixel Link: %s, slot %d, UV %u (Y up, meters)\no %s\n"), *Mesh->GetName(), Slot, UV, *Sanitize(Mesh->GetName()));
	for (uint32 V : Used)
	{
		const auto& P = LOD.VertexBuffers.PositionVertexBuffer.VertexPosition(V);
		Out += FString::Printf(TEXT("v %.6f %.6f %.6f\n"), P.Y * 0.01f, P.Z * 0.01f, -P.X * 0.01f);
	}
	for (uint32 V : Used)
	{
		const auto N = LOD.VertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(V);
		Out += FString::Printf(TEXT("vn %.5f %.5f %.5f\n"), (float)N.Y, (float)N.Z, -(float)N.X);
	}
	for (uint32 V : Used)
	{
		const auto T = LOD.VertexBuffers.StaticMeshVertexBuffer.GetVertexUV(V, UV);
		Out += FString::Printf(TEXT("vt %.6f %.6f\n"), (float)T.X, 1.0f - (float)T.Y);
	}
	for (int32 i = 0; i + 2 < Tris.Num(); i += 3)
	{
		const int32 A = Tris[i] + 1, B = Tris[i + 1] + 1, C = Tris[i + 2] + 1;
		Out += FString::Printf(TEXT("f %d/%d/%d %d/%d/%d %d/%d/%d\n"), A, A, A, B, B, B, C, C, C);
	}
	return true;
}

TSharedRef<FJsonObject> OutputJson(const FString& Role, const FString& File, const FString& Asset)
{
	TSharedRef<FJsonObject> O = MakeShared<FJsonObject>();
	O->SetStringField(TEXT("role"), Role);
	O->SetStringField(TEXT("file"), File);
	O->SetStringField(TEXT("asset"), Asset);
	return O;
}
}  // namespace

FShaderixelLink& FShaderixelLink::Get()
{
	static FShaderixelLink Instance;
	return Instance;
}

FString FShaderixelLink::LinkDir()
{
	return FPaths::Combine(FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA")), TEXT("Shaderixel"), TEXT("Link"));
}

void FShaderixelLink::Notify(const FString& Message, bool bError)
{
	if (!FSlateApplication::IsInitialized())  // commandlets (tests): the log only
	{
		UE_LOG(LogTemp, Display, TEXT("Shaderixel Link: %s"), *Message);
		return;
	}
	FNotificationInfo Info(FText::FromString(Message));
	Info.ExpireDuration = bError ? 8.0f : 4.0f;
	Info.bUseLargeFont = false;
	TSharedPtr<SNotificationItem> Item = FSlateNotificationManager::Get().AddNotification(Info);
	if (Item.IsValid())
		Item->SetCompletionState(bError ? SNotificationItem::CS_Fail : SNotificationItem::CS_Success);
	if (bError)
	{
		UE_LOG(LogTemp, Warning, TEXT("Shaderixel Link: %s"), *Message);
	}
	else
	{
		UE_LOG(LogTemp, Log, TEXT("Shaderixel Link: %s"), *Message);
	}
}

bool FShaderixelLink::Launch(const FString& SessionFile)
{
	// Automated tests: a separate, minimized Shaderixel with extra arguments (never the user's instance).
	const FString TestArgs = FPlatformMisc::GetEnvironmentVariable(TEXT("SHADERIXEL_LINK_TEST_ARGS"));
	const FString Exe = FindExecutable();
	// A running Shaderixel takes the session from its inbox.
	if (TSharedPtr<FJsonObject> Inst = TestArgs.IsEmpty() ? LoadJson(FPaths::Combine(LinkDir(), TEXT("instance.json"))) : nullptr)
	{
		const uint32 Pid = (uint32)Inst->GetNumberField(TEXT("pid"));
		FString RunningExe;
		if (!Exe.IsEmpty() && Inst->TryGetStringField(TEXT("exe"), RunningExe) && FPaths::IsSamePath(RunningExe, Exe)
			&& Pid && FPlatformProcess::IsApplicationRunning(Pid))
		{
			TSharedRef<FJsonObject> Req = MakeShared<FJsonObject>();
			Req->SetStringField(TEXT("session"), SessionFile);
			const FString Inbox = FPaths::Combine(LinkDir(), TEXT("inbox"));
			IFileManager::Get().MakeDirectory(*Inbox, true);
			const FString Tmp = FPaths::Combine(Inbox, FString::Printf(TEXT("%lld.tmp"), FDateTime::UtcNow().GetTicks()));
			if (SaveJson(Req, Tmp) && IFileManager::Get().Move(*FPaths::ChangeExtension(Tmp, TEXT("json")), *Tmp))
			{
#if PLATFORM_WINDOWS
				::AllowSetForegroundWindow((DWORD)Pid);
#endif
				return true;
			}
		}
	}
	if (Exe.IsEmpty())
	{
		Notify(TEXT("Shaderixel introuvable : lancez Shaderixel une fois, ou réglez son chemin dans Project Settings > Plugins > Shaderixel Link."), true);
		return false;
	}
	const FString Args = FString::Printf(TEXT("--link \"%s\" %s"), *SessionFile, *TestArgs);
	FProcHandle Proc = FPlatformProcess::CreateProc(*Exe, *Args, true, !TestArgs.IsEmpty(), false, nullptr, 0, *FPaths::GetPath(Exe), nullptr);
	if (!Proc.IsValid())
	{
		Notify(TEXT("Impossible de lancer Shaderixel : ") + Exe, true);
		return false;
	}
	FPlatformProcess::CloseProc(Proc);
	return true;
}

void FShaderixelLink::PaintMesh(UStaticMesh* Mesh, int32 Slot)
{
	if (!Mesh)
		return;
	const UShaderixelLinkSettings* Settings = GetDefault<UShaderixelLinkSettings>();
	const TArray<FStaticMaterial>& Materials = SX_STATIC_MATERIALS(Mesh);
	Slot = FMath::Clamp(Slot, 0, FMath::Max(Materials.Num() - 1, 0));
	FString Name = Mesh->GetName();
	if (Materials.Num() > 1)
		Name += TEXT("_") + (Materials[Slot].MaterialSlotName.IsNone() ? FString::FromInt(Slot) : Materials[Slot].MaterialSlotName.ToString());
	Name = Sanitize(Name);
	const uint32 Hash = FCrc::StrCrc32(*(Mesh->GetPathName() + TEXT("#") + FString::FromInt(Slot)));
	FShaderixelSession S;
	S.Id = FString::Printf(TEXT("%s_%08x"), *Name, Hash);
	S.Dir = FPaths::Combine(LinkDir(), TEXT("sessions"), S.Id);
	S.Kind = TEXT("mesh");
	S.Name = Name;
	S.Mesh = Mesh;
	S.Slot = Slot;
	IFileManager& FM = IFileManager::Get();
	FM.MakeDirectory(*FPaths::Combine(S.Dir, TEXT("in")), true);
	FM.MakeDirectory(*FPaths::Combine(S.Dir, TEXT("out")), true);

	// Geometry of the slot.
	FString Obj, Error;
	if (!BuildMeshObj(Mesh, Slot, Settings->UVChannel, Obj, Error))
	{
		Notify(FString::Printf(TEXT("%s : %s"), *Mesh->GetName(), *Error), true);
		return;
	}
	FFileHelper::SaveStringToFile(Obj, *FPaths::Combine(S.Dir, TEXT("mesh.obj")));
	// The Shaderixel project of an earlier session is reused while the geometry is the same.
	const FString MeshHash = FString::Printf(TEXT("%08x"), FCrc::StrCrc32(*Obj));
	FString OldHash;
	FFileHelper::LoadFileToString(OldHash, *FPaths::Combine(S.Dir, TEXT("mesh.hash")));
	const FString Project = FPaths::Combine(S.Dir, TEXT("project.sx3d"));
	const bool bReuse = FPaths::FileExists(Project) && OldHash == MeshHash;
	if (!bReuse)
		FM.Delete(*Project, false, true, true);
	FFileHelper::SaveStringToFile(MeshHash, *FPaths::Combine(S.Dir, TEXT("mesh.hash")));

	// The slot material's textures (parameters): painted in place.
	TArray<TSharedPtr<FJsonValue>> Inputs, Outputs;
	int32 Resolution = 0;
	if (UMaterialInterface* Material = Mesh->GetMaterial(Slot))
	{
		TArray<FMaterialParameterInfo> Infos;
		TArray<FGuid> Ids;
		Material->GetAllTextureParameterInfo(Infos, Ids);
		TSet<FString> Roles;
		for (const FMaterialParameterInfo& Info : Infos)
		{
			UTexture* Value = nullptr;
			if (!Material->GetTextureParameterValue(Info, Value) || !Value)
				continue;
			UTexture2D* Tex = Cast<UTexture2D>(Value);
			if (!Tex || Tex->GetPathName().StartsWith(TEXT("/Engine/")))
				continue;
			FString Role = RoleFromName(Info.Name.ToString(), Tex);
			if (Role.IsEmpty())
				Role = RoleFromName(Tex->GetName(), Tex);
			if (Role.IsEmpty() || Roles.Contains(Role))
				continue;
			const FString InFile = FPaths::Combine(S.Dir, TEXT("in"), Role + TEXT(".png"));
			if (!bReuse && !ExportTexturePng(Tex, InFile, Error))
			{
				Notify(FString::Printf(TEXT("%s : %s"), *Tex->GetName(), *Error), true);
				continue;
			}
			Roles.Add(Role);
			Resolution = FMath::Max(Resolution, (int32)FMath::Max(Tex->Source.GetSizeX(), Tex->Source.GetSizeY()));
			TSharedRef<FJsonObject> In = OutputJson(Role, TEXT("in/") + Role + TEXT(".png"), Tex->GetPathName());
			Inputs.Add(MakeShared<FJsonValueObject>(In));
			const FString OutFile = FPaths::Combine(S.Dir, TEXT("out"), Tex->GetName() + TEXT(".png"));
			Outputs.Add(MakeShared<FJsonValueObject>(OutputJson(Role, OutFile, Tex->GetPathName())));
			S.Outputs.Add({Role, OutFile, Tex->GetPathName()});
		}
	}
	if (S.Outputs.Num() == 0)
	{
		// No texture yet: new BaseColor / Normal / ORM next to the mesh (and a material instance).
		S.bNewTextures = true;
		const FString Folder = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / Settings->NewAssetsFolder;
		const TCHAR* Roles[][2] = {{TEXT("BaseColor"), TEXT("BC")}, {TEXT("Normal"), TEXT("N")}, {TEXT("ORM"), TEXT("ORM")}};
		for (const auto& R : Roles)
		{
			const FString AssetName = FString::Printf(TEXT("T_%s_%s"), *Name, R[1]);
			const FString Asset = Folder / AssetName + TEXT(".") + AssetName;
			const FString OutFile = FPaths::Combine(S.Dir, TEXT("out"), AssetName + TEXT(".png"));
			Outputs.Add(MakeShared<FJsonValueObject>(OutputJson(R[0], OutFile, Asset)));
			S.Outputs.Add({R[0], OutFile, Asset});
		}
	}

	TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
	J->SetStringField(TEXT("format"), TEXT("shaderixel-link"));
	J->SetNumberField(TEXT("version"), 1);
	J->SetStringField(TEXT("id"), S.Id);
	J->SetStringField(TEXT("kind"), S.Kind);
	J->SetStringField(TEXT("host"), FString::Printf(TEXT("Unreal Engine %d.%d"), ENGINE_MAJOR_VERSION, ENGINE_MINOR_VERSION));
	J->SetStringField(TEXT("asset"), Mesh->GetPathName());
	J->SetStringField(TEXT("name"), Name);
	J->SetStringField(TEXT("mesh"), TEXT("mesh.obj"));
	J->SetNumberField(TEXT("slot"), Slot);
	J->SetNumberField(TEXT("resolution"), Resolution > 0 ? Resolution : Settings->NewTextureResolution);
	if (bReuse)
		J->SetStringField(TEXT("project"), TEXT("project.sx3d"));
	J->SetArrayField(TEXT("textures"), Inputs);
	J->SetArrayField(TEXT("outputs"), Outputs);
	const FString SessionFile = FPaths::Combine(S.Dir, TEXT("session.json"));
	SaveJson(J, SessionFile);

	S.ResultStamp = FM.GetTimeStamp(*FPaths::Combine(S.Dir, TEXT("result.json")));
	Sessions.RemoveAll([&](const FShaderixelSession& O) { return O.Id == S.Id; });
	Sessions.Add(S);
	if (Launch(SessionFile))
		Notify(FString::Printf(TEXT("%s ouvert dans Shaderixel%s"), *Name, S.bNewTextures ? TEXT(" (nouvelles textures)") : TEXT("")));
}

void FShaderixelLink::EditTexture(UTexture2D* Texture)
{
	if (!Texture)
		return;
	FShaderixelSession S;
	S.Name = Sanitize(Texture->GetName());
	S.Id = FString::Printf(TEXT("%s_%08x"), *S.Name, FCrc::StrCrc32(*Texture->GetPathName()));
	S.Dir = FPaths::Combine(LinkDir(), TEXT("sessions"), S.Id);
	S.Kind = TEXT("texture");
	S.Texture = Texture;
	IFileManager& FM = IFileManager::Get();
	FM.MakeDirectory(*FPaths::Combine(S.Dir, TEXT("in")), true);
	FM.MakeDirectory(*FPaths::Combine(S.Dir, TEXT("out")), true);
	FString Error;
	const FString InFile = FPaths::Combine(S.Dir, TEXT("in"), S.Name + TEXT(".png"));
	if (!ExportTexturePng(Texture, InFile, Error))
	{
		Notify(FString::Printf(TEXT("%s : %s"), *Texture->GetName(), *Error), true);
		return;
	}
	const FString OutFile = FPaths::Combine(S.Dir, TEXT("out"), S.Name + TEXT(".png"));
	S.Outputs.Add({TEXT("Image"), OutFile, Texture->GetPathName()});
	TSharedRef<FJsonObject> J = MakeShared<FJsonObject>();
	J->SetStringField(TEXT("format"), TEXT("shaderixel-link"));
	J->SetNumberField(TEXT("version"), 1);
	J->SetStringField(TEXT("id"), S.Id);
	J->SetStringField(TEXT("kind"), S.Kind);
	J->SetStringField(TEXT("host"), FString::Printf(TEXT("Unreal Engine %d.%d"), ENGINE_MAJOR_VERSION, ENGINE_MINOR_VERSION));
	J->SetStringField(TEXT("asset"), Texture->GetPathName());
	J->SetStringField(TEXT("name"), S.Name);
	J->SetStringField(TEXT("image"), TEXT("in/") + S.Name + TEXT(".png"));
	J->SetStringField(TEXT("output"), OutFile);
	J->SetBoolField(TEXT("srgb"), Texture->SRGB);
	// The Shaderixel document of an earlier session keeps its layers (until the texture is replaced from elsewhere).
	if (FPaths::FileExists(FPaths::Combine(S.Dir, TEXT("image.sxl"))))
		J->SetStringField(TEXT("project"), TEXT("image.sxl"));
	const FString SessionFile = FPaths::Combine(S.Dir, TEXT("session.json"));
	SaveJson(J, SessionFile);
	S.ResultStamp = FM.GetTimeStamp(*FPaths::Combine(S.Dir, TEXT("result.json")));
	Sessions.RemoveAll([&](const FShaderixelSession& O) { return O.Id == S.Id; });
	Sessions.Add(S);
	if (Launch(SessionFile))
		Notify(FString::Printf(TEXT("%s ouverte dans Shaderixel"), *Texture->GetName()));
}

bool FShaderixelLink::Tick(float)
{
	IFileManager& FM = IFileManager::Get();
	for (FShaderixelSession& S : Sessions)
	{
		const FDateTime Stamp = FM.GetTimeStamp(*FPaths::Combine(S.Dir, TEXT("result.json")));
		if (Stamp == FDateTime::MinValue() || Stamp <= S.ResultStamp)
			continue;
		S.ResultStamp = Stamp;
		ApplyResult(S);
	}
	return true;
}

UTexture* FShaderixelLink::ImportOrReimport(const FShaderixelOutput& Out, bool& bCreated)
{
	bCreated = false;
	if (UTexture* Existing = LoadObject<UTexture>(nullptr, *Out.AssetPath, nullptr, LOAD_NoWarn | LOAD_Quiet))
	{
		// Same asset, new pixels (its settings stay: compression, sRGB, LOD group...).
#if SX_UE_AT_LEAST(4, 26)
		if (FReimportManager::Instance()->Reimport(Existing, false, false, Out.File, nullptr, INDEX_NONE, false, true))
#else
		if (FReimportManager::Instance()->Reimport(Existing, false, false, Out.File, nullptr, INDEX_NONE, false))
#endif
			return Existing;
		return nullptr;
	}
	const FString PackageName = FPackageName::ObjectPathToPackageName(Out.AssetPath);
	const FString AssetName = FPackageName::GetShortName(PackageName);
	// The texture factory directly (same path on every engine version, no import pipeline UI).
	UPackage* Package = SX_CREATE_PACKAGE(*PackageName);
	if (!Package)
		return nullptr;
	UTextureFactory* Factory = NewObject<UTextureFactory>();
	Factory->AddToRoot();
	UTextureFactory::SuppressImportOverwriteDialog();
	bool bCancelled = false;
	UObject* Created = Factory->FactoryCreateFile(UTexture2D::StaticClass(), Package, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional, Out.File,
		nullptr, GWarn, bCancelled);
	Factory->RemoveFromRoot();
	UTexture* Tex = Cast<UTexture>(Created);
	if (!Tex)
		return nullptr;
	FAssetRegistryModule::AssetCreated(Tex);
	Package->MarkPackageDirty();
	Tex->Modify();
	if (!Out.Compression.IsEmpty() || Out.SRGB >= 0)
	{
		// Material description: its own settings.
		Tex->CompressionSettings = CompressionFromName(Out.Compression, Tex->CompressionSettings);
		if (Out.SRGB >= 0)
			Tex->SRGB = Out.SRGB != 0;
	}
	else if (Out.Role == TEXT("Normal"))
	{
		Tex->SRGB = false;
		Tex->CompressionSettings = TC_Normalmap;
	}
	else if (Out.Role == TEXT("ORM"))
	{
		Tex->SRGB = false;
		Tex->CompressionSettings = TC_Masks;
	}
	else if (IsDataRole(Out.Role))
	{
		Tex->SRGB = false;
		Tex->CompressionSettings = TC_Grayscale;
	}
	Tex->PostEditChange();
	Tex->MarkPackageDirty();
	bCreated = true;
	return Tex;
}

UMaterial* FShaderixelLink::EnsureMasterMaterial(const TMap<FString, UTexture*>& Textures, bool bTiledPom, bool bSurface, bool bSubsurface, bool bDetail)
{
	UTexture* Height = Textures.FindRef(TEXT("Height"));
	// A separate parent preserves existing bounded projects and the decal atlas guard.
	const bool bIce = Textures.Contains(TEXT("IceMask"));
	if (bIce && Height) return nullptr;
	const TCHAR* ParentPath = bIce ? TEXT("/Game/Shaderixel/M_ShaderixelIce.M_ShaderixelIce") : !Height ? MasterMaterialPath : bTiledPom ?
		TEXT("/Game/Shaderixel/M_ShaderixelPBR_POM_Tiled.M_ShaderixelPBR_POM_Tiled") :
		TEXT("/Game/Shaderixel/M_ShaderixelPBR_POM_HQ.M_ShaderixelPBR_POM_HQ");
	FString ExtendedPath;
	if (bSurface)
	{
		FString Variant = bIce ? TEXT("Mask") : bSubsurface ? TEXT("SSS") : TEXT("Coat");
		if (Height) Variant += bTiledPom ? TEXT("_Tiled") : TEXT("_POM");
		const FString Label = FString(bDetail ? TEXT("M_ShaderixelSurface2_") : TEXT("M_ShaderixelSurface1_")) + Variant;
		ExtendedPath = TEXT("/Game/Shaderixel/") + Label + TEXT(".") + Label;
		ParentPath = *ExtendedPath;
	}
	if (UMaterial* Master = LoadObject<UMaterial>(nullptr, ParentPath, nullptr, LOAD_NoWarn | LOAD_Quiet))
		return Master;
	// BaseColor, Normal, ORM (R occlusion, G roughness, B metallic), Emissive x EmissiveStrength.
	IAssetTools& Tools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	UMaterialFactoryNew* Factory = NewObject<UMaterialFactoryNew>();
	UMaterial* Master = Cast<UMaterial>(Tools.CreateAsset(FPackageName::ObjectPathToObjectName(FString(ParentPath)), TEXT("/Game/Shaderixel"), UMaterial::StaticClass(), Factory));
	if (!Master)
		return nullptr;
	FShaderixelPom Pom;
	if (!Pom.Build(Master, Height, bTiledPom, bSurface)) return nullptr;
	auto Param = [&](const TCHAR* ParamName, int32 Y, EMaterialSamplerType Sampler, const TCHAR* Fallback) -> UMaterialExpressionTextureSampleParameter2D*
	{
		// Default texture: the first imported one, otherwise an engine texture of the same kind.
		UTexture* Tex = nullptr;
		if (UTexture* const* Found = Textures.Find(ParamName))
			Tex = *Found;
		if (!Tex && Fallback)
			Tex = LoadObject<UTexture>(nullptr, Fallback, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Tex)
			return nullptr;
		auto* E = Cast<UMaterialExpressionTextureSampleParameter2D>(
			UMaterialEditingLibrary::CreateMaterialExpression(Master, UMaterialExpressionTextureSampleParameter2D::StaticClass(), -520, Y));
		if (!E)
			return nullptr;
		E->ParameterName = ParamName;
		E->Texture = Tex;
		E->SamplerType = Sampler;
		Pom.Connect(E);
		return E;
	};
	if (bIce || bSubsurface)
	{
		Master->BlendMode = BLEND_Opaque;
		Master->SetShadingModel(MSM_Subsurface);
		auto Node = [&](UClass* Class, int32 X, int32 Y) {
			return UMaterialEditingLibrary::CreateMaterialExpression(Master, Class, X, Y);
		};
		auto* Mask = Param(TEXT("IceMask"), 1160, SAMPLERTYPE_Masks, nullptr);
		auto* Weight = Cast<UMaterialExpressionCustom>(Node(UMaterialExpressionCustom::StaticClass(), -300, 1270));
		auto* Tint = Cast<UMaterialExpressionVectorParameter>(Node(UMaterialExpressionVectorParameter::StaticClass(), -300, 1580));
		auto* Color = Cast<UMaterialExpressionMultiply>(Node(UMaterialExpressionMultiply::StaticClass(), -65, 1510));
		auto* Opacity = Cast<UMaterialExpressionOneMinus>(Node(UMaterialExpressionOneMinus::StaticClass(), -65, 1270));
		if ((!Mask && bIce) || !Weight || !Tint || !Color || !Opacity) return nullptr;
		Weight->Description = TEXT("Shaderixel | Ice transmission");
		Weight->OutputType = CMOT_Float1;
		Weight->Inputs.Reset();
		auto Add = [&](const TCHAR* Name, UMaterialExpression* Expression, int32 Index) {
			FCustomInput Input;
			Input.InputName = FName(Name);
			Input.Input.Connect(Index, Expression);
			Weight->Inputs.Add(Input);
		};
		if (bIce) Add(TEXT("ThicknessAlpha"), Mask, 4);
		auto Scalar = [&](const TCHAR* Name, float Value, int32 Y) {
			auto* S = Cast<UMaterialExpressionScalarParameter>(Node(UMaterialExpressionScalarParameter::StaticClass(), -740, Y));
			if (!S) return false;
			S->ParameterName = FName(Name);
			S->DefaultValue = Value;
			S->Group = TEXT("Shaderixel Ice");
			Add(Name, S, 0);
			return true;
		};
		if (!Scalar(TEXT("ScatterStrength"),.65f,1240) || !Scalar(TEXT("DepthCm"),40.f,1420)) return nullptr;
		if (bIce)
		{
			if (!Scalar(TEXT("SpanCm"),100.f,1600) || !Scalar(TEXT("Scale"),1.f,1780)) return nullptr;
			Weight->Code = TEXT("return saturate(ScatterStrength) * exp(-ThicknessAlpha * ThicknessAlpha * max(SpanCm * Scale, 0.0) / max(DepthCm, 0.01));");
		}
		else
		{
			if (!Scalar(TEXT("ThicknessCm"),1.f,1600)) return nullptr;
			Weight->Code = TEXT("return saturate(ScatterStrength) * exp(-max(ThicknessCm,0.0) / max(DepthCm,0.001));");
		}
		Tint->ParameterName = TEXT("TransmissionTint");
		Tint->DefaultValue = FLinearColor(.28f,.72f,1.f);
		Tint->Group = TEXT("Shaderixel Ice");
		Color->A.Connect(0,Tint);
		Color->B.Connect(0,Weight);
		Opacity->Input.Connect(0,Weight);
		if (!UMaterialEditingLibrary::ConnectMaterialProperty(Color,TEXT(""),MP_SubsurfaceColor) ||
			!UMaterialEditingLibrary::ConnectMaterialProperty(Opacity,TEXT(""),MP_Opacity)) return nullptr;
	}
	if (auto* E = Param(TEXT("BaseColor"), -300, SAMPLERTYPE_Color, TEXT("/Engine/EngineResources/WhiteSquareTexture.WhiteSquareTexture")))
	{
		if (!bSurface) UMaterialEditingLibrary::ConnectMaterialProperty(E, TEXT("RGB"), MP_BaseColor);
		else
		{
			auto Node = [&](UClass* Class, int32 X, int32 Y) {
				return UMaterialEditingLibrary::CreateMaterialExpression(Master, Class, X, Y);
			};
			auto Scalar = [&](const TCHAR* Name, float Default, int32 Y) {
				auto* S = Cast<UMaterialExpressionScalarParameter>(Node(UMaterialExpressionScalarParameter::StaticClass(),-520,Y));
				if (S) { S->ParameterName=Name; S->DefaultValue=Default; S->Group=TEXT("Shaderixel Surface"); }
				return S;
			};
			if (!bIce && !bSubsurface)
			{
				Master->SetShadingModel(MSM_ClearCoat);
				if (!UMaterialEditingLibrary::ConnectMaterialProperty(Scalar(TEXT("Coat"),0,-980),TEXT(""),MP_CustomData0) ||
					!UMaterialEditingLibrary::ConnectMaterialProperty(Scalar(TEXT("CoatRoughness"),.14f,-1170),TEXT(""),MP_CustomData1)) return nullptr;
#if SX_UE_AT_LEAST(4, 25)
				if (!UMaterialEditingLibrary::ConnectMaterialProperty(Scalar(TEXT("Anisotropy"),0,-1360),TEXT(""),MP_Anisotropy)) return nullptr;
#endif
			}
			auto* Film=Cast<UMaterialExpressionCustom>(Node(UMaterialExpressionCustom::StaticClass(),-160,-570));
			if (!Film) return nullptr;
			Film->Description=TEXT("Shaderixel | Thin film approximation");
			Film->OutputType=CMOT_Float3;
			Film->Inputs.Reset();
			auto Input=[&](const TCHAR* Name,UMaterialExpression* Expr) {
				if (!Expr) return false;
				FCustomInput Pin;
				Pin.InputName=Name;
				Pin.Input.Connect(0,Expr);
				Film->Inputs.Add(Pin);
				return true;
			};
			if (!Input(TEXT("Albedo"),E) || !Input(TEXT("SurfaceN"),Node(UMaterialExpressionPixelNormalWS::StaticClass(),-780,-860)) ||
				!Input(TEXT("EyeWS"),Node(UMaterialExpressionCameraVectorWS::StaticClass(),-780,-690)) ||
				!Input(TEXT("FilmNm"),Scalar(TEXT("FilmNm"),420,-800)) || !Input(TEXT("Iridescence"),Scalar(TEXT("Iridescence"),0,-630)) ||
				!Input(TEXT("Frost"),Scalar(TEXT("Frost"),0,-470))) return nullptr;
			Film->Code=TEXT("float c=saturate(dot(SurfaceN,EyeWS)); float path=2*FilmNm*sqrt(1.46*1.46-1+c*c); ")
				TEXT("float3 film=0.5+0.5*cos(6.283185*path/float3(650,510,475)); ")
				TEXT("return lerp(lerp(Albedo.rgb,saturate(Albedo.rgb*(0.6+film)+0.16*film),saturate(Iridescence)),float3(.75,.85,.96),saturate(Frost));");
			if (!UMaterialEditingLibrary::ConnectMaterialProperty(Film,TEXT(""),MP_BaseColor)) return nullptr;
		}
	}
	// Keep the same POM coordinates for detail, paint and packed data. Version
	// two has a separate parent so previous projects stay byte-for-byte intact.
	UMaterialExpression* DetailUV = Pom.Coordinates;
	if (bDetail && !DetailUV)
		DetailUV = UMaterialEditingLibrary::CreateMaterialExpression(Master, UMaterialExpressionTextureCoordinate::StaticClass(), -1400, 100);
	auto Detail = [&](UMaterialExpression* Texture, bool bNormal) -> bool
	{
		auto* Custom = Cast<UMaterialExpressionCustom>(UMaterialEditingLibrary::CreateMaterialExpression(Master,
			UMaterialExpressionCustom::StaticClass(), -220, bNormal ? 50 : 490));
		if (!Custom || !DetailUV) return false;
		Custom->Description = bNormal ? TEXT("Shaderixel microrelief") : TEXT("Shaderixel placement roughness");
		Custom->OutputType = bNormal ? CMOT_Float3 : CMOT_Float1;
		Custom->Inputs.Reset();
		auto Input = [&](const TCHAR* Name, UMaterialExpression* Expression)
		{
			FCustomInput Pin;
			Pin.InputName=Name;
			Pin.Input.Connect(0,Expression);
			Custom->Inputs.Add(Pin);
		};
		Input(TEXT("SourceMap"),Texture);
		Input(TEXT("DetailUV"),DetailUV);
		auto Parameter = [&](const TCHAR* Name, float Value, int32 Y)
		{
			auto* S = Cast<UMaterialExpressionScalarParameter>(UMaterialEditingLibrary::CreateMaterialExpression(Master,
				UMaterialExpressionScalarParameter::StaticClass(), -1100, Y));
			if (!S) return false;
			S->ParameterName=Name;
			S->DefaultValue=Value;
			S->Group=TEXT("Shaderixel Detail");
			Input(Name,S);
			return true;
		};
		if (bNormal)
		{
			if (!Parameter(TEXT("MicroRelief"),0,80) || !Parameter(TEXT("DetailScale"),192,230)) return false;
			Custom->Code=TEXT("float2 p=DetailUV*max(DetailScale,1.0); float2 fw=fwidth(p); ")
				TEXT("float a=exp2(-3.0*max(fw.x,fw.y)); float2 g=sin(6.283185*p+sin(12.56637*p.yx)); ")
				TEXT("return normalize(SourceMap.xyz+float3(g*0.25*a*saturate(MicroRelief),0));");
		}
		else
		{
			if (!Parameter(TEXT("Variation"),0,400) || !Parameter(TEXT("VariationSeed"),0,560)) return false;
			Custom->Code=TEXT("float2 phase=frac(VariationSeed*float2(.618034,.414214)); float2 p=6.283185*(DetailUV+phase); ")
				TEXT("float v=.5*sin(p.x*3+sin(p.y*2))+.5*cos(p.y*5+sin(p.x*2)); ")
				TEXT("return saturate(SourceMap.g+.23*saturate(Variation)*v);");
		}
		return UMaterialEditingLibrary::ConnectMaterialProperty(Custom, TEXT(""), bNormal ? MP_Normal : MP_Roughness);
	};
	if (auto* E = Param(TEXT("Normal"), 0, SAMPLERTYPE_Normal, TEXT("/Engine/EngineMaterials/FlatNormal.FlatNormal")))
	{
		if (bDetail) { if (!Detail(E,true)) return nullptr; }
		else UMaterialEditingLibrary::ConnectMaterialProperty(E, TEXT("RGB"), MP_Normal);
	}
	if (auto* E = Param(TEXT("ORM"), 300, SAMPLERTYPE_Masks, nullptr))
	{
		if (Pom.Visibility)
		{
			auto* AO=Cast<UMaterialExpressionMultiply>(UMaterialEditingLibrary::CreateMaterialExpression(Master,UMaterialExpressionMultiply::StaticClass(),-220,320));
			if (!AO) return nullptr;
			AO->A.Connect(1,E);
			AO->B.Connect(0,Pom.Visibility);
			if (!UMaterialEditingLibrary::ConnectMaterialProperty(AO,TEXT(""),MP_AmbientOcclusion)) return nullptr;
		}
		else UMaterialEditingLibrary::ConnectMaterialProperty(E, TEXT("R"), MP_AmbientOcclusion);
		if (bDetail) { if (!Detail(E,false)) return nullptr; }
		else UMaterialEditingLibrary::ConnectMaterialProperty(E, TEXT("G"), MP_Roughness);
		UMaterialEditingLibrary::ConnectMaterialProperty(E, TEXT("B"), MP_Metallic);
	}
	if (auto* E = Param(TEXT("Emissive"), 600, SAMPLERTYPE_Color, TEXT("/Engine/EngineResources/Black.Black")))
	{
		auto* Strength = Cast<UMaterialExpressionScalarParameter>(
			UMaterialEditingLibrary::CreateMaterialExpression(Master, UMaterialExpressionScalarParameter::StaticClass(), -520, 900));
		auto* Mul = Cast<UMaterialExpressionMultiply>(UMaterialEditingLibrary::CreateMaterialExpression(Master, UMaterialExpressionMultiply::StaticClass(), -200, 650));
		if (Strength && Mul)
		{
			Strength->ParameterName = TEXT("EmissiveStrength");
			Strength->DefaultValue = 1.0f;
			UMaterialEditingLibrary::ConnectMaterialExpressions(E, TEXT("RGB"), Mul, TEXT("A"));
			UMaterialEditingLibrary::ConnectMaterialExpressions(Strength, TEXT(""), Mul, TEXT("B"));
			UMaterialEditingLibrary::ConnectMaterialProperty(Mul, TEXT(""), MP_EmissiveColor);
		}
	}
	UMaterialEditingLibrary::RecompileMaterial(Master);
	Master->MarkPackageDirty();
	return Master;
}

UMaterialInterface* FShaderixelLink::EnsureMaterialInstance(const FString& PackagePath, const FString& Name, const TMap<FString, UTexture*>& Textures,
	const FShaderixelMaterialSettings* Settings)
{
	IAssetTools& Tools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	UMaterialInterface* Parent = nullptr;
	if (Settings && !Settings->Parent.IsEmpty())
	{
		FString ParentPath = Settings->Parent;
		if (!ParentPath.Contains(TEXT(".")))
			ParentPath += TEXT(".") + FPackageName::GetShortName(ParentPath);
		Parent = LoadObject<UMaterialInterface>(nullptr, *ParentPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (!Parent)
			Notify(TEXT("Matériau parent introuvable : ") + Settings->Parent + TEXT(" (celui du plugin est utilisé)"), true);
	}
	if (!Parent)
		Parent = EnsureMasterMaterial(Textures, Settings && Settings->bTiledPom, Settings && Settings->bSurface, Settings && Settings->bSubsurface, Settings && Settings->bDetail);
	if (!Parent)
		return nullptr;
	const FString Path = PackagePath / Name + TEXT(".") + Name;
	UMaterialInstanceConstant* Instance = LoadObject<UMaterialInstanceConstant>(nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
	if (!Instance)
	{
		UMaterialInstanceConstantFactoryNew* Factory = NewObject<UMaterialInstanceConstantFactoryNew>();
		Factory->InitialParent = Parent;
		Instance = Cast<UMaterialInstanceConstant>(Tools.CreateAsset(Name, PackagePath, UMaterialInstanceConstant::StaticClass(), Factory));
		if (!Instance)
			return nullptr;
	}
	else if (Instance->Parent != Parent)
		Instance->SetParentEditorOnly(Parent);
	for (const auto& Pair : Textures)
		if (Pair.Value)
			UMaterialEditingLibrary::SetMaterialInstanceTextureParameterValue(Instance, FName(*Pair.Key), Pair.Value);
	if (Settings)
	{
		for (const auto& Pair : Settings->Scalars)
			UMaterialEditingLibrary::SetMaterialInstanceScalarParameterValue(Instance, FName(*Pair.Key), Pair.Value);
		for (const auto& Pair : Settings->Vectors)
			UMaterialEditingLibrary::SetMaterialInstanceVectorParameterValue(Instance, FName(*Pair.Key), Pair.Value);
		Instance->BasePropertyOverrides.bOverride_TwoSided = Settings->bTwoSided;
		Instance->BasePropertyOverrides.TwoSided = Settings->bTwoSided;
	}
	UMaterialEditingLibrary::UpdateMaterialInstance(Instance);
	Instance->PostEditChange();
	Instance->MarkPackageDirty();
	return Instance;
}

void FShaderixelLink::ApplyResult(FShaderixelSession& S)
{
	TSharedPtr<FJsonObject> R = LoadJson(FPaths::Combine(S.Dir, TEXT("result.json")));
	if (!R.IsValid() || R->GetStringField(TEXT("format")) != TEXT("shaderixel-link-result"))
		return;
	const int32 Revision = (int32)R->GetNumberField(TEXT("revision"));
	S.LastRevision = Revision;
	TMap<FString, UTexture*> ByRole;
	int32 Updated = 0, Created = 0, Failed = 0;
	const TArray<TSharedPtr<FJsonValue>>* Outs = nullptr;
	if (R->TryGetArrayField(TEXT("outputs"), Outs))
		for (const TSharedPtr<FJsonValue>& V : *Outs)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			if (!O.IsValid())
				continue;
			FShaderixelOutput Out{O->GetStringField(TEXT("role")), O->GetStringField(TEXT("file")), O->GetStringField(TEXT("asset"))};
			if (Out.AssetPath.IsEmpty() || !FPaths::FileExists(Out.File))
				continue;
			bool bCreated = false;
			if (UTexture* T = ImportOrReimport(Out, bCreated))
			{
				ByRole.Add(Out.Role, T);
				(bCreated ? Created : Updated)++;
			}
			else
				++Failed;
		}
	UStaticMesh* Mesh = S.Mesh.Get();
	if (S.Kind == TEXT("mesh") && S.bNewTextures && Mesh && GetDefault<UShaderixelLinkSettings>()->bAssignMaterial && ByRole.Num())
	{
		const FString Folder = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName()) / GetDefault<UShaderixelLinkSettings>()->NewAssetsFolder;
		if (UMaterialInterface* Instance = EnsureMaterialInstance(Folder, TEXT("MI_") + S.Name, ByRole))
			if (Mesh->GetMaterial(S.Slot) != Instance)
			{
				Mesh->Modify();
				Mesh->SetMaterial(S.Slot, Instance);
				Mesh->PostEditChange();
				Mesh->MarkPackageDirty();
			}
	}
	FString Msg = FString::Printf(TEXT("Shaderixel : %s, révision %d (%d mise%s à jour, %d créée%s)"), *S.Name, Revision, Updated, Updated > 1 ? TEXT("s") : TEXT(""),
								  Created, Created > 1 ? TEXT("s") : TEXT(""));
	if (Failed)
		Msg += FString::Printf(TEXT(", %d échec%s"), Failed, Failed > 1 ? TEXT("s") : TEXT(""));
	Notify(Msg, Failed > 0);
}

void FShaderixelLink::ImportShaderixelExport(const FString& Manifest, const FString& PackagePath)
{
	TSharedPtr<FJsonObject> M = LoadJson(Manifest);
	if (!M.IsValid() || M->GetStringField(TEXT("format")) != TEXT("shaderixel-textures"))
	{
		Notify(TEXT("Fichier d'export Shaderixel illisible : ") + Manifest, true);
		return;
	}
	const FString Name = Sanitize(M->GetStringField(TEXT("name")));
	const FString Dir = FPaths::GetPath(Manifest);
	TMap<FString, UTexture*> ByRole;
	const TArray<TSharedPtr<FJsonValue>>* Texs = nullptr;
	if (M->TryGetArrayField(TEXT("textures"), Texs))
		for (const TSharedPtr<FJsonValue>& V : *Texs)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			if (!O.IsValid())
				continue;
			FShaderixelOutput Out;
			Out.Role = O->GetStringField(TEXT("role"));
			Out.File = FPaths::Combine(Dir, O->GetStringField(TEXT("file")));
			const FString AssetName = TEXT("T_") + Name + TEXT("_") + Out.Role;
			Out.AssetPath = PackagePath / AssetName + TEXT(".") + AssetName;
			bool bCreated = false;
			if (UTexture* T = ImportOrReimport(Out, bCreated))
				ByRole.Add(Out.Role, T);
		}
	if (ByRole.Num() && EnsureMaterialInstance(PackagePath, TEXT("MI_") + Name, ByRole))
		Notify(FString::Printf(TEXT("Shaderixel : %d textures et MI_%s importés dans %s"), ByRole.Num(), *Name, *PackagePath));
	else
		Notify(TEXT("Aucune texture importée depuis ") + Manifest, true);
}

void FShaderixelLink::OpenSessionsFolder()
{
	const FString Dir = FPaths::Combine(LinkDir(), TEXT("sessions"));
	IFileManager::Get().MakeDirectory(*Dir, true);
	FPlatformProcess::ExploreFolder(*Dir);
}


// ------------------------------------------------------------------ models exported by Shaderixel

FString FShaderixelLink::FindExecutable() const
{
	FString Exe = FPlatformMisc::GetEnvironmentVariable(TEXT("SHADERIXEL_LINK_EXE"));
	if (Exe.IsEmpty())
		Exe = GetDefault<UShaderixelLinkSettings>()->ExecutablePath.FilePath;
#if PLATFORM_WINDOWS
	// Prefer a verified installation over a path left by an older development build.
	if (Exe.IsEmpty())
	{
		const FString Local = FPlatformMisc::GetEnvironmentVariable(TEXT("LOCALAPPDATA"));
		const FString Id = TEXT("mrmybal.shaderixel");
		auto ReadRoot = [&Id](const FString& File, FString& Root)
		{
			TSharedPtr<FJsonObject> Receipt = LoadJson(File);
			FString AppId;
			return Receipt.IsValid() && Receipt->TryGetStringField(TEXT("app_id"), AppId) && AppId == Id
				&& Receipt->TryGetStringField(TEXT("install_dir"), Root) && !Root.IsEmpty() && !FPaths::IsRelative(Root);
		};
		FString Root, Confirmed;
		if (!Local.IsEmpty() && ReadRoot(Local / TEXT("CyInstaller/apps") / Id / TEXT("receipt.json"), Root)
			&& ReadRoot(Root / TEXT("_cyinstall/app-install.json"), Confirmed) && FPaths::IsSamePath(Root, Confirmed)
			&& FPaths::FileExists(Root / TEXT("Shaderixel.exe")))
			Exe = Root / TEXT("Shaderixel.exe");
	}
#endif
	if (Exe.IsEmpty())
	{
		FFileHelper::LoadFileToString(Exe, *FPaths::Combine(LinkDir(), TEXT("last_exe.txt")));
		Exe.TrimStartAndEndInline();
	}
	return !Exe.IsEmpty() && FPaths::FileExists(Exe) ? Exe : FString();
}

UMaterialInterface* FShaderixelLink::ImportMaterialDescription(const TSharedPtr<FJsonObject>& Desc, const FString& Dir, const FString& PackagePath,
	int32& NumTextures)
{
	NumTextures = 0;
	const FString Name = Sanitize(Desc->GetStringField(TEXT("name")));
	TMap<FString, UTexture*> ByParam;
	const TArray<TSharedPtr<FJsonValue>>* Texs = nullptr;
	if (Desc->TryGetArrayField(TEXT("textures"), Texs))
		for (const TSharedPtr<FJsonValue>& V : *Texs)
		{
			const TSharedPtr<FJsonObject> O = V->AsObject();
			if (!O.IsValid())
				continue;
			FShaderixelOutput Out;
			Out.Role = O->GetStringField(TEXT("role"));
			Out.File = FPaths::Combine(Dir, O->GetStringField(TEXT("file")));
			FString Asset = Sanitize(O->GetStringField(TEXT("asset")));
			if (Asset.IsEmpty())
				Asset = TEXT("T_") + Name + TEXT("_") + Out.Role;
			Out.AssetPath = PackagePath / Asset + TEXT(".") + Asset;
			Out.Compression = O->GetStringField(TEXT("compression"));
			bool bSrgb = false;
			if (O->TryGetBoolField(TEXT("srgb"), bSrgb))
				Out.SRGB = bSrgb ? 1 : 0;
			if (!FPaths::FileExists(Out.File)) return nullptr;
			double Bias=0, MaxSize=0;
			const bool bBias=O->TryGetNumberField(TEXT("mipBias"),Bias);
			const bool bSize=O->TryGetNumberField(TEXT("maxSize"),MaxSize);
			if (Bias<0 || Bias>6 || Bias!=static_cast<int32>(Bias) ||
				(bSize && (MaxSize<64 || MaxSize>8192 || MaxSize!=static_cast<int32>(MaxSize) || !FMath::IsPowerOfTwo(static_cast<int32>(MaxSize))))) return nullptr;
			bool bShared=false;
			O->TryGetBoolField(TEXT("shared"),bShared);
			UTexture* Cached=nullptr;
			if (bShared)
			{
				// Bytes plus interpretation. Profiles with different sampling or streaming
				// settings must never rewrite an asset already used by another instance.
				TArray<uint8> Bytes;
				if (!FFileHelper::LoadFileToArray(Bytes,*Out.File) || !Bytes.Num()) return nullptr;
				const FString Key=FString::Printf(TEXT("sx1|%s|%s|%d|%d|%d"),*Out.Role,*Out.Compression,Out.SRGB,static_cast<int32>(Bias),static_cast<int32>(MaxSize));
				FTCHARToUTF8 Metadata(*Key);
				FSHA1 Hash;
				Hash.Update(reinterpret_cast<const uint8*>(Metadata.Get()),Metadata.Length());
				Hash.Update(Bytes.GetData(),Bytes.Num());
				Hash.Final();
				uint8 Digest[20];
				Hash.GetHash(Digest);
				Asset=TEXT("T_SX_")+BytesToHex(Digest,20);
				Out.AssetPath=TEXT("/Game/Shaderixel/Shared/")+Asset+TEXT(".")+Asset;
				Cached=LoadObject<UTexture>(nullptr,*Out.AssetPath,nullptr,LOAD_NoWarn|LOAD_Quiet);
				if (Cached && (Cached->LODBias!=static_cast<int32>(Bias) || Cached->MaxTextureSize!=static_cast<int32>(MaxSize) ||
					Cached->CompressionSettings!=CompressionFromName(Out.Compression,Cached->CompressionSettings) ||
					(Out.SRGB>=0 && Cached->SRGB!=(Out.SRGB!=0)))) return nullptr;
			}
			bool bCreated=false;
			if (UTexture* T=Cached ? Cached : ImportOrReimport(Out,bCreated))
			{
				if (!Cached && (bBias || bSize || bShared))
				{
					T->Modify();
					T->LODBias=static_cast<int32>(Bias);
					T->MaxTextureSize=static_cast<int32>(MaxSize);
					T->CompressionSettings = CompressionFromName(Out.Compression,T->CompressionSettings);
					if (Out.SRGB >= 0) T->SRGB = Out.SRGB != 0;
					T->PostEditChange();
					T->MarkPackageDirty();
				}
				FString Param = O->GetStringField(TEXT("parameter"));
				ByParam.Add(Param.IsEmpty() ? Out.Role : Param, T);
				++NumTextures;
			}
			else return nullptr;
		}
	if (ByParam.Num() == 0)
		return nullptr;
	FShaderixelMaterialSettings Settings;
	FString MaterialAsset = TEXT("MI_") + Name;
	const TSharedPtr<FJsonObject>* UvInfo = nullptr;
	FString Addressing;
	if (Desc->TryGetObjectField(TEXT("uv"), UvInfo) && UvInfo && UvInfo->IsValid() &&
		(*UvInfo)->TryGetStringField(TEXT("addressing"), Addressing))
		Settings.bTiledPom = Addressing == TEXT("repeat");
	const TSharedPtr<FJsonObject>* Mat = nullptr;
	if (Desc->TryGetObjectField(TEXT("material"), Mat) && Mat && (*Mat).IsValid())
	{
		const FString A = Sanitize((*Mat)->GetStringField(TEXT("asset")));
		if (!A.IsEmpty())
			MaterialAsset = A;
		Settings.Parent = (*Mat)->GetStringField(TEXT("parent"));
		FString Shading;
		double SurfaceVersion=0;
		Settings.bSurface=(*Mat)->TryGetNumberField(TEXT("surfaceVersion"),SurfaceVersion) && (SurfaceVersion==1 || SurfaceVersion==2);
		Settings.bDetail=SurfaceVersion==2;
		Settings.bSubsurface=(*Mat)->TryGetStringField(TEXT("shadingModel"), Shading) && Shading==TEXT("Subsurface");
		if (Settings.bSubsurface && !ByParam.Contains(TEXT("IceMask")) && !Settings.bSurface) return nullptr;
		const TSharedPtr<FJsonObject>* Vectors = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Tint = nullptr;
		if ((*Mat)->TryGetObjectField(TEXT("vectors"), Vectors) && Vectors && (*Vectors).IsValid() &&
			(*Vectors)->TryGetArrayField(TEXT("TransmissionTint"), Tint) && Tint && Tint->Num() == 3)
			Settings.Vectors.Add(TEXT("TransmissionTint"), FLinearColor((float)(*Tint)[0]->AsNumber(),
				(float)(*Tint)[1]->AsNumber(),(float)(*Tint)[2]->AsNumber()));
		(*Mat)->TryGetBoolField(TEXT("twoSided"), Settings.bTwoSided);
		const TSharedPtr<FJsonObject>* Sc = nullptr;
		if ((*Mat)->TryGetObjectField(TEXT("scalars"), Sc) && Sc && (*Sc).IsValid())
			for (const auto& Pair : (*Sc)->Values)
				Settings.Scalars.Add(FString(Pair.Key), (float)Pair.Value->AsNumber());  // 5.8: the key is not an FString
	}
	return EnsureMaterialInstance(PackagePath, MaterialAsset, ByParam, &Settings);
}

UStaticMesh* FShaderixelLink::ImportShaderixelModel(const FString& File, const FString& PackagePathIn)
{
	FString Desc = File;
	if (FPaths::GetExtension(File).Equals(TEXT("sx3d"), ESearchCase::IgnoreCase))
	{
		// A Paint 3D project: Shaderixel writes the model, its textures and the description, then quits.
		const FString Exe = FindExecutable();
		if (Exe.IsEmpty())
		{
			Notify(TEXT("Shaderixel introuvable : lancez Shaderixel une fois, ou réglez son chemin dans Project Settings > Plugins > Shaderixel Link."), true);
			return nullptr;
		}
		const FString Out = FPaths::Combine(LinkDir(), TEXT("exports"), FString::Printf(TEXT("%s_%lld"), *Sanitize(FPaths::GetBaseFilename(File)),
			FDateTime::UtcNow().GetTicks()));
		IFileManager::Get().MakeDirectory(*Out, true);
		const FString Args = FString::Printf(TEXT("--export-unreal \"%s\" \"%s\""), *Out, *FPaths::ConvertRelativePathToFull(File));
		FProcHandle Proc = FPlatformProcess::CreateProc(*Exe, *Args, false, true, false, nullptr, 0, *FPaths::GetPath(Exe), nullptr);
		if (!Proc.IsValid())
		{
			Notify(TEXT("Impossible de lancer Shaderixel : ") + Exe, true);
			return nullptr;
		}
		const double End = FPlatformTime::Seconds() + 300.0;
		while (FPlatformProcess::IsProcRunning(Proc) && FPlatformTime::Seconds() < End)
			FPlatformProcess::Sleep(0.1f);
		FPlatformProcess::CloseProc(Proc);
		TArray<FString> Found;
		IFileManager::Get().FindFiles(Found, *FPaths::Combine(Out, TEXT("*.sxmat.json")), true, false);
		if (Found.Num() == 0)
		{
			Notify(TEXT("Shaderixel n'a pas exporté le projet : ") + File, true);
			return nullptr;
		}
		Desc = FPaths::Combine(Out, Found[0]);
	}
	TSharedPtr<FJsonObject> D = LoadJson(Desc);
	if (!D.IsValid() || D->GetStringField(TEXT("format")) != TEXT("shaderixel-material"))
	{
		Notify(TEXT("Description de matériau Shaderixel illisible : ") + Desc, true);
		return nullptr;
	}
	const FString Dir = FPaths::GetPath(Desc);
	const FString Name = Sanitize(D->GetStringField(TEXT("name")));
	FString PackagePath = PackagePathIn;
	if (PackagePath.IsEmpty())
		PackagePath = D->GetStringField(TEXT("contentFolder"));
	if (PackagePath.IsEmpty() || !PackagePath.StartsWith(TEXT("/")))
		PackagePath = TEXT("/Game/Shaderixel/") + Name;
	int32 NumTextures = 0;
	UMaterialInterface* Material = ImportMaterialDescription(D, Dir, PackagePath, NumTextures);
	if (const auto* MI = Cast<UMaterialInstanceConstant>(Material))
	{
		UE_LOG(LogTemp, Display, TEXT("Shaderixel import %s | parent=%s | textures=%d"),
			*MI->GetPathName(), *GetPathNameSafe(MI->Parent.Get()), NumTextures);
	}
	bool bMaterialOnly = false;
	if (D->TryGetBoolField(TEXT("materialOnly"), bMaterialOnly) && bMaterialOnly)
	{
		Notify(Material ? FString::Printf(TEXT("Shaderixel : %s (%d textures, sans maillage)"), *Material->GetPathName(), NumTextures)
		                : FString(TEXT("Shaderixel : échec de l'import du matériau")), !Material);
		return nullptr;
	}
	UStaticMesh* Mesh = nullptr;
	const TSharedPtr<FJsonObject>* MeshObj = nullptr;
	if (D->TryGetObjectField(TEXT("mesh"), MeshObj) && MeshObj && (*MeshObj).IsValid())
	{
		FString Asset = Sanitize((*MeshObj)->GetStringField(TEXT("asset")));
		if (Asset.IsEmpty())
			Asset = TEXT("SM_") + Name;
		double Scale = 100.0;
		(*MeshObj)->TryGetNumberField(TEXT("importScale"), Scale);
		FString Error;
		Mesh = BuildStaticMeshFromObj(FPaths::Combine(Dir, (*MeshObj)->GetStringField(TEXT("file"))), PackagePath, Asset, (float)Scale, Material, Error,
			D->HasTypedField<EJson::Object>(TEXT("pom")));
		if (!Mesh)
			Notify(TEXT("Maillage non importé : ") + Error, true);
	}
	FString DecalManifest;
	if (Mesh && D->TryGetStringField(TEXT("decalManifest"), DecalManifest) && !DecalManifest.IsEmpty())
	{
		if (!FPaths::IsRelative(DecalManifest) || DecalManifest.Contains(TEXT("..")) ||
			!ImportDecals(FPaths::Combine(Dir, DecalManifest), PackagePath, Mesh))
			Notify(TEXT("Le modèle est importé, mais les décalques n’ont pas pu être assemblés."), true);
	}
	Notify(FString::Printf(TEXT("Shaderixel : %s importé dans %s (%s%d textures, %s)"), *Name, *PackagePath, Mesh ? TEXT("maillage, ") : TEXT(""), NumTextures,
		Material ? *Material->GetName() : TEXT("pas de matériau")), !Material || !Mesh);
	return Mesh;
}

// One material domain works for both UDecalComponent and mesh decals.
static UMaterial* MakeDecalParent(const FString& Folder, const FString& Suffix, const TMap<FString, UTexture*>& Inputs)
{
	IAssetTools& Tools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	UMaterial* M = Cast<UMaterial>(Tools.CreateAsset(FString(TEXT("M_SX_Decal")) + Suffix, Folder, UMaterial::StaticClass(), NewObject<UMaterialFactoryNew>()));
	if (!M) return nullptr;
	M->MaterialDomain = MD_DeferredDecal;
	M->BlendMode = BLEND_Translucent;
	auto Scalar = [M](const TCHAR* Name, float Value, int32 Y) {
		auto* E = Cast<UMaterialExpressionScalarParameter>(UMaterialEditingLibrary::CreateMaterialExpression(
			M, UMaterialExpressionScalarParameter::StaticClass(), -540, Y));
		if (E) { E->ParameterName = FName(Name); E->DefaultValue = Value; }
		return E;
	};
	FShaderixelPom Pom;
	if (!Pom.Build(M, Inputs.FindRef(TEXT("Height")))) return nullptr;
	auto ConnectMap = [M, &Inputs, &Pom](const TCHAR* Key, EMaterialSamplerType Type, int32 Y) {
		auto* E = Cast<UMaterialExpressionTextureSampleParameter2D>(UMaterialEditingLibrary::CreateMaterialExpression(
			M, UMaterialExpressionTextureSampleParameter2D::StaticClass(), -540, Y));
		if (E) {
			E->ParameterName = FName(Key);
			E->Texture = Inputs.FindRef(Key);
			E->SamplerType = Type;
			Pom.Connect(E);
		}
		return E;
	};
	auto* Image = ConnectMap(TEXT("ColorOpacity"), SAMPLERTYPE_Color, -280);
	auto* Alpha = Cast<UMaterialExpressionMultiply>(UMaterialEditingLibrary::CreateMaterialExpression(
		M, UMaterialExpressionMultiply::StaticClass(), -240, 40));
	auto* Opacity = Scalar(TEXT("Opacity"), 1, 60);
	if (!Image || !Alpha || !Opacity ||
		!UMaterialEditingLibrary::ConnectMaterialExpressions(Image, TEXT("A"), Alpha, TEXT("A")) ||
		!UMaterialEditingLibrary::ConnectMaterialExpressions(Opacity, TEXT(""), Alpha, TEXT("B")) ||
		!UMaterialEditingLibrary::ConnectMaterialProperty(Image, TEXT("RGB"), MP_BaseColor) ||
		!UMaterialEditingLibrary::ConnectMaterialProperty(Alpha, TEXT(""), MP_Opacity)) return nullptr;
	if (Inputs.Contains(TEXT("ORM"))) {
		auto* ORM = ConnectMap(TEXT("ORM"), SAMPLERTYPE_Masks, 220);
		if (!ORM || !UMaterialEditingLibrary::ConnectMaterialProperty(ORM, TEXT("G"), MP_Roughness) ||
			!UMaterialEditingLibrary::ConnectMaterialProperty(ORM, TEXT("B"), MP_Metallic)) return nullptr;
	} else {
		auto* Rough = Scalar(TEXT("Roughness"), .5f, 230);
		auto* Metal = Scalar(TEXT("Metallic"), 0, 400);
		if (!Rough || !Metal || !UMaterialEditingLibrary::ConnectMaterialProperty(Rough, TEXT(""), MP_Roughness) ||
			!UMaterialEditingLibrary::ConnectMaterialProperty(Metal, TEXT(""), MP_Metallic)) return nullptr;
	}
	if (Inputs.Contains(TEXT("Normal"))) {
		auto* Normal = ConnectMap(TEXT("Normal"), SAMPLERTYPE_Normal, 570);
		if (!Normal || !UMaterialEditingLibrary::ConnectMaterialProperty(Normal, TEXT("RGB"), MP_Normal)) return nullptr;
	}
	if (Inputs.Contains(TEXT("Emissive"))) {
		auto* Emissive = ConnectMap(TEXT("Emissive"), SAMPLERTYPE_Color, 910);
		if (!Emissive || !UMaterialEditingLibrary::ConnectMaterialProperty(Emissive, TEXT("RGB"), MP_EmissiveColor)) return nullptr;
	}
	UMaterialEditingLibrary::RecompileMaterial(M);
	M->MarkPackageDirty();
	return M;
}

bool FShaderixelLink::ImportDecals(const FString& File, const FString& PackagePath, UStaticMesh* Receiver)
{
	const auto Pack = LoadJson(File);
	const TArray<TSharedPtr<FJsonValue>>* Items = nullptr;
	FString Format, Model;
	double Scale = 100, Version = 0;
	if (!Pack || !Pack->TryGetStringField(TEXT("format"), Format) || Format != TEXT("shaderixel-decals") ||
		!Pack->TryGetNumberField(TEXT("version"), Version) || Version != 1 ||
		!Pack->TryGetArrayField(TEXT("decals"), Items) || !Items->Num() || Items->Num() > 32 ||
		!Pack->TryGetNumberField(TEXT("importScale"), Scale) || Scale <= 0 || Scale > 10000) return false;
	Pack->TryGetStringField(TEXT("name"), Model);
	const FString Dir = FPaths::GetPath(File);
	FString Base = PackagePath;
	if (Base.IsEmpty()) Pack->TryGetStringField(TEXT("contentFolder"), Base);
	if (Base.IsEmpty()) Base = TEXT("/Game/Shaderixel");
	const FString Stem = TEXT("Decals_") + Sanitize(Model);
	if (!FPackageName::IsValidLongPackageName(Base / Stem)) return false;
	// Each assembly owns its assets. Reimporting never replaces a hand-edited Blueprint.
	FString Folder = Base / Stem;
	for (int32 N = 2; FPaths::DirectoryExists(FPackageName::LongPackageNameToFilename(Folder)) ||
		FindPackage(nullptr, *(Folder / TEXT("BP_SX_Decals"))); ++N)
		Folder = Base / (Stem + FString::Printf(TEXT("_%d"), N));
	struct FPlacement {
		bool bMesh = false;
		FString Image, Obj, Normal, ORM, Emissive, Height;
		float ScaleUV = .025f, MinSteps = 8, MaxSteps = 48;
		FVector Center, Right, Up, Size;
		float Opacity = 1, Roughness = .5f, Metallic = 0;
		UStaticMesh* Mesh = nullptr;
		UMaterialInterface* Material = nullptr;
	};
	TArray<FPlacement> Placements;
	for (const auto& Item : *Items)
	{
		const auto D = Item->AsObject();
		FString Mode;
		if (!D || !D->TryGetStringField(TEXT("mode"), Mode) || (Mode != TEXT("mesh") && Mode != TEXT("projected"))) return false;
		FPlacement P;
		P.bMesh = Mode == TEXT("mesh");
		const FJsonObject* Source = D.Get();
		auto LocalFile = [&](const TCHAR* Key, const TCHAR* Suffix, FString& Out) {
			return Source->TryGetStringField(Key, Out) && Out.EndsWith(Suffix) && FPaths::GetCleanFilename(Out) == Out &&
				!Out.Contains(TEXT(":")) && !Out.Contains(TEXT("..")) && FPaths::FileExists(Dir / Out);
		};
		if (!LocalFile(TEXT("image"), TEXT(".png"), P.Image) || (P.bMesh && !LocalFile(TEXT("obj"), TEXT(".obj"), P.Obj))) return false;
		if (D->HasField(TEXT("maps"))) {
			const TSharedPtr<FJsonObject>* Maps = nullptr;
			if (!D->TryGetObjectField(TEXT("maps"), Maps) || !Maps->IsValid()) return false;
			Source = Maps->Get();
			if ((Source->HasField(TEXT("normal")) && !LocalFile(TEXT("normal"), TEXT(".png"), P.Normal)) ||
				(Source->HasField(TEXT("orm")) && !LocalFile(TEXT("orm"), TEXT(".png"), P.ORM)) ||
				(Source->HasField(TEXT("emissive")) && !LocalFile(TEXT("emissive"), TEXT(".png"), P.Emissive))) return false;
		}
		const TSharedPtr<FJsonObject>* Pom = nullptr;
		bool bPom = false;
		if (D->TryGetObjectField(TEXT("pom"), Pom) && Pom->IsValid() && (*Pom)->TryGetBoolField(TEXT("enabled"), bPom) && bPom) {
			double DepthUV, Lo, Hi;
			if (!LocalFile(TEXT("height"), TEXT(".png"), P.Height) ||
				!(*Pom)->TryGetNumberField(TEXT("scale"), DepthUV) || DepthUV < 0 || DepthUV > .25 ||
				!(*Pom)->TryGetNumberField(TEXT("minSteps"), Lo) || !(*Pom)->TryGetNumberField(TEXT("maxSteps"), Hi) ||
				Lo < 2 || Hi > 64 || Lo > Hi) return false;
			P.ScaleUV = float(DepthUV);
			P.MinSteps = float(Lo);
			P.MaxSteps = float(Hi);
		}
		auto ReadAxis = [&](const TCHAR* Key, FVector& Out) {
			const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
			double X, Y, Z;
			if (!D->TryGetArrayField(Key, Array) || Array->Num() != 3 || !(*Array)[0]->TryGetNumber(X) ||
				!(*Array)[1]->TryGetNumber(Y) || !(*Array)[2]->TryGetNumber(Z)) return false;
			Out = FVector(-Z, X, Y);
			return !Out.ContainsNaN();
		};
		double W, H, Depth, Opacity, Roughness, Metallic;
		if (!ReadAxis(TEXT("center"), P.Center) || !ReadAxis(TEXT("right"), P.Right) || !ReadAxis(TEXT("up"), P.Up) ||
			FVector::CrossProduct(P.Up, P.Right).IsNearlyZero() ||
			!D->TryGetNumberField(TEXT("width"), W) || !D->TryGetNumberField(TEXT("height"), H) ||
			!D->TryGetNumberField(TEXT("depth"), Depth) || W <= 0 || H <= 0 || Depth <= 0 ||
			!D->TryGetNumberField(TEXT("opacity"), Opacity) || !D->TryGetNumberField(TEXT("roughness"), Roughness) ||
			!D->TryGetNumberField(TEXT("metallic"), Metallic)) return false;
		P.Center *= Scale;
		// DeferredDecal.usf maps local Z to U and local Y to V.
		P.Size = FVector(Depth, H, W) * (.5 * Scale);
		P.Opacity = FMath::Clamp(float(Opacity), 0.f, 1.f);
		P.Roughness = FMath::Clamp(float(Roughness), 0.f, 1.f);
		P.Metallic = FMath::Clamp(float(Metallic), 0.f, 1.f);
		Placements.Add(P);
	}
	TMap<FString, UTexture*> Images;
	TMap<FString, UMaterial*> Parents;
	int32 Index = 0;
	for (auto& P : Placements)
	{
		TMap<FString, UTexture*> Inputs;
		auto LoadMap = [&](const FString& Path, const FString& Role) {
			if (Path.IsEmpty()) return true;
			// A shared PNG can be used with different sampling/compression settings.
			UTexture*& Tex = Images.FindOrAdd(Role + TEXT("/") + Path);
			if (!Tex) {
				FShaderixelOutput Image;
				Image.File = Dir / Path;
				Image.Role = Role;
				const bool bNormal = Role == TEXT("Normal"), bMasks = Role == TEXT("ORM") || Role == TEXT("Height");
				Image.SRGB = (bNormal || bMasks) ? 0 : 1;
				Image.Compression = bNormal ? TEXT("Normalmap") : bMasks ? TEXT("Masks") : TEXT("Default");
				const FString Id = FString::Printf(TEXT("T_SX_Decal_%02d"), Images.Num());
				Image.AssetPath = Folder / Id + TEXT(".") + Id;
				bool bNew = false;
				Tex = ImportOrReimport(Image, bNew);
				if (!Tex) return false;
				if (auto* Color = Cast<UTexture2D>(Tex)) {
					Color->AddressX = TA_Clamp;
					Color->AddressY = TA_Clamp;
					Color->bFlipGreenChannel = bNormal; // packaged tangent normals use +Y
					Color->PostEditChange();
				}
			}
			Inputs.Add(Role, Tex);
			return true;
		};
		if (!LoadMap(P.Image, TEXT("ColorOpacity")) || !LoadMap(P.Normal, TEXT("Normal")) ||
			!LoadMap(P.ORM, TEXT("ORM")) || !LoadMap(P.Emissive, TEXT("Emissive")) ||
			!LoadMap(P.Height, TEXT("Height"))) return false;
		FString Variant;
		if (!P.Normal.IsEmpty()) Variant += TEXT("_N");
		if (!P.ORM.IsEmpty()) Variant += TEXT("_ORM");
		if (!P.Emissive.IsEmpty()) Variant += TEXT("_E");
		if (!P.Height.IsEmpty()) Variant += TEXT("_POM");
		UMaterial*& Master = Parents.FindOrAdd(Variant);
		if (!Master) Master = MakeDecalParent(Folder, Variant, Inputs);
		if (!Master) return false;
		FShaderixelMaterialSettings Settings;
		Settings.Parent = Master->GetPathName();
		Settings.Scalars.Add(TEXT("Opacity"), P.Opacity);
		if (!P.Height.IsEmpty()) {
			Settings.Scalars.Add(TEXT("POMScale"), P.ScaleUV);
			Settings.Scalars.Add(TEXT("POMMinSteps"), P.MinSteps);
			Settings.Scalars.Add(TEXT("POMMaxSteps"), P.MaxSteps);
		}
		if (P.ORM.IsEmpty()) {
			Settings.Scalars.Add(TEXT("Roughness"), P.Roughness);
			Settings.Scalars.Add(TEXT("Metallic"), P.Metallic);
		}
		const FString Name = FString::Printf(TEXT("SX_Decal_%02d"), ++Index);
		P.Material = EnsureMaterialInstance(Folder, TEXT("MI_") + Name, Inputs, &Settings);
		if (!P.Material) return false;
		if (P.bMesh)
		{
			FString Error;
			P.Mesh = BuildStaticMeshFromObj(Dir / P.Obj, Folder, TEXT("SM_") + Name, float(Scale), P.Material, Error);
			if (!P.Mesh) { Notify(Error, true); return false; }
		}
	}
	const FString Asset = TEXT("BP_SX_Decals");
	UPackage* Package = SX_CREATE_PACKAGE(*(Folder / Asset));
	if (!Package) return false;
	UBlueprint* BP = FKismetEditorUtilities::CreateBlueprint(AActor::StaticClass(), Package, FName(*Asset), BPTYPE_Normal);
	if (!BP || !BP->SimpleConstructionScript) return false;
	USimpleConstructionScript* SCS = BP->SimpleConstructionScript;
	auto* Root = SCS->CreateNode(USceneComponent::StaticClass(), TEXT("DecalRoot"));
	SCS->AddNode(Root);
	auto AddMesh = [&](const FName Key, UStaticMesh* Geometry, bool bOverlay) {
		auto* Node = SCS->CreateNode(UStaticMeshComponent::StaticClass(), Key);
		auto* Component = CastChecked<UStaticMeshComponent>(Node->ComponentTemplate);
		Component->SetStaticMesh(Geometry);
		if (bOverlay) {
			Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Component->SetCastShadow(false);
			Component->SetReceivesDecals(false);
		}
		Root->AddChildNode(Node);
	};
	if (Receiver) AddMesh(TEXT("Receiver"), Receiver, false);
	for (int32 I = 0; I < Placements.Num(); ++I)
	{
		const auto& P = Placements[I];
		const FName Key(*FString::Printf(TEXT("Decal_%02d"), I + 1));
		if (P.bMesh) AddMesh(Key, P.Mesh, true);
		else
		{
			auto* Node = SCS->CreateNode(UDecalComponent::StaticClass(), Key);
			auto* C = CastChecked<UDecalComponent>(Node->ComponentTemplate);
			C->SetDecalMaterial(P.Material);
			C->DecalSize = P.Size;
			C->SortOrder = I;
			C->SetRelativeLocation(P.Center);
			C->SetRelativeRotation(FRotationMatrix::MakeFromYZ(-P.Up, P.Right).Rotator());
			Root->AddChildNode(Node);
		}
	}
	FKismetEditorUtilities::CompileBlueprint(BP);
	if (BP->Status == BS_Error) return false;
	FAssetRegistryModule::AssetCreated(BP);
	BP->MarkPackageDirty();
	Notify(FString::Printf(TEXT("Shaderixel : %d décalque(s) dans %s"), Placements.Num(), *BP->GetPathName()));
	return true;
}

void FShaderixelLink::ImportAny(const FString& File, const FString& PackagePath)
{
	if (File.EndsWith(TEXT(".sxdecals.json"), ESearchCase::IgnoreCase))
	{
		if (!ImportDecals(File, PackagePath)) Notify(TEXT("Import des décalques impossible : ") + File, true);
	}
	else if (File.EndsWith(TEXT(".sxue.json"), ESearchCase::IgnoreCase))
		ImportShaderixelExport(File, PackagePath);
	else
		ImportShaderixelModel(File, PackagePath);
}

void FShaderixelLink::ApplySidecarMaterial(UStaticMesh* Mesh)
{
	if (!Mesh)
		return;
	// Source file of the import, then <same name>.sxmat.json next to it.
#if SX_UE5
	UAssetImportData* Data = Mesh->GetAssetImportData();
#else
	UAssetImportData* Data = Mesh->AssetImportData;
#endif
	const FString Source = Data ? Data->GetFirstFilename() : FString();
	if (Source.IsEmpty())
		return;
	const FString Sidecar = FPaths::Combine(FPaths::GetPath(Source), FPaths::GetBaseFilename(Source) + TEXT(".sxmat.json"));
	if (!FPaths::FileExists(Sidecar) || SidecarBusy.Contains(Sidecar))
		return;
	TSharedPtr<FJsonObject> D = LoadJson(Sidecar);
	if (!D.IsValid() || D->GetStringField(TEXT("format")) != TEXT("shaderixel-material"))
		return;
	SidecarBusy.Add(Sidecar);
	const FString PackagePath = FPackageName::GetLongPackagePath(Mesh->GetOutermost()->GetName());
	int32 NumTextures = 0;
	if (UMaterialInterface* Material = ImportMaterialDescription(D, FPaths::GetPath(Sidecar), PackagePath, NumTextures))
	{
		Mesh->Modify();
		for (int32 i = 0; i < FMath::Max(1, SX_STATIC_MATERIALS(Mesh).Num()); ++i)
			Mesh->SetMaterial(i, Material);
		Mesh->PostEditChange();
		Mesh->MarkPackageDirty();
		Notify(FString::Printf(TEXT("Shaderixel : matériau %s appliqué à %s (%d textures)"), *Material->GetName(), *Mesh->GetName(), NumTextures));
	}
	SidecarBusy.Remove(Sidecar);
}

#undef LOCTEXT_NAMESPACE
