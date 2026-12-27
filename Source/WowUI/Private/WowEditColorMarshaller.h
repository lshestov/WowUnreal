#pragma once

#include "Framework/Text/PlainTextLayoutMarshaller.h"

struct FTextBlockStyle;

class FWowEditColorMarshaller final : public FPlainTextLayoutMarshaller
{
public:
    explicit FWowEditColorMarshaller(const FTextBlockStyle& InStyle) : Style(InStyle) {}

    void SetText(const FString& Source, FTextLayout& Layout) override;
    bool RequiresLiveUpdate() const override { return true; }
    static FString WithoutFormatting(const FString& Source);

private:
    const FTextBlockStyle& Style;
};
