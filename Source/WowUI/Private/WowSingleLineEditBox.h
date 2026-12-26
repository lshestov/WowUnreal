#pragma once

#include "Components/EditableTextBox.h"
#include "WowSingleLineEditBox.generated.h"

UCLASS()
class UWowSingleLineEditBox : public UEditableTextBox
{
    GENERATED_BODY()
public:
    int64 FrameHandle = -1;
    TWeakPtr<TFunction<bool(int64, const FKey&)>> FrameKey;

protected:
    virtual TSharedRef<SWidget> RebuildWidget() override;
};
