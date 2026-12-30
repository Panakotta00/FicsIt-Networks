#include "ComputerModules/PCI/FINComputerGPUT2.h"

#include "FGPlayerController.h"
#include "FicsItNetworksComputer.h"
#include "FINComputerRCO.h"
#include "FINMediaSubsystem.h"
#include "Framework/Application/SlateApplication.h"
#include "Engine/ActorChannel.h"
#include "Engine/NetConnection.h"
#include "FIRException.h"
#include "Fonts/FontCache.h"
#include "Fonts/FontMeasure.h"
#include "Misc/Compression.h"
#include "Net/UnrealNetwork.h"
#include "Rendering/SlateRenderer.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"

const FName FFINGPUT2WidgetStyle::TypeName(TEXT("FFINGPUT2WidgetStyle"));

/**
 * Slate rasterizes text at the layout scale and rounds every glyph advance to whole pixels at that scale,
 * while measureText measures at scale 1. So at other layout scales (pushLayout, scale boxes, DPI scaling)
 * the drawn text got shorter or longer than measured.
 * The text is still shaped at the layout scale so the glyphs stay sharp, but every glyph is placed where it is at scale 1,
 * rounded to whole pixels at the layout scale. So the drawn width matches measureText within half a pixel.
 * Shaped lines are kept as long as the text gets drawn in every paint.
 */
struct FFINGPUT2TextCache {
	struct FKey {
		FString Text;
		float Size;
		bool bMonospace;
		float Scale;

		bool operator==(const FKey& Other) const {
			return Text == Other.Text && Size == Other.Size && bMonospace == Other.bMonospace && Scale == Other.Scale;
		}

		friend uint32 GetTypeHash(const FKey& Key) {
			return HashCombine(HashCombine(GetTypeHash(Key.Text), GetTypeHash(Key.Size)), HashCombine(GetTypeHash(Key.bMonospace), GetTypeHash(Key.Scale)));
		}
	};

	struct FLines {
		TArray<FShapedGlyphSequencePtr> Lines;
		uint16 LineHeight = 0;

		bool IsDirty() const {
			for (const FShapedGlyphSequencePtr& Line : Lines) {
				if (Line && Line->IsDirty()) return true;
			}
			return false;
		}
	};

	TMap<FKey, FLines> PreviousPaint;
	TMap<FKey, FLines> CurrentPaint;

	void BeginPaint() {
		PreviousPaint = MoveTemp(CurrentPaint);
		CurrentPaint.Reset();
	}

	const FLines& FindOrShape(const FString& Text, const FSlateFontInfo& Font, bool bMonospace, float Scale) {
		FKey Key{Text, Font.Size, bMonospace, Scale};
		if (const FLines* Lines = CurrentPaint.Find(Key)) return *Lines;

		FLines* Previous = PreviousPaint.Find(Key);
		if (Previous && !Previous->IsDirty()) return CurrentPaint.Add(MoveTemp(Key), MoveTemp(*Previous));

		FSlateFontCache& FontCache = FSlateApplication::Get().GetRenderer()->GetFontCache().Get();
		FLines Lines;
		Lines.LineHeight = FontCache.GetCharacterList(Font, 1.0f).GetMaxHeight();
		int32 LineStart = 0;
		for (int32 i = 0; i <= Text.Len(); ++i) {
			if (i == Text.Len() || Text[i] == '\n') {
				Lines.Lines.Add(ShapeLine(FontCache, Text, LineStart, i - LineStart, Font, Scale));
				LineStart = i + 1;
			}
		}
		return CurrentPaint.Add(MoveTemp(Key), MoveTemp(Lines));
	}

	static FShapedGlyphSequencePtr ShapeLine(FSlateFontCache& FontCache, const FString& Text, int32 Start, int32 Len, const FSlateFontInfo& Font, float Scale) {
		if (Len <= 0) return nullptr;

		FShapedGlyphSequenceRef Shaped = FontCache.ShapeUnidirectionalText(*Text, Start, Len, Font, Scale, TextBiDi::ETextDirection::LeftToRight, ETextShapingMethod::KerningOnly);
		TArray<FShapedGlyphEntry> Glyphs = Shaped->GetGlyphsToRender();
		if (Glyphs.IsEmpty()) return nullptr;

		// Start of every character at scale 1, the same way FSlateFontMeasure measures
		FCharacterList& CharacterList = FontCache.GetCharacterList(Font, 1.0f);
		TArray<int32> CharStart;
		CharStart.SetNumUninitialized(Len + 1);
		int32 X = 0;
		TOptional<FCharacterEntry> Previous;
		for (int32 i = 0; i < Len; ++i) {
			// copy the entry, getting another character can invalidate the reference
			const FCharacterEntry Entry = CharacterList.GetCharacter(Text[Start + i], Font.FontFallback);
			if (Previous) X += CharacterList.GetKerning(*Previous, Entry);
			CharStart[i] = X;
			X += Entry.XAdvance;
			Previous = Entry;
		}
		CharStart[Len] = X;

		auto ToPixels = [&](int32 SourceIndex) {
			return FMath::RoundToInt32(CharStart[FMath::Clamp(SourceIndex - Start, 0, Len)] * Scale);
		};
		for (int32 i = 0; i < Glyphs.Num(); ++i) {
			const int32 NextPixel = i + 1 < Glyphs.Num() ? ToPixels(Glyphs[i + 1].SourceIndex) : ToPixels(Start + Len);
			Glyphs[i].XAdvance = static_cast<int16>(NextPixel - ToPixels(Glyphs[i].SourceIndex));
		}

		return MakeShared<FShapedGlyphSequence>(MoveTemp(Glyphs), Shaped->GetTextBaseline(), Shaped->GetMaxTextHeight(), Shaped->GetFontMaterial(), Shaped->IsMaterialStencil(), Shaped->GetFontOutlineSettings(), FShapedGlyphSequence::FSourceTextRange(Start, Len));
	}
};

int32 FFINGPUT2DC_PushTransform::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	FSlateRenderTransform Transform = FSlateRenderTransform(TScale2<float>(Scale.X, Scale.Y), Translation);
	Transform = Transform.Concatenate(FSlateRenderTransform(TQuat2<float>(Rotation)));
	FGeometry NewGeometry = AllottedGeometry.MakeChild(Transform);
	Context.GeometryStack.Push(NewGeometry);
	return LayerId;
}

int32 FFINGPUT2DC_PushLayout::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	FGeometry NewGeometry = AllottedGeometry.MakeChild(Size, FSlateLayoutTransform(Scale, Offset));
	Context.GeometryStack.Push(NewGeometry);
	return LayerId;
}

int32 FFINGPUT2DC_PopGeometry::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	if (Context.GeometryStack.Num() > 1) { // Needs to be 1 as there has to be at least one Geometry in the stack, that is the whole Widgets Geometry
		Context.GeometryStack.Pop(EAllowShrinking::No);
	}
	return LayerId;
}

int32 FFINGPUT2DC_PushClipRect::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	FSlateClippingZone Clip(AllottedGeometry.GetLayoutBoundingRect(FSlateRect::FromPointAndExtent(Position, Size)));
	Context.ClippingStack.Add(Clip);
	OutDrawElements.PushClip(Clip);
	return LayerId;
}

int32 FFINGPUT2DC_PushClipPolygon::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	FSlateClippingZone Clip(TopLeft, TopRight, BottomLeft, BottomRight);
	Context.ClippingStack.Add(Clip);
	OutDrawElements.PushClip(Clip);
	return LayerId;
}

int32 FFINGPUT2DC_PopClip::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	if (Context.ClippingStack.Num() > 0) {
		Context.ClippingStack.Pop();
		OutDrawElements.PopClip();
	}
	return LayerId;
}

int32 FFINGPUT2DC_Lines::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	FSlateDrawElement::MakeLines(OutDrawElements, LayerId++, AllottedGeometry.ToPaintGeometry(), Points, ESlateDrawEffect::None, Color, true, Thickness);
	return LayerId;
}

int32 FFINGPUT2DC_Text::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	FSlateFontInfo Font = bUseMonospace ? Context.Style->MonospaceText : Context.Style->NormalText;
	Font.Size = Size;
	const float Scale = AllottedGeometry.GetAccumulatedLayoutTransform().GetScale();
	if (!Context.TextCache || FMath::IsNearlyEqual(Scale, 1.0f)) {
		FSlateDrawElement::MakeText(OutDrawElements, LayerId++, AllottedGeometry.ToPaintGeometry(FSlateLayoutTransform(Position)), Text, Font, ESlateDrawEffect::None, Color);
		return LayerId;
	}

	const FFINGPUT2TextCache::FLines& Lines = Context.TextCache->FindOrShape(Text, Font, bUseMonospace, Scale);
	for (int32 i = 0; i < Lines.Lines.Num(); ++i) {
		if (!Lines.Lines[i]) continue;
		const FVector2D LinePosition = Position + FVector2D(0, i * Lines.LineHeight);
		FSlateDrawElement::MakeShapedText(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(FSlateLayoutTransform(LinePosition)), Lines.Lines[i].ToSharedRef(), ESlateDrawEffect::None, Color, Font.OutlineSettings.OutlineColor);
	}
	return LayerId + 1;
}

int32 FFINGPUT2DC_Spline::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	FSlateDrawElement::MakeSpline(OutDrawElements, LayerId++, AllottedGeometry.ToPaintGeometry(), Start, StartDirection, End, EndDirection, Thickness, ESlateDrawEffect::None, Color);
	return LayerId;
}

int32 FFINGPUT2DC_Bezier::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	FSlateDrawElement::MakeCubicBezierSpline(OutDrawElements, LayerId++, AllottedGeometry.ToPaintGeometry(), P0, P1, P2, P3, Thickness, ESlateDrawEffect::None, Color);
	return LayerId;
}

int32 FFINGPUT2DC_Box::OnPaint(FFINGPUT2DrawContext& Context, const FPaintArgs& Args, const FGeometry& AllottedGeometry, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle) const {
	FSlateBrush Brush = Context.Style->FilledBox;

	if (!Image.IsEmpty()) {
		AFINMediaSubsystem* MediaSubsystem = AFINMediaSubsystem::GetMediaSubsystem(Context.WorldContext);
		if (!MediaSubsystem) return LayerId;
		UObject* Texture = MediaSubsystem->GetOrLoadTexture(Image);
		if (!Texture) return LayerId;
		Brush.SetResourceObject(Texture);
	}

	if (!ImageSize.IsZero()) {
		Brush.ImageSize = ImageSize;
		Brush.DrawAs = ESlateBrushDrawType::Image;
	}

	if (bVerticalTiling) {
		if (bHorizontalTiling) Brush.Tiling = ESlateBrushTileType::Both;
		else Brush.Tiling = ESlateBrushTileType::Vertical;
	} else if (bHorizontalTiling) {
		Brush.Tiling = ESlateBrushTileType::Horizontal;
	}
	
	if (bIsBorder) {
		Brush.Margin = Margin;
	}

	if (bIsRounded || bHasOutline) {
		Brush.DrawAs = ESlateBrushDrawType::RoundedBox;
		Brush.OutlineSettings.RoundingType = ESlateBrushRoundingType::FixedRadius;
	}

	if (bIsRounded) {
		Brush.OutlineSettings.CornerRadii = BorderRadii;
	} else {
		Brush.OutlineSettings.CornerRadii = FVector4d(0);
	}

	if (bHasOutline) {
		Brush.OutlineSettings.Width = OutlineThickness;
		Brush.OutlineSettings.Color = OutlineColor;
	}

	FVector2D Translation = Position;
	TOptional<FVector2d> RotationPoint;
	if (bHasCenteredOrigin) {
		Translation -= Size / 2;
	} else {
		RotationPoint = FVector2d(0);
	}

	double RotationAngle = FMath::DegreesToRadians(Rotation);
	
	FPaintGeometry PaintGeometry = AllottedGeometry.ToPaintGeometry(Size, FSlateLayoutTransform(Translation)); 
	
	FSlateDrawElement::MakeRotatedBox(OutDrawElements, LayerId++, PaintGeometry, &Brush, ESlateDrawEffect::None, RotationAngle, RotationPoint, FSlateDrawElement::ERotationSpace::RelativeToElement, Color);
	return LayerId;
}

void FFINGPUT2WidgetStyle::GetResources(TArray<const FSlateBrush*>& OutBrushes) const {
	FSlateWidgetStyle::GetResources(OutBrushes);

	OutBrushes.Add(&FilledBox);
}

const FFINGPUT2WidgetStyle& FFINGPUT2WidgetStyle::GetDefault() {
	static FFINGPUT2WidgetStyle* Default = nullptr;
	if (!Default) Default = new FFINGPUT2WidgetStyle();
	return *Default;
}

void SFINGPUT2Widget::Construct(const FArguments& InArgs, UObject* InWorldContext) {
	WorldContext = InWorldContext;
	Style = InArgs._Style;
	DrawCalls = InArgs._DrawCalls;
	CaptureEscKey = InArgs._CaptureEscKey;
	TextCache = MakeShared<FFINGPUT2TextCache>();
	OnMouseDownEvent = InArgs._OnMouseDown;
	OnMouseUpEvent = InArgs._OnMouseUp;
	OnMouseMoveEvent = InArgs._OnMouseMove;
	OnMouseEnterEvent = InArgs._OnMouseEnter;
	OnMouseLeaveEvent = InArgs._OnMouseLeave;
	OnMouseWheelEvent = InArgs._OnMouseWheel;
	OnKeyDownEvent = InArgs._OnKeyDown;
	OnKeyUpEvent = InArgs._OnKeyUp;
	OnKeyCharEvent = InArgs._OnKeyChar;
}

FVector2D SFINGPUT2Widget::ComputeDesiredSize(float LayoutScaleMultiplier) const {
	return FVector2D(100, 100);
}

int32 SFINGPUT2Widget::OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const {
	FFINGPUT2DrawContext Context(WorldContext, Style);
	Context.TextCache = TextCache;
	Context.GeometryStack.Add(AllottedGeometry);
	TextCache->BeginPaint();
	for (const FFIRInstancedStruct& DrawCallBase : DrawCalls.Get()) {
		FFINGPUT2DrawCall* DrawCall = DrawCallBase.GetPtr<FFINGPUT2DrawCall>();
		if (DrawCall) LayerId = DrawCall->OnPaint(Context, Args, Context.GeometryStack.Last(), OutDrawElements, LayerId, InWidgetStyle);
	}
	for (int32 i = 0; i < Context.ClippingStack.Num(); ++i) {
		OutDrawElements.PopClip();
	}
	return LayerId;
}

FReply SFINGPUT2Widget::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) {
	FVector2D Position = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	OnMouseDownEvent.ExecuteIfBound(Position, AFINComputerGPU::MouseToInt(MouseEvent));
	return FReply::Handled().CaptureMouse(AsShared());
}

FReply SFINGPUT2Widget::OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) {
	FVector2D Position = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	OnMouseUpEvent.ExecuteIfBound(Position, AFINComputerGPU::MouseToInt(MouseEvent));
	return FReply::Handled().ReleaseMouseCapture();
}

FReply SFINGPUT2Widget::OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) {
	if (MouseEvent.GetCursorDelta().Length() <= 0.0f) return FReply::Handled(); 
	FVector2D Position = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	OnMouseMoveEvent.ExecuteIfBound(Position, AFINComputerGPU::MouseToInt(MouseEvent));
	return FReply::Handled();
}

FReply SFINGPUT2Widget::OnMouseWheel(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) {
	FVector2D Position = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	OnMouseWheelEvent.ExecuteIfBound(Position, MouseEvent.GetWheelDelta(), AFINComputerGPU::MouseToInt(MouseEvent));
	return FReply::Handled().ReleaseMouseCapture();
}

void SFINGPUT2Widget::OnMouseEnter(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) {
	FVector2D Position = MyGeometry.AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	OnMouseEnterEvent.ExecuteIfBound(Position, AFINComputerGPU::MouseToInt(MouseEvent));
}

void SFINGPUT2Widget::OnMouseLeave(const FPointerEvent& MouseEvent) {
	FVector2D Position = GetCachedGeometry().AbsoluteToLocal(MouseEvent.GetScreenSpacePosition());
	OnMouseLeaveEvent.ExecuteIfBound(Position, AFINComputerGPU::MouseToInt(MouseEvent));
}

FReply SFINGPUT2Widget::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) {
	if (InKeyEvent.GetKey() == EKeys::Escape && !CaptureEscKey.Get(false)) return FReply::Unhandled();
	OnKeyDownEvent.ExecuteIfBound(InKeyEvent.GetCharacter(), InKeyEvent.GetKeyCode(), AFINComputerGPU::InputToInt(InKeyEvent));
	return FReply::Handled();
}

FReply SFINGPUT2Widget::OnKeyUp(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) {
	if (InKeyEvent.GetKey() == EKeys::Escape && !CaptureEscKey.Get(false)) return FReply::Unhandled();
	OnKeyUpEvent.ExecuteIfBound(InKeyEvent.GetCharacter(), InKeyEvent.GetKeyCode(), AFINComputerGPU::InputToInt(InKeyEvent));
	return FReply::Handled();
}

FReply SFINGPUT2Widget::OnKeyChar(const FGeometry& MyGeometry, const FCharacterEvent& InCharacterEvent) {
	OnKeyCharEvent.ExecuteIfBound(InCharacterEvent.GetCharacter(), AFINComputerGPU::InputToInt(InCharacterEvent));
	return FReply::Handled();
}

bool SFINGPUT2Widget::IsInteractable() const {
	return true;
}

bool SFINGPUT2Widget::SupportsKeyboardFocus() const {
	return true;
}

AFINComputerGPUT2::AFINComputerGPUT2() {
	// The screen can be anywhere, so its image number has to reach clients that are far away from the computer too
	bAlwaysRelevant = true;
}

void AFINComputerGPUT2::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const {
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(AFINComputerGPUT2, ImageRevision);
}

void AFINComputerGPUT2::Tick(float DeltaSeconds) {
	Super::Tick(DeltaSeconds);

	if (!HasAuthority()) {
		UpdateImageTransfer(DeltaSeconds);
		return;
	}

	{
		FScopeLock Lock(&DrawingMutex);
		if (!bFlushOverNetwork) return;
		bFlushOverNetwork = false;
	}
	++ImageRevision;
	EncodedImage.Reset();
	ForceNetUpdate();
}

UFINComputerRCO* AFINComputerGPUT2::GetRCO() const {
	AFGPlayerController* Controller = GetWorld()->GetFirstPlayerController<AFGPlayerController>();
	return Controller ? Controller->GetRemoteCallObjectOfClass<UFINComputerRCO>() : nullptr;
}

void AFINComputerGPUT2::UpdateImageTransfer(float DeltaSeconds) {
	constexpr float Timeout = 30.0f;

	if (bReceivingImage) {
		TimeSinceLastBlock += DeltaSeconds;
		if (TimeSinceLastBlock > Timeout) EndImageTransfer();
		return;
	}

	UFINComputerRCO* RCO = GetRCO();
	if (!RCO) return;

	if (ImageRevision <= ReceivedRevision || !Screen.IsValidPtr()) {
		RCO->LeaveGPUT2ImageQueue(this);
		return;
	}

	if (!RCO->EnterGPUT2ImageQueue(this)) return;
	bReceivingImage = true;
	TimeSinceLastBlock = 0.0f;
	IncomingRevision = 0;
	IncomingData.Reset();
	RCO->GPUT2RequestImage(this, 0, 0);
}

void AFINComputerGPUT2::EndImageTransfer() {
	bReceivingImage = false;
	IncomingRevision = 0;
	IncomingData.Empty();
	// Leaving the queue lets the other GPUs go first, even if this one already has a newer image again
	if (UFINComputerRCO* RCO = GetRCO()) RCO->LeaveGPUT2ImageQueue(this);
}

void AFINComputerGPUT2::ReceiveImageBlock(int32 Revision, int32 TotalSize, int32 Offset, const TArray<uint8>& Block) {
	if (!bReceivingImage) return;

	if (Offset == 0) {
		IncomingRevision = Revision;
		IncomingData.Reset(TotalSize);
	} else if (Revision != IncomingRevision || Offset != IncomingData.Num()) {
		return;
	}
	IncomingData.Append(Block);
	TimeSinceLastBlock = 0.0f;

	if (IncomingData.Num() < TotalSize) {
		if (UFINComputerRCO* RCO = GetRCO()) RCO->GPUT2RequestImage(this, IncomingRevision, IncomingData.Num());
		return;
	}

	TArray<FFIRInstancedStruct> DrawCalls;
	if (DecodeDrawCalls(IncomingData, DrawCalls)) {
		FScopeLock Lock(&DrawingMutex);
		FrontBufferDrawCalls = MoveTemp(DrawCalls);
	} else {
		UE_LOG(LogFicsItNetworksComputer, Error, TEXT("GPU T2 '%s' received an invalid image (revision %i, %i bytes)"), *GetName(), Revision, TotalSize);
	}
	ReceivedRevision = Revision;
	EndImageTransfer();
}

TSharedRef<const FFINGPUT2EncodedImage> AFINComputerGPUT2::GetEncodedImage() {
	if (!EncodedImage) {
		TSharedRef<FFINGPUT2EncodedImage> Image = MakeShared<FFINGPUT2EncodedImage>();
		Image->Revision = ImageRevision;
		FScopeLock Lock(&DrawingMutex);
		EncodeDrawCalls(FrontBufferDrawCalls, Image->Data);
		EncodedImage = Image;
	}
	return EncodedImage.ToSharedRef();
}

/**
 * Format: uncompressed size (int32), then compressed: list of the used draw call types, number of draw calls,
 * and for each draw call the index of its type and its values without any property names.
 */
void AFINComputerGPUT2::EncodeDrawCalls(const TArray<FFIRInstancedStruct>& DrawCalls, TArray<uint8>& OutData) {
	TArray<UScriptStruct*> Types;
	int32 Count = 0;
	for (const FFIRInstancedStruct& DrawCall : DrawCalls) {
		if (!DrawCall.GetPtr<FFINGPUT2DrawCall>()) continue;
		Types.AddUnique(DrawCall.GetStruct());
		++Count;
	}

	TArray<uint8> Raw;
	FMemoryWriter Writer(Raw);
	int32 TypeCount = Types.Num();
	Writer << TypeCount;
	for (UScriptStruct* Type : Types) {
		FString Path = Type->GetPathName();
		Writer << Path;
	}
	Writer << Count;
	for (const FFIRInstancedStruct& DrawCall : DrawCalls) {
		if (!DrawCall.GetPtr<FFINGPUT2DrawCall>()) continue;
		uint8 TypeIndex = static_cast<uint8>(Types.IndexOfByKey(DrawCall.GetStruct()));
		Writer << TypeIndex;
		DrawCall.GetStruct()->SerializeBin(Writer, DrawCall.GetData());
	}

	int32 RawSize = Raw.Num();
	int32 CompressedSize = FCompression::CompressMemoryBound(NAME_Zlib, RawSize);
	OutData.SetNumUninitialized(sizeof(int32) + CompressedSize);
	FMemory::Memcpy(OutData.GetData(), &RawSize, sizeof(int32));
	verify(FCompression::CompressMemory(NAME_Zlib, OutData.GetData() + sizeof(int32), CompressedSize, Raw.GetData(), RawSize, COMPRESS_BiasSpeed));
	OutData.SetNum(sizeof(int32) + CompressedSize);
}

bool AFINComputerGPUT2::DecodeDrawCalls(const TArray<uint8>& Data, TArray<FFIRInstancedStruct>& OutDrawCalls) {
	OutDrawCalls.Empty();

	int32 RawSize = 0;
	if (Data.Num() <= static_cast<int32>(sizeof(int32))) return false;
	FMemory::Memcpy(&RawSize, Data.GetData(), sizeof(int32));
	if (RawSize <= 0) return false;

	TArray<uint8> Raw;
	Raw.SetNumUninitialized(RawSize);
	if (!FCompression::UncompressMemory(NAME_Zlib, Raw.GetData(), RawSize, Data.GetData() + sizeof(int32), Data.Num() - static_cast<int32>(sizeof(int32)))) return false;

	FMemoryReader Reader(Raw);
	int32 TypeCount = 0;
	Reader << TypeCount;
	TArray<UScriptStruct*> Types;
	for (int32 i = 0; i < TypeCount; ++i) {
		FString Path;
		Reader << Path;
		UScriptStruct* Type = Reader.IsError() ? nullptr : FindObject<UScriptStruct>(nullptr, *Path);
		if (!Type || !Type->IsChildOf(FFINGPUT2DrawCall::StaticStruct())) return false;
		Types.Add(Type);
	}

	int32 Count = 0;
	Reader << Count;
	if (Reader.IsError() || Count < 0 || Count > RawSize) return false;
	OutDrawCalls.Reserve(Count);
	for (int32 i = 0; i < Count; ++i) {
		uint8 TypeIndex = 0;
		Reader << TypeIndex;
		if (Reader.IsError() || !Types.IsValidIndex(TypeIndex)) break;
		const FFIRInstancedStruct& DrawCall = OutDrawCalls.Emplace_GetRef(Types[TypeIndex]);
		Types[TypeIndex]->SerializeBin(Reader, DrawCall.GetData());
	}
	if (Reader.IsError() || OutDrawCalls.Num() != Count) {
		OutDrawCalls.Empty();
		return false;
	}
	return true;
}

TSharedPtr<SWidget> AFINComputerGPUT2::CreateWidget() {
	TSharedRef<SFINGPUT2Widget> ScreenWidget = SNew(SFINGPUT2Widget, this)
	.Style(&Style)
	.OnMouseDown_Lambda([this](FVector2D position, int modifiers) {
		if (UFINComputerRCO* RCO = GetRCO()) RCO->GPUT2MouseEvent(this, 0, position, modifiers);
	})
	.OnMouseUp_Lambda([this](FVector2D position, int modifiers) {
		if (UFINComputerRCO* RCO = GetRCO()) RCO->GPUT2MouseEvent(this, 1, position, modifiers);
	})
	.OnMouseMove_Lambda([this](FVector2D position, int modifiers) {
		if (UFINComputerRCO* RCO = GetRCO()) RCO->GPUT2MouseEvent(this, 2, position, modifiers);
	})
	.OnMouseWheel_Lambda([this](FVector2D position, float delta, int modifiers) {
		if (UFINComputerRCO* RCO = GetRCO()) RCO->GPUT2MouseWheelEvent(this, position, delta, modifiers);
	})
	.OnMouseEnter_Lambda([this](FVector2D position, int modifiers) {
		if (UFINComputerRCO* RCO = GetRCO()) RCO->GPUT2MouseEvent(this, 3, position, modifiers);
	})
	.OnMouseLeave_Lambda([this](FVector2D position, int modifiers) {
		if (UFINComputerRCO* RCO = GetRCO()) RCO->GPUT2MouseEvent(this, 4, position, modifiers);
	})
	.OnKeyDown_Lambda([this](uint32 c, uint32 key, int modifiers) {
		if (UFINComputerRCO* RCO = GetRCO()) RCO->GPUT2KeyEvent(this, 0, c, key, modifiers);
	})
	.OnKeyUp_Lambda([this](uint32 c, uint32 key, int modifiers) {
		if (UFINComputerRCO* RCO = GetRCO()) RCO->GPUT2KeyEvent(this, 1, c, key, modifiers);
	})
	.OnKeyChar_Lambda([this](TCHAR c, int modifiers) {
		if (UFINComputerRCO* RCO = GetRCO()) RCO->GPUT2KeyCharEvent(this, FString::Chr(c), modifiers);
	})
	.DrawCalls_Lambda([this]() {
		FScopeLock Lock(&DrawingMutex);
		return FrontBufferDrawCalls;
	})
	.CaptureEscKey_Lambda([this]() {
		return bCaptureEscKey;
	});
	return WrapWithCaptureEscKeyBorder(ScreenWidget, ScreenWidget);
}

void AFINComputerGPUT2::FlushDrawCalls() {
	FScopeLock Lock(&DrawingMutex);
	FrontBufferDrawCalls = BackBufferDrawCalls;
	BackBufferDrawCalls.Empty();
	bFlushOverNetwork = true;
}

void AFINComputerGPUT2::AddDrawCall(TFIRInstancedStruct<FFINGPUT2DrawCall> DrawCall) {
	FScopeLock Lock(&DrawingMutex);
	BackBufferDrawCalls.Add(DrawCall);
}

void AFINComputerGPUT2::netFunc_flush() {
	FlushDrawCalls();
}

void AFINComputerGPUT2::netFunc_pushTransform(FVector2D translation, double rotation, FVector2D scale) {
	AddDrawCall(FFINGPUT2DC_PushTransform(translation, rotation, scale));
}

void AFINComputerGPUT2::netFunc_pushLayout(FVector2D offset, FVector2D size, double scale) {
	AddDrawCall(FFINGPUT2DC_PushLayout(offset, size, scale));
}

void AFINComputerGPUT2::netFunc_popGeometry() {
	AddDrawCall(FFINGPUT2DC_PopGeometry());
}

void AFINComputerGPUT2::netFunc_pushClipRect(FVector2D position, FVector2D size) {
	AddDrawCall(FFINGPUT2DC_PushClipRect(position, size));
}

void AFINComputerGPUT2::netFunc_pushClipPolygon(FVector2D topLeft, FVector2D topRight, FVector2D bottomLeft, FVector2D bottomRight) {
	AddDrawCall(FFINGPUT2DC_PushClipPolygon(topLeft, topRight, bottomLeft, bottomRight));
}

void AFINComputerGPUT2::netFunc_popClip() {
	AddDrawCall(FFINGPUT2DC_PopClip());
}

void AFINComputerGPUT2::netFunc_drawLines(TArray<FVector2D> points, double thickness, FLinearColor color) {
	AddDrawCall(FFINGPUT2DC_Lines(points, thickness, color.QuantizeRound()));
}

void AFINComputerGPUT2::netFunc_drawText(FVector2D position, const FString& text, int64 size, FLinearColor color, bool monospace) {
	AddDrawCall(FFINGPUT2DC_Text(position, text, size, color.QuantizeRound(), monospace));
}

void AFINComputerGPUT2::netFunc_drawSpline(FVector2D start, FVector2D startDirection, FVector2D end, FVector2D endDirection, double thickness, FLinearColor color) {
	AddDrawCall(FFINGPUT2DC_Spline(start, startDirection, end, endDirection, thickness, color.QuantizeRound()));
}

void AFINComputerGPUT2::netFunc_drawBezier(FVector2D p1, FVector2D p2, FVector2D p3, FVector2D p4, double thickness, FLinearColor color) {
	AddDrawCall(FFINGPUT2DC_Bezier(p1, p2, p3, p4, thickness, color.QuantizeRound()));
}

void AFINComputerGPUT2::netFunc_drawBox(FFINGPUT2DC_Box BoxSettings) {
	AddDrawCall(BoxSettings);
}

void AFINComputerGPUT2::netFunc_drawRect(FVector2D position, FVector2D size, FLinearColor color, FString image, double rotation) {
	AddDrawCall(FFINGPUT2DC_Box(position, size, rotation, color.QuantizeRound(), image));
}

namespace {
	// Dedicated servers have no Slate application and are built without FreeType (WITH_FREETYPE=0 in SlateCore.Build.cs),
	// so Slate can't measure text there. The monospace font is measured manually instead,
	// using the metrics of FiraCode (the GPU T2 monospace font) and the same rounding FreeType applies on clients.
	constexpr double FINMonospaceUnitsPerEm = 1950.0;
	constexpr double FINMonospaceAdvance = 1200.0;
	constexpr double FINMonospaceHeight = 2400.0; // ascender 1800 - descender -600
	constexpr double FINMonospaceBaseline = -600.0;

	TSharedPtr<FSlateFontMeasure> GetFontMeasure() {
		if (!FSlateApplication::IsInitialized()) return nullptr;
		FSlateRenderer* Renderer = FSlateApplication::Get().GetRenderer();
		if (!Renderer) return nullptr;
		return Renderer->GetFontMeasureService();
	}

	int64 GetMonospaceMetric(int64 Size, double Units) {
		// Slate renders fonts at 96 DPI, FreeType rounds to whole pixels per em and then rounds the scaled metric
		const int64 PixelsPerEm = FMath::RoundToInt64(FMath::Max<int64>(Size, 0) * 96.0 / 72.0);
		return FMath::RoundToInt64(PixelsPerEm * Units / FINMonospaceUnitsPerEm);
	}

	FVector2D MeasureMonospaceText(const FString& Text, int64 Size) {
		int32 Lines = 1;
		int32 LineLength = 0;
		int32 MaxLineLength = 0;
		for (TCHAR Char : Text) {
			if (Char == '\n') {
				Lines++;
				LineLength = 0;
			} else {
				MaxLineLength = FMath::Max(MaxLineLength, ++LineLength);
			}
		}
		return FVector2D(MaxLineLength * GetMonospaceMetric(Size, FINMonospaceAdvance), Lines * GetMonospaceMetric(Size, FINMonospaceHeight));
	}

	void CheckMonospaceOnly(bool bMonospace) {
		if (!bMonospace) throw FFIRException(TEXT("Measuring the non-monospace font is not available on dedicated servers"));
	}

	FVector2D MeasureText(const TSharedPtr<FSlateFontMeasure>& Measure, const FFINGPUT2WidgetStyle& Style, const FString& Text, int64 Size, bool bMonospace) {
		if (!Measure) {
			CheckMonospaceOnly(bMonospace);
			return MeasureMonospaceText(Text, Size);
		}
		FSlateFontInfo Font = bMonospace ? Style.MonospaceText : Style.NormalText;
		Font.Size = Size;
		return Measure->Measure(Text, Font);
	}

	int64 GetFontHeight(const TSharedPtr<FSlateFontMeasure>& Measure, const FFINGPUT2WidgetStyle& Style, int64 Size, bool bMonospace) {
		if (!Measure) {
			CheckMonospaceOnly(bMonospace);
			return GetMonospaceMetric(Size, FINMonospaceHeight);
		}
		FSlateFontInfo Font = bMonospace ? Style.MonospaceText : Style.NormalText;
		Font.Size = Size;
		return Measure->GetMaxCharacterHeight(Font);
	}

	int64 GetFontBaseline(const TSharedPtr<FSlateFontMeasure>& Measure, const FFINGPUT2WidgetStyle& Style, int64 Size, bool bMonospace) {
		if (!Measure) {
			CheckMonospaceOnly(bMonospace);
			return GetMonospaceMetric(Size, FINMonospaceBaseline);
		}
		FSlateFontInfo Font = bMonospace ? Style.MonospaceText : Style.NormalText;
		Font.Size = Size;
		return Measure->GetBaseline(Font);
	}
}

FVector2D AFINComputerGPUT2::netFunc_measureText(FString text, int64 size, bool bMonospace) {
	return MeasureText(GetFontMeasure(), Style, text, size, bMonospace);
}

int64 AFINComputerGPUT2::netFunc_getFontHeight(int64 size, bool bMonospace) {
	return GetFontHeight(GetFontMeasure(), Style, size, bMonospace);
}

int64 AFINComputerGPUT2::netFunc_getFontBaseline(int64 size, bool bMonospace) {
	return GetFontBaseline(GetFontMeasure(), Style, size, bMonospace);
}

TArray<FVector2D> AFINComputerGPUT2::netFunc_measureTextBatch(TArray<FString> text, TArray<int64> size, TArray<bool> bMonospace) {
	size_t n = std::min(std::min(text.Num(), size.Num()), bMonospace.Num());

	TArray<FVector2D> results;
	results.Reserve(n);

	TSharedPtr<FSlateFontMeasure> Measure = GetFontMeasure();

	for (size_t i = 0; i < n; i++) {
		results.Add(MeasureText(Measure, Style, text[i], size[i], bMonospace[i]));
	}

	return results;
}

TArray<int64> AFINComputerGPUT2::netFunc_getFontHeightBatch(TArray<int64> size, TArray<bool> bMonospace) {
	size_t n = std::min(size.Num(), bMonospace.Num());

	TArray<int64> results;
	results.Reserve(n);

	TSharedPtr<FSlateFontMeasure> Measure = GetFontMeasure();

	for (size_t i = 0; i < n; i++) {
		results.Add(GetFontHeight(Measure, Style, size[i], bMonospace[i]));
	}

	return results;
}

TArray<int64> AFINComputerGPUT2::netFunc_getFontBaselineBatch(TArray<int64> size, TArray<bool> bMonospace) {
	size_t n = std::min(size.Num(), bMonospace.Num());

	TArray<int64> results;
	results.Reserve(n);

	TSharedPtr<FSlateFontMeasure> Measure = GetFontMeasure();

	for (size_t i = 0; i < n; i++) {
		results.Add(GetFontBaseline(Measure, Style, size[i], bMonospace[i]));
	}

	return results;
}
